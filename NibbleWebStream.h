#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nibblewebstream {

inline std::string minifyWhitespace(const std::string& input) {
    std::string output;
    bool previousWhitespace = false;
    for (char ch : input) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            if (!previousWhitespace) output.push_back(' ');
            previousWhitespace = true;
        } else {
            output.push_back(ch);
            previousWhitespace = false;
        }
    }
    return output;
}

inline std::vector<uint8_t> encode(const std::string& input) {
    std::string minified = minifyWhitespace(input);
    std::vector<uint8_t> result;
    result.reserve(minified.size());
    for (char ch : minified)
        result.push_back(static_cast<uint8_t>(ch));
    return result;
}

inline std::string decode(const std::vector<uint8_t>& encoded) {
    return std::string(encoded.begin(), encoded.end());
}

} // namespace nibblewebstream
