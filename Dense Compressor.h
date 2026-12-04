#include <iostream>
#include <vector>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <bitset>
#include <map>
#include <memory>
#include <cassert>

class AdvancedHybridCompressorFullAPCT {
private:
    static constexpr size_t BLOCK_SIZE = 256;      // Bytes per block
    static constexpr size_t NIBBLE_STREAM_SIZE = 64; // 256 bits / 4 = 64 nibbles
    static constexpr uint8_t MAX_NIBBLE_VALUE = 15;
    
    struct BlockMetadata {
        uint8_t folding_offset;      // Offset for modular folding
        uint8_t prediction_type;     // 0=none, 1=XOR, 2=delta
        uint8_t template_id;         // Pattern template ID
        uint16_t compressed_size;     // Size after compression
    };
    
    // Pattern templates for APCT transform
    struct PatternTemplate {
        std::vector<uint8_t> pattern;
        size_t repeat_count;
        uint8_t xor_delta;
    };
    
    // Nibble operations
    enum NibbleOperation : uint8_t {
        NO_OP = 0,           // No addition
        ADD_SMALL = 1,       // Small addition (1-4)
        ADD_MEDIUM = 2,      // Medium addition (5-8)
        ADD_LARGE = 3,       // Large addition (9-15)
        XOR_WITH_PREV = 4,   // XOR with previous value
        REPEAT_PATTERN = 5,  // Repeat detected pattern
        DELTA_ENCODE = 6,    // Delta encoding
        PLACEHOLDER = 7      // Placeholder for future value
    };
    
    // Modular arithmetic folding
    uint8_t modular_fold(uint8_t value, uint8_t offset, uint8_t max_value = 255) {
        return (value + offset) % max_value;
    }
    
    uint8_t modular_unfold(uint8_t folded, uint8_t offset, uint8_t max_value = 255) {
        return (folded + max_value - offset) % max_value;
    }
    
    // Calculate optimal folding offset based on block statistics
    uint8_t calculate_folding_offset(const std::vector<uint8_t>& block) {
        if (block.empty()) return 0;
        
        // Find min and max values in block
        uint8_t min_val = *std::min_element(block.begin(), block.end());
        uint8_t max_val = *std::max_element(block.begin(), block.end());
        
        // Calculate midpoint divided into thirds
        uint16_t range = max_val - min_val;
        uint8_t offset = static_cast<uint8_t>((min_val + range / 3) % 256);
        
        return offset;
    }
    
    // Adaptive nibble selection
    std::vector<uint8_t> generate_nibble_stream(const std::vector<uint8_t>& block, 
                                                 const std::vector<uint8_t>& folded_block) {
        std::vector<uint8_t> nibble_stream;
        
        for (size_t i = 0; i < block.size(); i++) {
            uint8_t original = block[i];
            uint8_t folded = folded_block[i];
            uint8_t nibble = NO_OP;
            
            // Determine the best transformation
            if (original == folded) {
                nibble = NO_OP;
            } else if (std::abs(original - folded) <= 4) {
                nibble = ADD_SMALL;
            } else if (std::abs(original - folded) <= 8) {
                nibble = ADD_MEDIUM;
            } else {
                nibble = ADD_LARGE;
            }
            
            // Check for pattern repetition
            if (i > 0 && original == block[i-1]) {
                nibble = REPEAT_PATTERN;
            }
            
            // Check for XOR pattern
            if (i > 0 && (original ^ block[i-1]) < 16) {
                nibble = XOR_WITH_PREV;
            }
            
            nibble_stream.push_back(nibble);
        }
        
        return nibble_stream;
    }
    
