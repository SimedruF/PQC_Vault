#pragma once

#include <cctype>
#include <cstddef>
#include <map>
#include <sstream>
#include <string>
#include <vector>

// Flat string map with two text encodings:
// - toEscapedString()/parseEscaped(): strict and canonical, used for all new data;
// - toJsonString()/parseFromString(): the original unescaped encoding, which is
//   ambiguous for quotes, braces and backslashes. Kept only to read older files.
struct SimpleJSON {
    std::map<std::string, std::string> data;
    
    std::string& operator[](const std::string& key) {
        return data[key];
    }
    
    const std::string& operator[](const std::string& key) const {
        static std::string empty;
        auto it = data.find(key);
        return it != data.end() ? it->second : empty;
    }
    
    bool isMember(const std::string& key) const {
        return data.find(key) != data.end();
    }
    
    std::vector<std::string> getMemberNames() const {
        std::vector<std::string> names;
        for (const auto& pair : data) {
            names.push_back(pair.first);
        }
        return names;
    }
    
    std::string toJsonString() const {
        std::stringstream ss;
        ss << "{";
        bool first = true;
        for (const auto& pair : data) {
            if (!first) ss << ",";
            ss << "\"" << pair.first << "\":\"" << pair.second << "\"";
            first = false;
        }
        ss << "}";
        return ss.str();
    }
    
    // Simple JSON parser for basic key-value pairs
    bool parseFromString(const std::string& json_str) {
        data.clear();
        
        // Simple but effective JSON parsing for our specific format
        size_t pos = 0;
        while (pos < json_str.length()) {
            // Find opening quote for key
            size_t key_start = json_str.find("\"", pos);
            if (key_start == std::string::npos) break;
            key_start++;
            
            // Find closing quote for key
            size_t key_end = json_str.find("\"", key_start);
            if (key_end == std::string::npos) break;
            
            std::string key = json_str.substr(key_start, key_end - key_start);
            
            // Find colon
            size_t colon_pos = json_str.find(":", key_end);
            if (colon_pos == std::string::npos) break;
            
            // Skip whitespace after colon
            size_t value_start = colon_pos + 1;
            while (value_start < json_str.length() && isspace(json_str[value_start])) {
                value_start++;
            }
            
            if (value_start >= json_str.length()) break;
            
            std::string value;
            if (json_str[value_start] == '"') {
                // String value
                value_start++; // Skip opening quote
                size_t value_end = value_start;
                
                // Find closing quote, handling nested JSON
                int brace_depth = 0;
                bool escaped = false;
                
                while (value_end < json_str.length()) {
                    char c = json_str[value_end];
                    
                    if (escaped) {
                        escaped = false;
                        value_end++;
                        continue;
                    }
                    
                    if (c == '\\') {
                        escaped = true;
                        value_end++;
                        continue;
                    }
                    
                    if (c == '{') brace_depth++;
                    else if (c == '}') brace_depth--;
                    else if (c == '"' && brace_depth == 0) {
                        // Found the closing quote
                        break;
                    }
                    
                    value_end++;
                }
                
                if (value_end < json_str.length()) {
                    value = json_str.substr(value_start, value_end - value_start);
                    pos = value_end + 1;
                } else {
                    break;
                }
            } else {
                // Non-string value
                size_t value_end = json_str.find_first_of(",}", value_start);
                if (value_end == std::string::npos) {
                    value = json_str.substr(value_start);
                    pos = json_str.length();
                } else {
                    value = json_str.substr(value_start, value_end - value_start);
                    pos = value_end;
                }
                
                // Trim whitespace
                while (!value.empty() && isspace(value.back())) {
                    value.pop_back();
                }
            }
            
            data[key] = value;
            
            // Move to next key-value pair
            pos = json_str.find(",", pos);
            if (pos == std::string::npos) break;
            pos++;
        }
        
        return !data.empty();
    }

    std::string toEscapedString() const {
        std::string output = "{";
        for (const auto& [key, value] : data) {
            if (output.size() > 1) output += ',';
            appendEscaped(output, key);
            output += ':';
            appendEscaped(output, value);
        }
        output += '}';
        return output;
    }

    // Accepts exactly the output of toEscapedString(): no whitespace, unique keys
    // in ascending order, canonical escapes and no trailing data.
    bool parseEscaped(const std::string& text) {
        data.clear();
        if (parseEscapedMembers(text)) {
            return true;
        }
        data.clear();
        return false;
    }

private:
    static bool needsHexEscape(unsigned char c) { return c < 0x20 || c == 0x7f; }

    static void appendEscaped(std::string& output, const std::string& value) {
        constexpr char digits[] = "0123456789abcdef";
        output += '"';
        for (const char raw : value) {
            const auto c = static_cast<unsigned char>(raw);
            if (raw == '"' || raw == '\\') {
                output += '\\';
                output += raw;
            } else if (needsHexEscape(c)) {
                output += "\\u00";
                output += digits[c >> 4U];
                output += digits[c & 0x0fU];
            } else {
                output += raw;
            }
        }
        output += '"';
    }

    static int hexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    }

    static bool readEscaped(const std::string& text, std::size_t& pos, std::string& value) {
        if (pos >= text.size() || text[pos] != '"') return false;
        ++pos;
        while (pos < text.size()) {
            const char c = text[pos++];
            if (c == '"') return true;
            if (needsHexEscape(static_cast<unsigned char>(c))) return false;
            if (c != '\\') {
                value += c;
                continue;
            }
            if (pos >= text.size()) return false;
            const char escape = text[pos++];
            if (escape == '"' || escape == '\\') {
                value += escape;
                continue;
            }
            if (escape != 'u' || text.size() - pos < 4 || text[pos] != '0' ||
                text[pos + 1] != '0') {
                return false;
            }
            const int high = hexDigit(text[pos + 2]);
            const int low = hexDigit(text[pos + 3]);
            if (high < 0 || low < 0 ||
                !needsHexEscape(static_cast<unsigned char>(high * 16 + low))) {
                return false;
            }
            value += static_cast<char>(high * 16 + low);
            pos += 4;
        }
        return false;
    }

    bool parseEscapedMembers(const std::string& text) {
        if (text == "{}") return true;
        if (text.empty() || text[0] != '{') return false;
        std::size_t pos = 1;
        while (true) {
            std::string key;
            if (!readEscaped(text, pos, key) ||
                (!data.empty() && key <= data.rbegin()->first) ||
                pos >= text.size() || text[pos++] != ':' ||
                !readEscaped(text, pos, data[key]) || pos >= text.size()) {
                return false;
            }
            const char separator = text[pos++];
            if (separator == '}') return pos == text.size();
            if (separator != ',') return false;
        }
    }
};
