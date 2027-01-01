#pragma once

#include <filesystem>

#include "BrowserService.h"

// Local record of what browsers asked for: time, browser, website, command, result.
// It never holds usernames, titles, passwords or tokens.
class BrowserLog {
public:
    static constexpr std::uintmax_t MAX_BYTES = 256 * 1024;

    explicit BrowserLog(std::filesystem::path file) : file_(std::move(file)) {}

    // Keeps one older file when the limit is reached.
    bool Write(const BrowserService::LogRecord& record) const;

private:
    std::filesystem::path file_;
};
