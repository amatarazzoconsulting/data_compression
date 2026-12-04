#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace densecompressor {

inline uint8_t calculateFoldingOffset(const std::vector<uint8_t>& block) {
    if (block.empty()) return 0;
    uint8_t minValue = *std::min_element(block.begin(), block.end());
    uint8_t maxValue = *std::max_element(block.begin(), block.end());
    uint16_t range = static_cast<uint16_t>(maxValue) - minValue;
    return static_cast<uint8_t>((minValue + range / 3) % 256);
}

inline uint8_t modularFold(uint8_t value, uint8_t offset, uint8_t maxValue = 255) {
    return static_cast<uint8_t>((static_cast<unsigned>(value) + offset) % maxValue);
}

inline uint8_t modularUnfold(uint8_t folded, uint8_t offset, uint8_t maxValue = 255) {
    return static_cast<uint8_t>((folded + maxValue - offset) % maxValue);
}

inline std::vector<uint8_t> xorEncode(const std::vector<uint8_t>& data) {
    if (data.empty()) return {};
    std::vector<uint8_t> encoded(data.size());
    encoded[0] = data[0];
    for (size_t i = 1; i < data.size(); ++i)
        encoded[i] = data[i] ^ data[i - 1];
    return encoded;
}

inline std::vector<uint8_t> xorDecode(const std::vector<uint8_t>& encoded) {
    if (encoded.empty()) return {};
    std::vector<uint8_t> decoded(encoded.size());
    decoded[0] = encoded[0];
    for (size_t i = 1; i < encoded.size(); ++i)
        decoded[i] = decoded[i - 1] ^ encoded[i];
    return decoded;
}

inline std::vector<uint8_t> entropyEncode(const std::vector<uint8_t>& data) {
    std::vector<uint8_t> compressed;
    size_t i = 0;
    while (i < data.size()) {
        uint8_t current = data[i];
        size_t runLength = 1;
        while (i + runLength < data.size() && data[i + runLength] == current && runLength < 255)
            ++runLength;

        if (runLength > 2) {
            compressed.push_back(current);
            compressed.push_back(static_cast<uint8_t>(runLength));
            i += runLength;
        } else {
            compressed.push_back(0xFF);
            compressed.push_back(current);
            ++i;
        }
    }
    return compressed.size() < data.size() ? compressed : data;
}

inline std::vector<uint8_t> entropyDecode(const std::vector<uint8_t>& compressed,
                                          size_t originalSize) {
    std::vector<uint8_t> decompressed;
    decompressed.reserve(originalSize);
    size_t i = 0;
    while (i < compressed.size() && decompressed.size() < originalSize) {
        if (compressed[i] == 0xFF && i + 1 < compressed.size()) {
            decompressed.push_back(compressed[i + 1]);
            i += 2;
        } else if (i + 1 < compressed.size()) {
            uint8_t value = compressed[i];
            uint8_t length = compressed[i + 1];
            for (uint8_t j = 0; j < length && decompressed.size() < originalSize; ++j)
                decompressed.push_back(value);
            i += 2;
        } else {
            decompressed.push_back(compressed[i]);
            ++i;
        }
    }
    return decompressed;
}

class AdvancedHybridCompressorFullAPCT {
private:
    static constexpr size_t BLOCK_SIZE = 256;

    struct BlockMetadata {
        uint8_t foldingOffset;
        uint8_t predictionType;
        uint8_t templateId;
        uint16_t compressedSize;
    };

public:
    std::vector<uint8_t> compress(const std::vector<uint8_t>& input) {
        if (input.empty()) return {};
        std::vector<uint8_t> compressed;

        for (size_t blockStart = 0; blockStart < input.size(); blockStart += BLOCK_SIZE) {
            size_t blockEnd = std::min(blockStart + BLOCK_SIZE, input.size());
            std::vector<uint8_t> block(input.begin() + blockStart, input.begin() + blockEnd);

            uint8_t foldingOffset = calculateFoldingOffset(block);
            std::vector<uint8_t> foldedBlock(block.size());
            for (size_t i = 0; i < block.size(); ++i)
                foldedBlock[i] = modularFold(block[i], foldingOffset);

            std::vector<uint8_t> xorEncoded = xorEncode(foldedBlock);
            std::vector<uint8_t> entropyEncoded = entropyEncode(xorEncoded);

            BlockMetadata metadata{};
            metadata.foldingOffset = foldingOffset;
            metadata.predictionType = 1;
            metadata.templateId = 0;
            metadata.compressedSize = static_cast<uint16_t>(entropyEncoded.size());

            compressed.push_back(metadata.foldingOffset);
            compressed.push_back(metadata.predictionType);
            compressed.push_back(metadata.templateId);
            compressed.push_back(static_cast<uint8_t>(metadata.compressedSize & 0xFF));
            compressed.push_back(static_cast<uint8_t>((metadata.compressedSize >> 8) & 0xFF));

            size_t nibbleCount = block.size();
            for (size_t i = 0; i < nibbleCount; i += 2) {
                uint8_t first = 0;
                uint8_t second = i + 1 < nibbleCount ? 0 : 0;
                compressed.push_back(static_cast<uint8_t>((first << 4) | second));
            }

            compressed.insert(compressed.end(), entropyEncoded.begin(), entropyEncoded.end());
        }
        return compressed;
    }

    std::vector<uint8_t> decompress(const std::vector<uint8_t>& compressed) {
        if (compressed.empty()) return {};
        std::vector<uint8_t> decompressed;
        size_t position = 0;

        while (position < compressed.size()) {
            if (position + 5 > compressed.size()) break;

            uint8_t foldingOffset = compressed[position++];
            position++;
            position++;
            uint16_t compressedSize = static_cast<uint16_t>(compressed[position]) |
                                      (static_cast<uint16_t>(compressed[position + 1]) << 8);
            position += 2;

            if (position + compressedSize > compressed.size()) break;
            std::vector<uint8_t> entropyEncoded(compressed.begin() + position,
                                                compressed.begin() + position + compressedSize);
            position += compressedSize;

            std::vector<uint8_t> xorDecoded = entropyDecode(entropyEncoded, BLOCK_SIZE);
            std::vector<uint8_t> foldedBlock = xorDecode(xorDecoded);
            std::vector<uint8_t> originalBlock(foldedBlock.size());
            for (size_t i = 0; i < foldedBlock.size(); ++i)
                originalBlock[i] = modularUnfold(foldedBlock[i], foldingOffset);

            decompressed.insert(decompressed.end(), originalBlock.begin(), originalBlock.end());
        }
        return decompressed;
    }
};

} // namespace densecompressor
