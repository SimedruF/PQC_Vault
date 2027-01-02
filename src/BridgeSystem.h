#pragma once

#include <chrono>
#include <cstddef>
#include <memory>

// What pqcwallet-bridge needs from the system: the browser on standard input and output,
// and the local connection to PQC Wallet.
namespace BridgeSystem {

// Longer than the time in which PQC Wallet waits for the user's approval.
constexpr std::chrono::seconds REPLY_TIMEOUT{90};
constexpr std::chrono::seconds TRANSFER_TIMEOUT{5};

void Prepare();
void Erase(void* data, std::size_t size);

// All the bytes or nothing. False also when the browser has closed its side.
bool ReadFromBrowser(char* data, std::size_t size);
bool WriteToBrowser(const char* data, std::size_t size);

class Wallet {
public:
    enum class Answer { Ready, Lost, BrowserGone };

    virtual ~Wallet() = default;
    virtual bool Send(const char* data, std::size_t size) = 0;
    // Waits for the reply, which may depend on the user. If the browser closes its side
    // meanwhile, the connection is dropped and PQC Wallet withdraws its question.
    virtual Answer Wait() = 0;
    virtual bool Receive(char* data, std::size_t size) = 0;
};

// Null if PQC Wallet is not available. Messages can hold passwords, so it connects only to
// a program of the same user.
std::unique_ptr<Wallet> Connect();

} // namespace BridgeSystem
