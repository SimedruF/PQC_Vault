#include "WebOrigin.h"

#include "ada.h"

#include <algorithm>
#include <cctype>
#include <string_view>

namespace {

constexpr std::size_t MAX_ADDRESS_LENGTH = 2048;
constexpr std::size_t MAX_ORIGIN_LENGTH = 300;
constexpr std::string_view HTTPS = "https://";

std::string LowerAscii(std::string_view text) {
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    });
    return lower;
}

} // namespace

namespace WebOrigin {

bool Normalize(const std::string& text, std::string& origin) {
    origin.clear();
    const auto first = text.find_first_not_of(' ');
    if (first == std::string::npos || text.size() > MAX_ADDRESS_LENGTH) {
        return false;
    }
    std::string address = text.substr(first, text.find_last_not_of(' ') - first + 1);
    if (std::any_of(address.begin(), address.end(), [](unsigned char c) {
            return c <= 0x20 || c == 0x7f || c == '\\';
        })) {
        return false;
    }

    const bool hasScheme = address.find("://") != std::string::npos;
    if (hasScheme && LowerAscii(std::string_view(address).substr(0, HTTPS.size())) != HTTPS) {
        return false;
    }
    if (!hasScheme) {
        address.insert(0, HTTPS);
    }

    // Authority exactly as typed, to detect values that the parser reinterprets.
    const std::size_t end = address.find_first_of("/?#", HTTPS.size());
    const std::string typed = address.substr(
        HTTPS.size(), end == std::string::npos ? end : end - HTTPS.size());
    if (typed.empty() || typed.find('@') != std::string::npos) {
        return false;
    }

    const auto url = ada::parse<ada::url_aggregator>(address);
    if (!url || url->get_protocol() != "https:" || url->get_hostname().empty()) {
        return false;
    }
    const std::string host(url->get_hostname());
    if (!hasScheme && host.find('.') == std::string::npos) {
        return false;
    }
    // The parser turns "1234" or "0x7f.1" into an IPv4 address.
    if (host.find_first_not_of("0123456789.") == std::string::npos &&
        typed.substr(0, typed.find(':')) != host) {
        return false;
    }

    const std::string result(url->get_origin());
    if (result.rfind(HTTPS, 0) != 0 || result.size() > MAX_ORIGIN_LENGTH) {
        return false;
    }
    origin = result;
    return true;
}

std::string DisplayHost(const std::string& origin) {
    return origin.rfind(HTTPS, 0) == 0 ? origin.substr(HTTPS.size()) : origin;
}

} // namespace WebOrigin
