#include "BrowserLog.h"

#include <ctime>
#include <fstream>
#include <string>
#include <system_error>

bool BrowserLog::Write(const BrowserService::LogRecord& record) const {
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(file_, error);
    if (!error && size >= MAX_BYTES) {
        std::filesystem::rename(file_, file_.string() + ".1", error);
    }
    const bool created = !std::filesystem::exists(file_, error);

    char time[32] = {};
    const std::time_t now = std::time(nullptr);
    if (const std::tm* local = std::localtime(&now)) {
        std::strftime(time, sizeof(time), "%Y-%m-%d %H:%M:%S", local);
    }
    std::ofstream output(file_, std::ios::app);
    if (created) {
        std::filesystem::permissions(file_, std::filesystem::perms::owner_read |
                                                std::filesystem::perms::owner_write, error);
    }
    // The protocol accepts no control characters, so a name cannot forge a line.
    output << time << '\t' << (record.browser.empty() ? "-" : record.browser) << '\t'
           << (record.origin.empty() ? "-" : record.origin) << '\t'
           << BrowserProtocol::CommandName(record.command) << '\t'
           << BrowserProtocol::ErrorName(record.result) << '\n';
    output.flush();
    return output.good();
}
