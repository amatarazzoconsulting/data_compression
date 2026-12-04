#pragma once

#include <cstdint>
#include <vector>

namespace densecompressor {

inline std::vector<uint8_t> modularFold(const std::vector<uint8_t>& input, uint8_t offset) {
    std::vector<uint8_t> result;
    result.reserve(input.size());
    for (uint8_t value : input) {
        result.push_back(static_cast<uint8_t>((static_cast<unsigned>(value) + offset) & 0xFF));
    }
    return result;
}

inline std::vector<uint8_t> modularUnfold(const std::vector<uint8_t>& folded, uint8_t offset) {
    std::vector<uint8_t> result;
    result.reserve(folded.size());
    for (uint8_t value : folded) {
        result.push_back(static_cast<uint8_t>((static_cast<int>(value) - offset) & 0xFF));
    }
    return result;
}

inline std::vector<uint8_t> xorPredict(const std::vector<uint8_t>& input) {
    std::vector<uint8_t> result(input.size());
    if (input.empty()) return result;
    result[0] = input[0];
    for (size_t i = 1; i < input.size(); ++i) result[i] = input[i] ^ input[i - 1];
    return result;
}

inline std::vector<uint8_t> xorReconstruct(const std::vector<uint8_t>& predicted) {
    std::vector<uint8_t> result(predicted.size());
    if (predicted.empty()) return result;
    result[0] = predicted[0];
    for (size_t i = 1; i < predicted.size(); ++i) result[i] = predicted[i] ^ result[i - 1];
    return result;
}

} // namespace densecompressor
