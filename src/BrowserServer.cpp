#include "BrowserServer.h"

#include <system_error>

#include "BrowserServerImpl.h"

BrowserServer::BrowserServer() = default;
BrowserServer::~BrowserServer() = default;

#if defined(__linux__) || defined(_WIN32)
bool BrowserServer::IsSupported() { return true; }
#else
bool BrowserServer::IsSupported() { return false; }
std::unique_ptr<BrowserServer::Impl> BrowserServer::Impl::Create() { return nullptr; }
#endif

#ifndef __linux__
std::vector<std::filesystem::path> BrowserServer::SnapDirectories(const std::filesystem::path&) {
    return {};
}
#endif

bool BrowserServer::HasSkippedDirectory() const { return impl_ && impl_->skipped; }

bool BrowserServer::Start(Options options, std::string& error) {
    Stop();
    auto impl = Impl::Create();
    if (!impl) {
        error = "The browser connection is not available on this system.";
        return false;
    }
    impl->options = std::move(options);
    if (!impl->Open(error)) {
        return false;
    }
    try {
        impl->thread = std::thread([server = impl.get()] { server->Run(); });
    } catch (const std::system_error&) {
        error = "The browser thread could not be started.";
        return false;
    }
    impl_ = std::move(impl);
    return true;
}

void BrowserServer::Stop() { impl_.reset(); }

bool BrowserServer::Take(Message& message) {
    if (!impl_) {
        return false;
    }
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    auto* connection = impl_->FindQueued();
    if (connection == nullptr) {
        return false;
    }
    SecureMemory::Cleanse(message.text);
    message.connection = connection->id;
    message.text = connection->input.substr(Impl::HEADER_BYTES);
    SecureMemory::Cleanse(connection->input);
    connection->input.clear();
    connection->state = Impl::State::Taken;
    connection->deadline = Impl::Clock::time_point::max();
    return true;
}

void BrowserServer::Reply(std::uint64_t connection, std::string text) {
    if (impl_) {
        const std::lock_guard<std::mutex> guard(impl_->mutex);
        auto* found = impl_->Find(connection);
        if (found != nullptr && found->state == Impl::State::Taken) {
            found->StartWriting(std::move(text), impl_->options);
            impl_->Wake();
        }
    }
    SecureMemory::Cleanse(text);
}

bool BrowserServer::IsConnected(std::uint64_t connection) const {
    if (!impl_) {
        return false;
    }
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->Find(connection) != nullptr;
}

void BrowserServer::DropReplies(std::uint64_t keep) {
    if (!impl_) {
        return;
    }
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    impl_->CloseReplies(keep);
    impl_->Wake();
}