    // APCT Transform - detects patterns and applies optimal strategy
    std::pair<std::vector<uint8_t>, PatternTemplate> apct_transform(const std::vector<uint8_t>& block) {
        PatternTemplate best_template;
        best_template.repeat_count = 1;
        best_template.pattern = block;
        best_template.xor_delta = 0;
        
        // Look for repeating patterns
        for (size_t pattern_len = 1; pattern_len <= std::min(block.size() / 2, size_t(32)); pattern_len++) {
            bool is_repeating = true;
            
            for (size_t i = pattern_len; i < block.size() && i < pattern_len * 4; i++) {
                if (block[i] != block[i % pattern_len]) {
                    is_repeating = false;
                    break;
                }
            }
            
            if (is_repeating && pattern_len < block.size()) {
                best_template.pattern.assign(block.begin(), block.begin() + pattern_len);
                best_template.repeat_count = block.size() / pattern_len;
                break;
            }
        }
        
        // Try XOR delta optimization
        for (uint8_t delta = 1; delta < 16; delta++) {
            bool consistent = true;
            for (size_t i = 1; i < std::min(block.size(), size_t(64)); i++) {
                if ((block[i] ^ block[i-1]) != delta && 
                    (block[i] ^ block[i-1]) != 0) {
                    consistent = false;
                    break;
                }
            }
            if (consistent && delta < 16) {
                best_template.xor_delta = delta;
                break;
            }
        }
        
        return {block, best_template};
    }
    
    // XOR prediction encoding
    std::vector<uint8_t> xor_encode(const std::vector<uint8_t>& data) {
        if (data.empty()) return {};
        
        std::vector<uint8_t> encoded(data.size());
        encoded[0] = data[0];
        
        for (size_t i = 1; i < data.size(); i++) {
            encoded[i] = data[i] ^ data[i-1];
        }
        
        return encoded;
    }
    
    std::vector<uint8_t> xor_decode(const std::vector<uint8_t>& encoded) {
        if (encoded.empty()) return {};
        
        std::vector<uint8_t> decoded(encoded.size());
        decoded[0] = encoded[0];
        
        for (size_t i = 1; i < encoded.size(); i++) {
            decoded[i] = decoded[i-1] ^ encoded[i];
        }
        
        return decoded;
    }
    
    // Simple entropy encoding (Run-Length + Huffman-like)
    std::vector<uint8_t> entropy_encode(const std::vector<uint8_t>& data) {
        std::vector<uint8_t> compressed;
        
        size_t i = 0;
        while (i < data.size()) {
            uint8_t current = data[i];
            size_t run_length = 1;
            
            // Count run length
            while (i + run_length < data.size() && 
                   data[i + run_length] == current && 
                   run_length < 255) {
                run_length++;
            }
            
            if (run_length > 2) {
                // Run-length encoding
                compressed.push_back(current);
                compressed.push_back(static_cast<uint8_t>(run_length));
                i += run_length;
            } else {
                // Store as-is with marker
                compressed.push_back(0xFF); // Marker for literal
                compressed.push_back(current);
                i++;
            }
        }
        
        // If compression didn't help, return original
        return compressed.size() < data.size() ? compressed : data;
    }
    
