#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nibblestream {

inline std::vector<uint8_t> splitToNibbles(const std::vector<uint8_t>& input) {
    std::vector<uint8_t> nibbles;
    nibbles.reserve(input.size() * 2);
    for (uint8_t byte : input) {
        nibbles.push_back(byte >> 4);
        nibbles.push_back(byte & 0x0F);
    }
    return nibbles;
}

inline std::vector<uint8_t> joinNibbles(const std::vector<uint8_t>& nibbles) {
    std::vector<uint8_t> output;
    for (size_t i = 0; i + 1 < nibbles.size(); i += 2) {
        output.push_back(static_cast<uint8_t>((nibbles[i] << 4) | (nibbles[i + 1] & 0x0F)));
    }
    return output;
}

} // namespace nibblestream
