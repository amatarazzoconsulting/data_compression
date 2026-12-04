#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace losslessaudio {

inline std::vector<uint8_t> muLawEncode(const std::vector<int16_t>& samples) {
    constexpr float mu = 255.0f;
    constexpr float limit = 32767.0f;
    std::vector<uint8_t> result;
    result.reserve(samples.size());

    for (int16_t sample : samples) {
        float sign = sample >= 0 ? 1.0f : -1.0f;
        float normalized = std::abs(static_cast<float>(sample)) / limit;
        float compressed = sign * std::log1p(mu * normalized) / std::log1p(mu);
        result.push_back(static_cast<uint8_t>(std::clamp((compressed + 1.0f) * 127.5f, 0.0f, 255.0f)));
    }
    return result;
}

inline std::vector<int16_t> muLawDecode(const std::vector<uint8_t>& encoded) {
    constexpr float mu = 255.0f;
    constexpr float limit = 32767.0f;
    std::vector<int16_t> result;
    result.reserve(encoded.size());

    for (uint8_t value : encoded) {
        float normalized = static_cast<float>(value) / 127.5f - 1.0f;
        float sign = normalized >= 0 ? 1.0f : -1.0f;
        float magnitude = (std::exp(std::abs(normalized) * std::log1p(mu)) - 1.0f) / mu;
        result.push_back(static_cast<int16_t>(std::clamp(sign * magnitude * limit, -32768.0f, 32767.0f)));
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

} // namespace losslessaudio