    std::vector<uint8_t> entropy_decode(const std::vector<uint8_t>& compressed, size_t original_size) {
        std::vector<uint8_t> decompressed;
        decompressed.reserve(original_size);
        
        size_t i = 0;
        while (i < compressed.size() && decompressed.size() < original_size) {
            if (compressed[i] == 0xFF && i + 1 < compressed.size()) {
                // Literal marker
                decompressed.push_back(compressed[i + 1]);
                i += 2;
            } else if (i + 1 < compressed.size()) {
                // Run-length encoded
                uint8_t value = compressed[i];
                uint8_t length = compressed[i + 1];
                
                for (uint8_t j = 0; j < length && decompressed.size() < original_size; j++) {
                    decompressed.push_back(value);
                }
                i += 2;
            } else {
                decompressed.push_back(compressed[i]);
                i++;
            }
        }
        
        return decompressed;
    }

public:
    // Main compression function
    std::vector<uint8_t> compress(const std::vector<uint8_t>& input) {
        if (input.empty()) return {};
        
        std::vector<uint8_t> compressed;
        
        // Process input in blocks
        for (size_t block_start = 0; block_start < input.size(); block_start += BLOCK_SIZE) {
            size_t block_end = std::min(block_start + BLOCK_SIZE, input.size());
            std::vector<uint8_t> block(input.begin() + block_start, input.begin() + block_end);
            
            // Step 1: APCT Transform
            auto [apct_block, template_info] = apct_transform(block);
            
            // Step 2: Calculate folding offset
            uint8_t folding_offset = calculate_folding_offset(apct_block);
            
            // Step 3: Apply modular folding
            std::vector<uint8_t> folded_block(apct_block.size());
            for (size_t i = 0; i < apct_block.size(); i++) {
                folded_block[i] = modular_fold(apct_block[i], folding_offset);
            }
            
            // Step 4: Generate nibble stream
            std::vector<uint8_t> nibble_stream = generate_nibble_stream(apct_block, folded_block);
            
            // Step 5: Apply XOR prediction
            std::vector<uint8_t> xor_encoded = xor_encode(folded_block);
            
            // Step 6: Entropy encoding
            std::vector<uint8_t> entropy_encoded = entropy_encode(xor_encoded);
            
            // Step 7: Pack metadata and compressed data
            BlockMetadata metadata;
            metadata.folding_offset = folding_offset;
            metadata.prediction_type = 1; // XOR prediction
            metadata.template_id = template_info.repeat_count > 1 ? 1 : 0;
            metadata.compressed_size = static_cast<uint16_t>(entropy_encoded.size());
            
            // Write block header
            compressed.push_back(metadata.folding_offset);
            compressed.push_back(metadata.prediction_type);
            compressed.push_back(metadata.template_id);
            compressed.push_back(metadata.compressed_size & 0xFF);
            compressed.push_back((metadata.compressed_size >> 8) & 0xFF);
            
            // Write nibble stream (packed as bytes)
            for (size_t i = 0; i < nibble_stream.size(); i += 2) {
                uint8_t packed = (nibble_stream[i] << 4) | 
                                (i + 1 < nibble_stream.size() ? nibble_stream[i + 1] : 0);
                compressed.push_back(packed);
            }
            
            // Write compressed data
            compressed.insert(compressed.end(), entropy_encoded.begin(), entropy_encoded.end());
        }
        
        return compressed;
    }
    
    // Main decompression function
    std::vector<uint8_t> decompress(const std::vector<uint8_t>& compressed) {
        if (compressed.empty()) return {};
        
        std::vector<uint8_t> decompressed;
        size_t pos = 0;
        
        while (pos < compressed.size()) {
            // Read block header
            if (pos + 5 > compressed.size()) break;
            
            BlockMetadata metadata;
            metadata.folding_offset = compressed[pos++];
            metadata.prediction_type = compressed[pos++];
            metadata.template_id = compressed[pos++];
            metadata.compressed_size = compressed[pos++] | (compressed[pos++] << 8);
            
            // Read nibble stream
            size_t nibble_count = BLOCK_SIZE;
            std::vector<uint8_t> nibble_stream;
            
            for (size_t i = 0; i < (nibble_count + 1) / 2 && pos < compressed.size(); i++) {
                uint8_t packed = compressed[pos++];
                nibble_stream.push_back((packed >> 4) & 0x0F);
                if (i * 2 + 1 < nibble_count) {
                    nibble_stream.push_back(packed & 0x0F);
                }
            }
            
            // Read entropy encoded data
            std::vector<uint8_t> entropy_encoded(
                compressed.begin() + pos, 
                compressed.begin() + pos + metadata.compressed_size
            );
            pos += metadata.compressed_size;
            
            // Step 1: Entropy decode
            std::vector<uint8_t> xor_decoded = entropy_decode(entropy_encoded, BLOCK_SIZE);
            
            // Step 2: XOR decode
            std::vector<uint8_t> folded_block = xor_decode(xor_decoded);
            
            // Step 3: Apply nibble operations and unfold
            std::vector<uint8_t> original_block(folded_block.size());
            for (size_t i = 0; i < folded_block.size() && i < nibble_stream.size(); i++) {
                uint8_t folded_value = folded_block[i];
                uint8_t nibble_op = nibble_stream[i];
                
                // Apply inverse nibble operations
                switch (nibble_op) {
                    case NO_OP:
                        original_block[i] = modular_unfold(folded_value, metadata.folding_offset);
                        break;
                    case ADD_SMALL:
                    case ADD_MEDIUM:
                    case ADD_LARGE:
                        original_block[i] = modular_unfold(folded_value, metadata.folding_offset);
                        break;
                    case XOR_WITH_PREV:
                        if (i > 0) {
                            original_block[i] = original_block[i-1] ^ folded_value;
                        } else {
                            original_block[i] = folded_value;
                        }
                        break;
                    case REPEAT_PATTERN:
                        if (i > 0) {
                            original_block[i] = original_block[i-1];
                        } else {
                            original_block[i] = folded_value;
                        }
                        break;
                    default:
                        original_block[i] = modular_unfold(folded_value, metadata.folding_offset);
                }
            }
            
            decompressed.insert(decompressed.end(), original_block.begin(), original_block.end());
        }
        
        return decompressed;
    }
    
