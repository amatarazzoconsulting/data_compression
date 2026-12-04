#pragma once

#include <cstddef>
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
    output.reserve((nibbles.size() + 1) / 2);
    for (size_t i = 0; i + 1 < nibbles.size(); i += 2)
        output.push_back(static_cast<uint8_t>((nibbles[i] << 4) | (nibbles[i + 1] & 0x0F)));
    return output;
}

inline std::vector<uint8_t> encode(const std::string& text) {
    return joinNibbles(splitToNibbles(std::vector<uint8_t>(text.begin(), text.end())));
}

inline std::string decode(const std::vector<uint8_t>& encoded) {
    std::vector<uint8_t> nibbles;
    nibbles.reserve(encoded.size() * 2);
    for (uint8_t byte : encoded) {
        nibbles.push_back(byte >> 4);
        nibbles.push_back(byte & 0x0F);
    }
    std::vector<uint8_t> bytes = joinNibbles(nibbles);
    return std::string(bytes.begin(), bytes.end());
}

} // namespace nibblestream
