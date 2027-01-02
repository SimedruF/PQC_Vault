#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "BrowserProtocol.h"
#include "BrowserServer.h"
#include "SecureMemory.h"

// Internal to BrowserServer. What is the same on every system: one message at a time for
// each connection, limits and deadlines. Each system adds only its transport.
struct BrowserServer::Impl {
    using Clock = std::chrono::steady_clock;
    static constexpr std::size_t HEADER_BYTES = sizeof(std::uint32_t);
    static constexpr int TICK_MILLISECONDS = 200;

    enum class State { Reading, Queued, Taken, Writing };

    struct Connection {
        std::uint64_t id = 0;
        State state = State::Reading;
        std::string input;  // Length and message; exactly one message at a time
        std::string output;
        std::size_t sent = 0;
        bool close_after_write = false;
        Clock::time_point deadline = Clock::time_point::max();

        Connection() = default;
        Connection(Connection&&) = default;
        Connection& operator=(Connection&& other) noexcept {
            Erase();
            id = other.id;
            state = other.state;
            input = std::move(other.input);
            output = std::move(other.output);
            sent = other.sent;
            close_after_write = other.close_after_write;
            deadline = other.deadline;
            return *this;
        }
        ~Connection() { Erase(); }

        void Erase() {
            SecureMemory::Cleanse(input);
            SecureMemory::Cleanse(output);
            input.clear();
            output.clear();
        }

        void Received(const char* data, std::size_t size, const Options& options) {
            if (input.empty() && size > 0) {
                deadline = Clock::now() + options.transfer_timeout;
            }
            input.append(data, size);
        }

        // Returns true if more bytes of this message must be read, at most "missing".
        // Otherwise the message is queued, or its refusal is ready to be written.
        bool NeedsInput(const Options& options, std::size_t& missing) {
            std::size_t wanted = HEADER_BYTES;
            if (input.size() >= HEADER_BYTES) {
                std::uint32_t length = 0;
                std::memcpy(&length, input.data(), HEADER_BYTES);
                if (length == 0 || length > BrowserProtocol::MAX_MESSAGE_BYTES) {
                    // The next message cannot be found any more.
                    close_after_write = true;
                    StartWriting(BrowserProtocol::ErrorReply(
                                     {}, BrowserProtocol::Error::BadRequest),
                                 options);
                    return false;
                }
                wanted += length;
            }
            missing = wanted - input.size();
            if (missing > 0) {
                return true;
            }
            state = State::Queued;
            deadline = Clock::now() + options.queue_timeout;
            if (options.wake) {
                options.wake();
            }
            return false;
        }

        void StartWriting(std::string text, const Options& options) {
            SecureMemory::Cleanse(input);
            input.clear();
            const auto size = static_cast<std::uint32_t>(text.size());
            output.resize(HEADER_BYTES);
            std::memcpy(output.data(), &size, HEADER_BYTES);
            output += text;
            SecureMemory::Cleanse(text);
            sent = 0;
            state = State::Writing;
            deadline = Clock::now() + options.transfer_timeout;
        }

        void FinishWriting() {
            Erase();
            state = State::Reading;
            deadline = Clock::time_point::max();
        }

        // Call when the deadline has passed. Returns false if the connection must be closed.
        bool Expire(const Options& options) {
            if (state != State::Queued) {
                return false;
            }
            // Still in the queue, so the request has certainly not been carried out.
            BrowserProtocol::Request request;
            BrowserProtocol::Parse(input.substr(HEADER_BYTES), request);
            StartWriting(BrowserProtocol::ErrorReply(request.id,
                                                     BrowserProtocol::Error::Timeout),
                         options);
            return true;
        }
    };

    Options options;
    bool skipped = false;
    std::thread thread;

    mutable std::mutex mutex; // Protects everything below, and the connections
    std::uint64_t next_id = 1;
    bool stopping = false;

    virtual ~Impl() = default;
    virtual bool Open(std::string& error) = 0;
    virtual void Run() = 0;
    virtual void Wake() const = 0;
    // The next ones are called with the mutex locked.
    virtual Connection* Find(std::uint64_t id) = 0;
    virtual Connection* FindQueued() = 0;
    virtual void CloseReplies(std::uint64_t keep) = 0;

    static std::unique_ptr<Impl> Create();

protected:
    // Each destructor calls it first, while its members still exist.
    void StopThread() {
        {
            const std::lock_guard<std::mutex> guard(mutex);
            stopping = true;
        }
        if (thread.joinable()) {
            Wake();
            thread.join();
        }
    }
};