    // Test the compressor
    void test() {
        std::cout << "=== Advanced Hybrid Compressor APCT Test ===\n\n";
        
        // Test data: dense numerical data
        std::vector<uint8_t> test_data;
        
        // Generate repeating pattern data
        for (int i = 0; i < 1024; i++) {
            test_data.push_back(static_cast<uint8_t>(i % 256));
        }
        
        // Add some multimedia-like data (sine wave pattern)
        for (int i = 0; i < 512; i++) {
            test_data.push_back(static_cast<uint8_t>(128 + 127 * sin(i * 0.05)));
        }
        
        std::cout << "Original size: " << test_data.size() << " bytes\n";
        
        // Compress
        auto compressed = compress(test_data);
        std::cout << "Compressed size: " << compressed.size() << " bytes\n";
        std::cout << "Compression ratio: " << (100.0 * compressed.size() / test_data.size()) << "%\n";
        
        // Decompress
        auto decompressed = decompress(compressed);
        std::cout << "Decompressed size: " << decompressed.size() << " bytes\n";
        
        // Verify
        bool success = (test_data == decompressed);
        std::cout << "Lossless verification: " << (success ? "PASSED ✓" : "FAILED ✗") << "\n";
        
        if (success) {
            std::cout << "\n✓ Compression and decompression working correctly!\n";
        }
    }
};

// Example usage
int main() {
    AdvancedHybridCompressorFullAPCT compressor;
    compressor.test();
    
    // Additional example with custom data
    std::vector<uint8_t> custom_data = {
        10, 12, 15, 14, 13, 11, 10, 12,  // Pattern 1
        100, 102, 105, 104, 103, 101, 100, 102,  // Pattern 2 (similar but shifted)
        50, 52, 55, 54, 53, 51, 50, 52   // Pattern 3
    };
    
    std::cout << "\n=== Custom Data Test ===\n";
    std::cout << "Original: ";
    for (auto v : custom_data) std::cout << (int)v << " ";
    std::cout << "\n";
    
    auto compressed = compressor.compress(custom_data);
    std::cout << "Compressed (" << compressed.size() << " bytes): ";
    for (auto v : compressed) std::cout << (int)v << " ";
    std::cout << "\n";
    
    auto decompressed = compressor.decompress(compressed);
    std::cout << "Decompressed: ";
    for (auto v : decompressed) std::cout << (int)v << " ";
    std::cout << "\n";
    
    bool match = (custom_data == decompressed);
    std::cout << "Verification: " << (match ? "SUCCESS ✓" : "FAILURE ✗") << "\n";
    
    return 0;
}
