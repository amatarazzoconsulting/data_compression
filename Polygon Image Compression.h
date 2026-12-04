#pragma once

#include <cstdint>
#include <vector>

namespace polygoncompression {

struct Pixel {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

inline std::vector<uint8_t> encodePixels(const std::vector<Pixel>& pixels) {
    std::vector<uint8_t> output;
    output.reserve(pixels.size() * 3);
    for (const Pixel& pixel : pixels) {
        output.push_back(pixel.r);
        output.push_back(pixel.g);
        output.push_back(pixel.b);
    }
    return output;
}

inline std::vector<Pixel> decodePixels(const std::vector<uint8_t>& encoded) {
    std::vector<Pixel> pixels;
    pixels.reserve(encoded.size() / 3);
    for (size_t i = 0; i + 2 < encoded.size(); i += 3) {
        pixels.push_back({encoded[i], encoded[i + 1], encoded[i + 2]});
    }
    return pixels;
}

inline std::vector<int16_t> residualEncode(const std::vector<Pixel>& pixels) {
    std::vector<int16_t> residuals;
    residuals.reserve(pixels.size() * 3);
    for (size_t i = 0; i < pixels.size(); ++i) {
        Pixel predicted = i == 0 ? Pixel{128, 128, 128} : pixels[i - 1];
        residuals.push_back(static_cast<int16_t>(pixels[i].r) - predicted.r);
        residuals.push_back(static_cast<int16_t>(pixels[i].g) - predicted.g);
        residuals.push_back(static_cast<int16_t>(pixels[i].b) - predicted.b);
    }
    return residuals;
}

inline std::vector<Pixel> residualDecode(const std::vector<int16_t>& residuals) {
    std::vector<Pixel> pixels;
    pixels.reserve(residuals.size() / 3);
    Pixel predicted{128, 128, 128};
    for (size_t i = 0; i + 2 < residuals.size(); i += 3) {
        Pixel current{
            static_cast<uint8_t>(std::clamp(static_cast<int>(predicted.r) + residuals[i], 0, 255)),
            static_cast<uint8_t>(std::clamp(static_cast<int>(predicted.g) + residuals[i + 1], 0, 255)),
            static_cast<uint8_t>(std::clamp(static_cast<int>(predicted.b) + residuals[i + 2], 0, 255))
        };
        pixels.push_back(current);
        predicted = current;
    }
    return pixels;
}

} // namespace polygoncompression
