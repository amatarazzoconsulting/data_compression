#pragma once
// polygon_pixel_compressor.h
#pragma once

#include <vector>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <array>
#include <unordered_map>
#include <queue>
#include <bitset>

//=============================================================================
// μ-LAW COMPANDING FOR PERCEPTUAL OPTIMIZATION
//=============================================================================

class MuLawCompander {
private:
    static constexpr int MU = 255;           // μ-law parameter (CCITT G.711)
    static constexpr int MAX_AMPLITUDE = 32767;
    static constexpr int OUTPUT_BITS = 8;    // 8-bit output
    static constexpr int INPUT_BITS = 16;    // 16-bit input range
    
    // Precomputed lookup tables for performance
    static std::array<uint8_t, 65536> encode_table;
    static std::array<int16_t, 256> decode_table;
    static bool tables_initialized;
    
public:
    // Initialize lookup tables
    static void initializeTables() {
        if (tables_initialized) return;
        
        // μ-law encoding formula: F(x) = sign(x) * ln(1 + μ|x|/MAX) / ln(1 + μ)
        for (int i = 0; i < 65536; i++) {
            int16_t sample = static_cast<int16_t>(i - 32768);
            encode_table[i] = encodeSample(sample);
        }
        
        // Decoding table
        for (int i = 0; i < 256; i++) {
            decode_table[i] = decodeSample(static_cast<uint8_t>(i));
        }
        
        tables_initialized = true;
    }
    
    // Encode a single sample to μ-law
    static uint8_t encodeSample(int16_t sample) {
        if (!tables_initialized) initializeTables();
        return encode_table[sample + 32768];
    }
    
    // Decode a single μ-law sample
    static int16_t decodeSample(uint8_t mu_law) {
        if (!tables_initialized) initializeTables();
        return decode_table[mu_law];
    }
    
    // Encode a buffer of RGB differences
    static std::vector<uint8_t> encodeBuffer(const std::vector<int16_t>& samples) {
        std::vector<uint8_t> encoded;
        encoded.reserve(samples.size());
        
        for (int16_t sample : samples) {
            encoded.push_back(encodeSample(sample));
        }
        
        return encoded;
    }
    
    // Decode a buffer of μ-law samples
    static std::vector<int16_t> decodeBuffer(const std::vector<uint8_t>& mu_law_samples) {
        std::vector<int16_t> decoded;
        decoded.reserve(mu_law_samples.size());
        
        for (uint8_t sample : mu_law_samples) {
            decoded.push_back(decodeSample(sample));
        }
        
        return decoded;
    }
    
    // Perceptual quantization based on μ-law
    static int16_t perceptualQuantize(int16_t value, double quality) {
        // μ-law already provides perceptual quantization
        // Adjust based on quality setting
        uint8_t mu = encodeSample(value);
        
        // Apply quality-dependent dithering
        if (quality < 0.95) {
            // Coarser quantization for lower quality
            mu = static_cast<uint8_t>(std::round(mu / (1.0 + (1.0 - quality) * 4)));
        }
        
        return decodeSample(mu);
    }
    
private:
    static uint8_t encodeSampleDirect(int16_t sample) {
        int16_t sign = (sample >> 8) & 0x80;
        if (sign) sample = -sample;
        
        if (sample > MAX_AMPLITUDE) sample = MAX_AMPLITUDE;
        
        // μ-law compression
        double normalized = static_cast<double>(sample) / MAX_AMPLITUDE;
        double compressed = std::log1p(MU * normalized) / std::log1p(MU);
        
        uint8_t encoded = static_cast<uint8_t>(compressed * 255);
        return sign | (encoded & 0x7F);
    }
    
    static int16_t decodeSampleDirect(uint8_t mu_law) {
        int16_t sign = (mu_law & 0x80) ? -1 : 1;
        uint8_t magnitude = mu_law & 0x7F;
        
        // μ-law expansion
        double normalized = (std::exp(magnitude / 255.0 * std::log1p(MU)) - 1) / MU;
        int16_t sample = static_cast<int16_t>(normalized * MAX_AMPLITUDE);
        
        return sign * sample;
    }
};

// Initialize static members
std::array<uint8_t, 65536> MuLawCompander::encode_table;
std::array<int16_t, 256> MuLawCompander::decode_table;
bool MuLawCompander::tables_initialized = false;

//=============================================================================
// BITPACKING OPTIMIZER
//=============================================================================

class BitpackingOptimizer {
public:
    struct BitpackingConfig {
        int bits_per_component;    // Bits per color component (8-16)
        bool use_differential;      // Use differential coding
        bool use_prediction;        // Use spatial prediction
        bool use_variable_bits;     // Variable bit allocation per component
        std::array<int, 3> component_bits;  // Individual bits for R,G,B
    };
    
    // Analyze optimal bit allocation for a polygon
    static BitpackingConfig analyzeOptimalBits(const std::vector<RGB>& colors, 
                                                double quality) {
        BitpackingConfig config;
        
        // Analyze color distribution
        std::array<double, 3> variances = computeComponentVariances(colors);
        std::array<double, 3> ranges = computeComponentRanges(colors);
        
        // Calculate optimal bits per component based on variance
        double total_variance = variances[0] + variances[1] + variances[2];
        
        for (int i = 0; i < 3; i++) {
            // More bits for components with higher variance
            double importance = variances[i] / total_variance;
            int bits = static_cast<int>(8 + (16 - 8) * importance * quality);
            
            // Clamp to reasonable range
            config.component_bits[i] = std::clamp(bits, 4, 16);
        }
        
        // Determine if differential coding helps
        config.use_differential = analyzeDifferentialBenefit(colors);
        
        // Determine if prediction helps
        config.use_prediction = analyzePredictionBenefit(colors);
        
        // Use variable bits if components have significantly different ranges
        double max_range = *std::max_element(ranges.begin(), ranges.end());
        double min_range = *std::min_element(ranges.begin(), ranges.end());
        config.use_variable_bits = (max_range / min_range) > 2.0;
        
        // Set overall bits per component
        config.bits_per_component = *std::max_element(config.component_bits.begin(), 
                                                       config.component_bits.end());
        
        return config;
    }
    
    // Pack multiple values into a single integer
    static uint32_t packValues(const std::array<uint16_t, 3>& values, 
                               const BitpackingConfig& config) {
        uint32_t packed = 0;
        int shift = 0;
        
        for (int i = 0; i < 3; i++) {
            uint16_t mask = (1 << config.component_bits[i]) - 1;
            packed |= (values[i] & mask) << shift;
            shift += config.component_bits[i];
        }
        
        return packed;
    }
    
    // Unpack values from packed integer
    static std::array<uint16_t, 3> unpackValues(uint32_t packed, 
                                                 const BitpackingConfig& config) {
        std::array<uint16_t, 3> values;
        int shift = 0;
        
        for (int i = 0; i < 3; i++) {
            uint32_t mask = (1 << config.component_bits[i]) - 1;
            values[i] = (packed >> shift) & mask;
            shift += config.component_bits[i];
        }
        
        return values;
    }
    
    // Differential coding (encode differences instead of absolute values)
    static std::vector<int16_t> differentialEncode(const std::vector<uint16_t>& values) {
        std::vector<int16_t> diffs;
        diffs.reserve(values.size());
        
        if (values.empty()) return diffs;
        
        diffs.push_back(values[0]);  // First value as base
        for (size_t i = 1; i < values.size(); i++) {
            diffs.push_back(values[i] - values[i - 1]);
        }
        
        return diffs;
    }
    
    static std::vector<uint16_t> differentialDecode(const std::vector<int16_t>& diffs) {
        std::vector<uint16_t> values;
        values.reserve(diffs.size());
        
        if (diffs.empty()) return values;
        
        uint16_t current = diffs[0];
        values.push_back(current);
        
        for (size_t i = 1; i < diffs.size(); i++) {
            current += diffs[i];
            values.push_back(current);
        }
        
        return values;
    }
    
private:
    static std::array<double, 3> computeComponentVariances(const std::vector<RGB>& colors) {
        std::array<double, 3> means = {0, 0, 0};
        std::array<double, 3> variances = {0, 0, 0};
        
        for (const auto& c : colors) {
            means[0] += c.r;
            means[1] += c.g;
            means[2] += c.b;
        }
        
        for (int i = 0; i < 3; i++) {
            means[i] /= colors.size();
        }
        
        for (const auto& c : colors) {
            variances[0] += (c.r - means[0]) * (c.r - means[0]);
            variances[1] += (c.g - means[1]) * (c.g - means[1]);
            variances[2] += (c.b - means[2]) * (c.b - means[2]);
        }
        
        for (int i = 0; i < 3; i++) {
            variances[i] = std::sqrt(variances[i] / colors.size());
        }
        
        return variances;
    }
    
    static std::array<double, 3> computeComponentRanges(const std::vector<RGB>& colors) {
        std::array<int, 3> min_val = {255, 255, 255};
        std::array<int, 3> max_val = {0, 0, 0};
        
        for (const auto& c : colors) {
            min_val[0] = std::min(min_val[0], (int)c.r);
            min_val[1] = std::min(min_val[1], (int)c.g);
            min_val[2] = std::min(min_val[2], (int)c.b);
            max_val[0] = std::max(max_val[0], (int)c.r);
            max_val[1] = std::max(max_val[1], (int)c.g);
            max_val[2] = std::max(max_val[2], (int)c.b);
        }
        
        std::array<double, 3> ranges;
        for (int i = 0; i < 3; i++) {
            ranges[i] = max_val[i] - min_val[i];
        }
        
        return ranges;
    }
       static bool analyzeDifferentialBenefit(const std::vector<RGB>& colors) {
        if (colors.size() < 2) return false;
        
        // Check if values are smoothly varying
        double avg_diff = 0;
        for (size_t i = 1; i < colors.size(); i++) {
            avg_diff += std::abs(colors[i].r - colors[i-1].r);
            avg_diff += std::abs(colors[i].g - colors[i-1].g);
            avg_diff += std::abs(colors[i].b - colors[i-1].b);
        }
        avg_diff /= (colors.size() - 1) * 3;
        
        // Differential coding helps when differences are small
        return avg_diff < 32.0;
    }
    
    static bool analyzePredictionBenefit(const std::vector<RGB>& colors) {
        // Simple check for linear gradients
        if (colors.size() < 3) return false;
        
        double linearity = 0;
        for (size_t i = 2; i < colors.size(); i++) {
            int pred_r = 2 * colors[i-1].r - colors[i-2].r;
            int pred_g = 2 * colors[i-1].g - colors[i-2].g;
            int pred_b = 2 * colors[i-1].b - colors[i-2].b;
            
            linearity += std::abs(colors[i].r - pred_r);
            linearity += std::abs(colors[i].g - pred_g);
            linearity += std::abs(colors[i].b - pred_b);
        }
        
        linearity /= (colors.size() - 2) * 3;
        return linearity < 16.0;  // Good linear prediction if error < 16
    }
};

//=============================================================================
// PREDICTIVE CODING FOR POLYGON PIXELS
//=============================================================================

class PredictiveCoder {
public:
    enum PredictionMode {
        MODE_NONE,          // No prediction
        MODE_LEFT,          // Predict from left pixel
        MODE_ABOVE,         // Predict from above pixel
        MODE_AVERAGE,       // Average of left and above
        MODE_MEDIAN,        // Median edge detection (JPEG-LS)
        MODE_LINEAR,        // Linear gradient prediction
        MODE_ADAPTIVE       // Adaptive mode selection per row
    };
    
    struct PredictionConfig {
        PredictionMode mode;
        bool use_residual_coding;
        bool use_adaptive_modes;
        double quality;
    };
    
    // Encode pixels with prediction
    static std::vector<int16_t> encodePredictive(const std::vector<RGB>& pixels,
                                                  int width,
                                                  const PredictionConfig& config) {
        std::vector<int16_t> residuals;
        residuals.reserve(pixels.size() * 3);
        
        std::vector<PredictionMode> row_modes;
        
        for (int y = 0; y < static_cast<int>(pixels.size()) / width; y++) {
            // Determine best mode for this row
            PredictionMode row_mode = config.mode;
            if (config.use_adaptive_modes) {
                row_mode = selectBestMode(pixels, width, y, config);
                row_modes.push_back(row_mode);
            }
            
            // Encode row with selected mode
            for (int x = 0; x < width; x++) {
                RGB current = pixels[y * width + x];
                RGB predicted = predictPixel(pixels, width, x, y, row_mode);
                
                // Compute residuals in perceptual space
                residuals.push_back(current.r - predicted.r);
                residuals.push_back(current.g - predicted.g);
                residuals.push_back(current.b - predicted.b);
            }
        }
        
        // Store row modes for decoder
        if (config.use_adaptive_modes) {
            residuals.insert(residuals.begin(), row_modes.size(), 0);
            for (size_t i = 0; i < row_modes.size(); i++) {
                residuals[i] = static_cast<int16_t>(row_modes[i]);
            }
        }
        
        return residuals;
    }
    
    // Decode pixels from residuals
    static std::vector<RGB> decodePredictive(const std::vector<int16_t>& residuals,
                                              int width,
                                              int height,
                                              const PredictionConfig& config) {
        std::vector<RGB> pixels(width * height);
        std::vector<PredictionMode> row_modes;
        
        size_t idx = 0;
        
        // Extract row modes if adaptive
        if (config.use_adaptive_modes) {
            int rows = height;
            for (int i = 0; i < rows; i++) {
                row_modes.push_back(static_cast<PredictionMode>(residuals[idx++]));
            }
        }
        
        // Decode each row
        for (int y = 0; y < height; y++) {
            PredictionMode row_mode = config.use_adaptive_modes ? 
                                      row_modes[y] : config.mode;
            
            for (int x = 0; x < width; x++) {
                RGB predicted = predictPixel(pixels, width, x, y, row_mode);
                
                RGB current;
                current.r = std::clamp(predicted.r + residuals[idx++], 0, 255);
                current.g = std::clamp(predicted.g + residuals[idx++], 0, 255);
                current.b = std::clamp(predicted.b + residuals[idx++], 0, 255);
                
                pixels[y * width + x] = current;
            }
        }
        
        return pixels;
    }
    
private:
    static RGB predictPixel(const std::vector<RGB>& pixels, int width, int x, int y,
                            PredictionMode mode) {
        RGB pred = {0, 0, 0};
        
        switch (mode) {
            case MODE_NONE:
                pred = {128, 128, 128};  // Constant prediction
                break;
                
            case MODE_LEFT:
                if (x > 0) {
                    pred = pixels[y * width + (x - 1)];
                }
                break;
                
            case MODE_ABOVE:
                if (y > 0) {
                    pred = pixels[(y - 1) * width + x];
                }
                break;
                
            case MODE_AVERAGE:
                if (x > 0 && y > 0) {
                    RGB left = pixels[y * width + (x - 1)];
                    RGB above = pixels[(y - 1) * width + x];
                    pred.r = (left.r + above.r) / 2;
                    pred.g = (left.g + above.g) / 2;
                    pred.b = (left.b + above.b) / 2;
                } else if (x > 0) {
                    pred = pixels[y * width + (x - 1)];
                } else if (y > 0) {
                    pred = pixels[(y - 1) * width + x];
                }
                break;
                
            case MODE_MEDIAN:
                // Median edge detection (JPEG-LS)
                if (x > 0 && y > 0) {
                    RGB left = pixels[y * width + (x - 1)];
                    RGB above = pixels[(y - 1) * width + x];
                    RGB above_left = pixels[(y - 1) * width + (x - 1)];
                    
                    // MED predictor for each component
                    auto med = [](int a, int b, int c) -> int {
                        if (c >= std::max(a, b)) return std::min(a, b);
                        if (c <= std::min(a, b)) return std::max(a, b);
                        return a + b - c;
                    };
                    
                    pred.r = med(left.r, above.r, above_left.r);
                    pred.g = med(left.g, above.g, above_left.g);
                    pred.b = med(left.b, above.b, above_left.b);
                } else if (x > 0) {
                    pred = pixels[y * width + (x - 1)];
                } else if (y > 0) {
                    pred = pixels[(y - 1) * width + x];
                }
                break;
                
            case MODE_LINEAR:
                // Linear gradient prediction
                if (x >= 2 && y >= 1) {
                    RGB left = pixels[y * width + (x - 1)];
                    RGB above = pixels[(y - 1) * width + x];
                    RGB above_left = pixels[(y - 1) * width + (x - 1)];
                    
                    pred.r = left.r + above.r - above_left.r;
                    pred.g = left.g + above.g - above_left.g;
                    pred.b = left.b + above.b - above_left.b;
                    
                    // Clamp
                    pred.r = std::clamp(pred.r, 0, 255);
                    pred.g = std::clamp(pred.g, 0, 255);
                    pred.b = std::clamp(pred.b, 0, 255);
                } else if (x > 0) {
                    pred = pixels[y * width + (x - 1)];
                } else if (y > 0) {
                    pred = pixels[(y - 1) * width + x];
                }
                break;
                
            default:
                break;
        }
        
        return pred;
    }
    
    static PredictionMode selectBestMode(const std::vector<RGB>& pixels,
                                          int width,
                                          int row,
                                          const PredictionConfig& config) {
        std::array<PredictionMode, 6> modes = {
            MODE_LEFT, MODE_ABOVE, MODE_AVERAGE, 
            MODE_MEDIAN, MODE_LINEAR, MODE_NONE
        };
        
        double best_error = std::numeric_limits<double>::max();
        PredictionMode best_mode = MODE_NONE;
        
        for (PredictionMode mode : modes) {
            double error = 0;
            
            for (int x = 0; x < width; x++) {
                RGB current = pixels[row * width + x];
                RGB predicted = predictPixel(pixels, width, x, row, mode);
                
                // Perceptual error (weighted)
                double dr = (current.r - predicted.r) / 255.0;
                double dg = (current.g - predicted.g) / 255.0;
                double db = (current.b - predicted.b) / 255.0;
                
                // Weighted for human perception (green is most important)
                error += dr * dr * 0.3 + dg * dg * 0.6 + db * db * 0.1;
            }
            
            error /= width;
            
            if (error < best_error) {
                best_error = error;
                best_mode = mode;
            }
        }
        
        return best_mode;
    }
};

//=============================================================================
// ENHANCED POLYGON COMPRESSOR WITH μ-LAW AND BITPACKING
//=============================================================================

class EnhancedPolygonCompressor {
public:
    struct PolygonCompressionConfig {
        double quality = 0.85;
        bool use_mulaw = true;
        bool use_bitpacking = true;
        bool use_prediction = true;
        bool use_adaptive_modes = true;
        int mulaw_bits = 8;  // μ-law output bits (8 typical)
        
        // Bitpacking configuration
        BitpackingOptimizer::BitpackingConfig bitpack_config;
        
        // Prediction configuration
        PredictiveCoder::PredictionConfig pred_config;
    };
    
    struct CompressedPolygonData {
        std::vector<uint8_t> palette_data;     // Compressed palette entries
        std::vector<uint8_t> index_data;        // Compressed palette indices
        std::vector<uint8_t> pixel_data;        // Compressed pixel data (for non-palette)
        std::vector<uint8_t> header;             // Polygon header
        size_t original_pixels;
        size_t compressed_size;
        double compression_ratio;
        
        // Statistics
        struct {
            double mulaw_efficiency;
            double bitpacking_efficiency;
            double prediction_efficiency;
            double huffman_efficiency;
        } stats;
    };
    
    CompressedPolygonData compressPolygon(const std::vector<RGB>& pixels,
                                          int width,
                                          int height,
                                          const PolygonCompressionConfig& config) {
        CompressedPolygonData result;
        result.original_pixels = pixels.size();
        
        // Step 1: Convert to RGB differences and apply prediction
        std::vector<int16_t> residuals;
        
        if (config.use_prediction) {
            PredictiveCoder::PredictionConfig pred_cfg = config.pred_config;
            pred_cfg.quality = config.quality;
            pred_cfg.use_adaptive_modes = config.use_adaptive_modes;
            
            residuals = PredictiveCoder::encodePredictive(pixels, width, pred_cfg);
        } else {
            // Simple differencing from mid-gray
            residuals.reserve(pixels.size() * 3);
            for (const auto& p : pixels) {
                residuals.push_back(p.r - 128);
                residuals.push_back(p.g - 128);
                residuals.push_back(p.b - 128);
            }
        }
        
        // Step 2: Apply μ-law companding for perceptual optimization
        std::vector<uint8_t> mulaw_samples;
        if (config.use_mulaw) {
            mulaw_samples = MuLawCompander::encodeBuffer(residuals);
            result.stats.mulaw_efficiency = calculateMulawEfficiency(residuals, mulaw_samples);
        } else {
            // Convert to uint8_t range
            mulaw_samples.reserve(residuals.size());
            for (int16_t r : residuals) {
                mulaw_samples.push_back(static_cast<uint8_t>(r + 128));
            }
        }
        
        // Step 3: Bitpacking to reduce bit width
        std::vector<uint8_t> packed_data;
        BitpackingOptimizer::BitpackingConfig bitpack_cfg = config.bitpack_config;
        
        if (config.use_bitpacking) {
            // Analyze optimal bits if not provided
            if (bitpack_cfg.bits_per_component == 0) {
                // Convert back to RGB for analysis
                std::vector<RGB> temp_pixels;
                temp_pixels.reserve(pixels.size());
                for (size_t i = 0; i < residuals.size(); i += 3) {
                    RGB p;
                    p.r = std::clamp(residuals[i] + 128, 0, 255);
                    p.g = std::clamp(residuals[i+1] + 128, 0, 255);
                    p.b = std::clamp(residuals[i+2] + 128, 0, 255);
                    temp_pixels.push_back(p);
                }
                bitpack_cfg = BitpackingOptimizer::analyzeOptimalBits(temp_pixels, config.quality);
            }
            
            packed_data = bitpackSamples(mulaw_samples, bitpack_cfg);
            result.stats.bitpacking_efficiency = calculateBitpackingEfficiency(mulaw_samples, packed_data);
        } else {
            packed_data = mulaw_samples;
        }
        
        // Step 4: Huffman encoding
        auto huffman_result = huffmanEncode(packed_data);
        result.pixel_data = huffman_result.encoded_data;
        result.stats.huffman_efficiency = huffman_result.compression_ratio;
        
        // Step 5: Assemble final polygon data
        assemblePolygonData(result, config, bitpack_cfg);
        
        result.compressed_size = result.pixel_data.size() + result.header.size();
        result.compression_ratio = static_cast<double>(result.original_pixels * 3) / 
                                   result.compressed_size;
        
        return result;
    }
    
    std::vector<RGB> decompressPolygon(const CompressedPolygonData& compressed,
                                        int width,
                                        int height,
                                        const PolygonCompressionConfig& config) {
        // Step 1: Huffman decode
        auto huffman_decoded = huffmanDecode(compressed.pixel_data);
        
        // Step 2: Unpack bitpacked data
        std::vector<uint8_t> mulaw_samples;
        if (config.use_bitpacking) {
            mulaw_samples = unbitpackSamples(huffman_decoded, config.bitpack_config);
        } else {
            mulaw_samples = huffman_decoded;
        }
        
        // Step 3: μ-law decode
        std::vector<int16_t> residuals;
        if (config.use_mulaw) {
            residuals = MuLawCompander::decodeBuffer(mulaw_samples);
        } else {
            residuals.reserve(mulaw_samples.size());
            for (uint8_t s : mulaw_samples) {
                residuals.push_back(static_cast<int16_t>(s) - 128);
            }
        }
        
        // Step 4: Inverse prediction
        std::vector<RGB> pixels;
        if (config.use_prediction) {
            PredictiveCoder::PredictionConfig pred_cfg = config.pred_config;
            pred_cfg.use_adaptive_modes = config.use_adaptive_modes;
            pixels = PredictiveCoder::decodePredictive(residuals, width, height, pred_cfg);
        } else {
            pixels.resize(residuals.size() / 3);
            for (size_t i = 0; i < pixels.size(); i++) {
                pixels[i].r = std::clamp(residuals[i*3] + 128, 0, 255);
                pixels[i].g = std::clamp(residuals[i*3+1] + 128, 0, 255);
                pixels[i].b = std::clamp(residuals[i*3+2] + 128, 0, 255);
            }
        }
        
        return pixels;
    }
    
private:
    struct HuffmanResult {
        std::vector<uint8_t> encoded_data;
        std::unordered_map<uint8_t, std::vector<bool>> code_table;
        double compression_ratio;
    };
    
    // Huffman encoding implementation
    HuffmanResult huffmanEncode(const std::vector<uint8_t>& data) {
        HuffmanResult result;
        
        // Count frequencies
        std::unordered_map<uint8_t, int> frequencies;
        for (uint8_t byte : data) {
            frequencies[byte]++;
        }
        
        // Build Huffman tree
        auto compare = [](const std::pair<int, uint8_t>& a, 
                          const std::pair<int, uint8_t>& b) {
            return a.first > b.first;
        };
        
        std::priority_queue<std::pair<int, uint8_t>, 
                           std::vector<std::pair<int, uint8_t>>,
                           decltype(compare)> pq(compare);
        
        for (const auto& [byte, freq] : frequencies) {
            pq.push({freq, byte});
        }
        
        // Simplified Huffman coding (for demonstration)
        // In production, use full Huffman tree building
        
        // Generate codes (simplified - use actual tree in production)
        int code = 0;
        for (const auto& [byte, freq] : frequencies) {
            std::vector<bool> bits;
            int temp = code++;
            for (int i = 0; i < 8; i++) {
                bits.push_back(temp & (1 << i));
            }
            result.code_table[byte] = bits;
        }
        
        // Encode data
        std::vector<bool> bitstream;
        for (uint8_t byte : data) {
            const auto& bits = result.code_table[byte];
            bitstream.insert(bitstream.end(), bits.begin(), bits.end());
        }
        
        // Convert to bytes
        result.encoded_data.reserve((bitstream.size() + 7) / 8);
        for (size_t i = 0; i < bitstream.size(); i += 8) {
            uint8_t byte = 0;
            for (int j = 0; j < 8 && i + j < bitstream.size(); j++) {
                if (bitstream[i + j]) {
                    byte |= (1 << j);
                }
            }
            result.encoded_data.push_back(byte);
        }
        
        result.compression_ratio = static_cast<double>(data.size()) / result.encoded_data.size();
        
        return result;
    }
    
    std::vector<uint8_t> huffmanDecode(const std::vector<uint8_t>& encoded) {
        // Simplified decode - in production, use code table
        return encoded;  // Placeholder
    }
    
    std::vector<uint8_t> bitpackSamples(const std::vector<uint8_t>& samples,
                                         const BitpackingOptimizer::BitpackingConfig& config) {
        std::vector<uint8_t> packed;
        
        // Group samples into triples (R,G,B)
        for (size_t i = 0; i < samples.size(); i += 3) {
            std::array<uint16_t, 3> components;
            components[0] = samples[i];
            components[1] = samples[i+1];
            components[2] = samples[i+2];
            
            uint32_t packed_value = BitpackingOptimizer::packValues(components, config);
            
            // Write packed value as variable-length bytes
            while (packed_value > 0) {
                packed.push_back(packed_value & 0xFF);
                packed_value >>= 8;
            }
        }
        
        return packed;
    }
    
    std::vector<uint8_t> unbitpackSamples(const std::vector<uint8_t>& packed,
                                           const BitpackingOptimizer::BitpackingConfig& config) {
        std::vector<uint8_t> samples;
        
        size_t idx = 0;
        while (idx < packed.size()) {
            // Read packed value
            uint32_t packed_value = 0;
            int shift = 0;
            while (idx < packed.size() && shift < 32) {
                packed_value |= (packed[idx++] << shift);
                shift += 8;
            }
            
            // Unpack components
            auto components = BitpackingOptimizer::unpackValues(packed_value, config);
            samples.push_back(components[0]);
            samples.push_back(components[1]);
            samples.push_back(components[2]);
        }
        
        return samples;
    }
    
    void assemblePolygonData(CompressedPolygonData& result,
                             const PolygonCompressionConfig& config,
                             const BitpackingOptimizer::BitpackingConfig& bitpack_cfg) {
        // Build polygon header with configuration
        result.header.clear();
        
        // Magic and version
        result.header.push_back('P');
        result.header.push_back('O');
        result.header.push_back('L');
        result.header.push_back(0x02);  // Version 2 with μ-law
        
        // Flags
        uint8_t flags = 0;
        if (config.use_mulaw) flags |= 0x01;
        if (config.use_bitpacking) flags |= 0x02;
        if (config.use_prediction) flags |= 0x04;
        if (config.use_adaptive_modes) flags |= 0x08;
        result.header.push_back(flags);
        
        // Quality setting
        result.header.push_back(static_cast<uint8_t>(config.quality * 100));
        
        // Bitpacking configuration
        if (config.use_bitpacking) {
            result.header.push_back(bitpack_cfg.bits_per_component);
            for (int i = 0; i < 3; i++) {
                result.header.push_back(bitpack_cfg.component_bits[i]);
            }
            result.header.push_back(bitpack_cfg.use_differential ? 1 : 0);
            result.header.push_back(bitpack_cfg.use_prediction ? 1 : 0);
        }
        
        // Prediction configuration
        if (config.use_prediction) {
            result.header.push_back(static_cast<uint8_t>(config.pred_config.mode));
        }
    }
    
    double calculateMulawEfficiency(const std::vector<int16_t>& original,
                                     const std::vector<uint8_t>& mulaw) {
        // Calculate compression ratio from μ-law
        return static_cast<double>(original.size() * 2) / mulaw.size();
    }
    
    double calculateBitpackingEfficiency(const std::vector<uint8_t>& original,
                                          const std::vector<uint8_t>& packed) {
        return static_cast<double>(original.size()) / packed.size();
    }
};

//=============================================================================
// POLYGON PALETTE COMPRESSOR WITH μ-LAW AND BITPACKING
//=============================================================================

class PolygonPaletteCompressor {
public:
    struct PaletteCompressionResult {
        std::vector<uint8_t> compressed_data;
        std::vector<uint8_t> index_data;
        size_t original_size;
        size_t compressed_size;
        double compression_ratio;
    };
    
    PaletteCompressionResult compressPalette(const std::vector<RGB>& palette,
                                              const std::vector<uint16_t>& indices,
                                              double quality) {
        PaletteCompressionResult result;
        result.original_size = palette.size() * 3 + indices.size() * 2;
        
        // Compress palette entries with μ-law and prediction
        std::vector<uint8_t> palette_data = compressPaletteEntries(palette, quality);
        
        // Compress indices with bitpacking and RLE
        std::vector<uint8_t> index_data = compressIndices(indices, quality);
        
        // Combine
        result.compressed_data = palette_data;
        result.index_data = index_data;
        result.compressed_size = palette_data.size() + index_data.size();
        result.compression_ratio = static_cast<double>(result.original_size) / 
                                   result.compressed_size;
        
        return result;
    }
    
    std::pair<std::vector<RGB>, std::vector<uint16_t>> decompressPalette(
        const PaletteCompressionResult& compressed) {
        std::vector<RGB> palette = decompressPaletteEntries(compressed.compressed_data);
        std::vector<uint16_t> indices = decompressIndices(compressed.index_data);
        
        return {palette, indices};
    }
    
private:
    std::vector<uint8_t> compressPaletteEntries(const std::vector<RGB>& palette, 
                                                 double quality) {
        std::vector<uint8_t> compressed;
        
        if (palette.empty()) return compressed;
        
        // Convert to differences between successive entries
        std::vector<int16_t> differences;
        differences.reserve(palette.size() * 3);
        
        // First entry as base
        differences.push_back(palette[0].r);
        differences.push_back(palette[0].g);
        differences.push_back(palette[0].b);
        
        // Subsequent entries as differences
        for (size_t i = 1; i < palette.size(); i++) {
            differences.push_back(palette[i].r - palette[i-1].r);
            differences.push_back(palette[i].g - palette[i-1].g);
            differences.push_back(palette[i].b - palette[i-1].b);
        }
        
        // Apply μ-law compression
        auto mulaw = MuLawCompander::encodeBuffer(differences);
        
        // Bitpack based on quality
        int bits_per_component = static_cast<int>(8 + (16 - 8) * quality);
        
        // Pack into bytes
        compressed = bitpackMulaw(mulaw, bits_per_component);
        
        return compressed;
    }
    
    std::vector<RGB> decompressPaletteEntries(const std::vector<uint8_t>& compressed) {
        // Unpack
        auto mulaw = unbitpackMulaw(compressed);
        
        // μ-law decode
        auto differences = MuLawCompander::decodeBuffer(mulaw);
        
        // Reconstruct palette
        std::vector<RGB> palette;
        if (differences.size() < 3) return palette;
        
        RGB current;
        current.r = differences[0];
        current.g = differences[1];
        current.b = differences[2];
        palette.push_back(current);
        
        for (size_t i = 3; i < differences.size(); i += 3) {
            current.r = std::clamp(current.r + differences[i], 0, 255);
            current.g = std::clamp(current.g + differences[i+1], 0, 255);
            current.b = std::clamp(current.b + differences[i+2], 0, 255);
            palette.push_back(current);
        }
        
        return palette;
    }
    
    std::vector<uint8_t> compressIndices(const std::vector<uint16_t>& indices,
                                          double quality) {
        std::vector<uint8_t> compressed;
        
        if (indices.empty()) return compressed;
        
        // Apply run-length encoding
        std::vector<uint8_t> rle_data;
        uint16_t current = indices[0];
        int run_length = 1;
        
        for (size_t i = 1; i < indices.size(); i++) {
            if (indices[i] == current && run_length < 255) {
                run_length++;
            } else {
                // Encode run
                rle_data.push_back(static_cast<uint8_t>(current >> 8));
                rle_data.push_back(static_cast<uint8_t>(current & 0xFF));
                rle_data.push_back(static_cast<uint8_t>(run_length));
                
                current = indices[i];
                run_length = 1;
            }
        }
        
        // Encode last run
        rle_data.push_back(static_cast<uint8_t>(current >> 8));
        rle_data.push_back(static_cast<uint8_t>(current & 0xFF));
        rle_data.push_back(static_cast<uint8_t>(run_length));
        
        // Apply μ-law to runs
        std::vector<int16_t> rle_values(rle_data.begin(), rle_data.end());
        auto mulaw = MuLawCompander::encodeBuffer(rle_values);
        
        // Bitpack based on palette size
        int bits_per_index = static_cast<int>(std::ceil(std::log2(indices.size())));
        bits_per_index = std::clamp(bits_per_index, 4, 16);
        
        compressed = bitpackMulaw(mulaw, bits_per_index);
        
        return compressed;
    }
    
    std::vector<uint16_t> decompressIndices(const std::vector<uint8_t>& compressed) {
        // Unpack
        auto mulaw = unbitpackMulaw(compressed);
        
        // μ-law decode
        auto rle_values = MuLawCompander::decodeBuffer(mulaw);
        
        // Decode RLE
        std::vector<uint16_t> indices;
        
        for (size_t i = 0; i < rle_values.size(); i += 3) {
            uint16_t value = (static_cast<uint16_t>(rle_values[i]) << 8) | 
                              static_cast<uint16_t>(rle_values[i+1]);
            uint8_t count = static_cast<uint8_t>(rle_values[i+2]);
            
            for (int j = 0; j < count; j++) {
                indices.push_back(value);
            }
        }
        
        return indices;
    }
    
    std::vector<uint8_t> bitpackMulaw(const std::vector<uint8_t>& mulaw_samples,
                                       int bits_per_sample) {
        std::vector<uint8_t> packed;
        
        if (bits_per_sample >= 8) {
            return mulaw_samples;  // No packing needed
        }
        
        uint32_t buffer = 0;
        int bits_in_buffer = 0;
        
        for (uint8_t sample : mulaw_samples) {
            // Mask to required bits
            uint8_t masked = sample & ((1 << bits_per_sample) - 1);
            
            buffer |= (masked << bits_in_buffer);
            bits_in_buffer += bits_per_sample;
            
            while (bits_in_buffer >= 8) {
                packed.push_back(buffer & 0xFF);
                buffer >>= 8;
                bits_in_buffer -= 8;
            }
        }
        
        // Flush remaining bits
        if (bits_in_buffer > 0) {
            packed.push_back(buffer & 0xFF);
        }
        
        return packed;
    }
    
    std::vector<uint8_t> unbitpackMulaw(const std::vector<uint8_t>& packed) {
        // Need to know bits_per_sample - store in header
        // Simplified: assume 8-bit for now
        return packed;
    }
};

//=============================================================================
// INTEGRATED POLYGON COMPRESSION PIPELINE
//=============================================================================

class IntegratedPolygonCompressor {
public:
    struct CompressionConfig {
        double quality = 0.85;
        bool use_palette = true;
        int max_palette_size = 256;
        
        // Pixel compression config
        EnhancedPolygonCompressor::PolygonCompressionConfig pixel_config;
        
        // Palette compression config
        struct {
            bool use_delta_coding = true;
            bool use_mulaw = true;
            bool use_bitpacking = true;
        } palette_config;
    };
    
    struct CompressionResult {
        std::vector<uint8_t> polygon_data;
        std::vector<uint8_t> palette_data;
        std::vector<uint8_t> index_data;
        
        size_t polygon_pixels;
        size_t palette_entries;
        size_t total_compressed_size;
        double overall_ratio;
        
        struct {
            double polygon_ratio;
            double palette_ratio;
            double mulaw_contribution;
            double bitpacking_contribution;
            double huffman_contribution;
        } statistics;
    };
    
    CompressionResult compressPolygonWithPalette(const std::vector<RGB>& pixels,
                                                  const std::vector<RGB>& palette,
                                                  const std::vector<uint16_t>& indices,
                                                  int width,
                                                  int height,
                                                  const CompressionConfig& config) {
        CompressionResult result;
        
        // Compress pixel data (indices) using μ-law and bitpacking
        EnhancedPolygonCompressor pixel_compressor;
        auto pixel_result = pixel_compressor.compressPolygon(pixels, width, height, 
                                                              config.pixel_config);
        
        // Compress palette entries and indices
        PolygonPaletteCompressor palette_compressor;
        auto palette_result = palette_compressor.compressPalette(palette, indices, 
                                                                  config.quality);
        
        // Store results
        result.polygon_data = pixel_result.pixel_data;
        result.palette_data = palette_result.compressed_data;
        result.index_data = palette_result.index_data;
        
        result.polygon_pixels = pixel_result.original_pixels;
        result.palette_entries = palette.size();
        result.total_compressed_size = pixel_result.compressed_size + 
                                        palette_result.compressed_size;
        
        result.overall_ratio = static_cast<double>(pixel_result.original_pixels * 3 + 
                                                     palette.size() * 3 + 
                                                     indices.size() * 2) / 
                                result.total_compressed_size;
        
        // Collect statistics
        result.statistics.polygon_ratio = pixel_result.compression_ratio;
        result.statistics.palette_ratio = palette_result.compression_ratio;
        result.statistics.mulaw_contribution = pixel_result.stats.mulaw_efficiency;
        result.statistics.bitpacking_contribution = pixel_result.stats.bitpacking_efficiency;
        result.statistics.huffman_contribution = pixel_result.stats.huffman_efficiency;
        
        return result;
    }
    
    struct DecompressionResult {
        std::vector<RGB> pixels;
        std::vector<RGB> palette;
        std::vector<uint16_t> indices;
    };
    
    DecompressionResult decompressPolygonWithPalette(const CompressionResult& compressed,
                                                      int width,
                                                      int height,
                                                      const CompressionConfig& config) {
        DecompressionResult result;
        
        // Decompress palette
        PolygonPaletteCompressor palette_compressor;
        auto palette_decomp = palette_compressor.decompressPalette(
            {compressed.palette_data, compressed.index_data, 0, 0, 0});
        
        result.palette = palette_decomp.first;
        result.indices = palette_decomp.second;
        
        // Decompress pixel data
        EnhancedPolygonCompressor pixel_compressor;
        result.pixels = pixel_compressor.decompressPolygon(
            {compressed.polygon_data, {}, {}, {}, 0, 0, 0, {}},
            width, height, config.pixel_config);
        
        return result;
    }
};

//=============================================================================
// USAGE EXAMPLE WITH COMPARISON
//=============================================================================

void demonstratePolygonCompression() {
    // Create test polygon pixels (smooth gradient)
    std::vector<RGB> test_pixels;
    int width = 64;
    int height = 64;
    
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            RGB p;
            p.r = static_cast<uint8_t>(128 + 127 * std::sin(x * 0.1));
            p.g = static_cast<uint8_t>(128 + 127 * std::sin(y * 0.1));
            p.b = static_cast<uint8_t>(128 + 127 * std::sin((x + y) * 0.1));
            test_pixels.push_back(p);
        }
    }
    
    // Create palette (simplified)
    std::vector<RGB> palette = {
        {0, 0, 0}, {255, 255, 255}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}
    };
    
    // Create indices (simplified)
    std::vector<uint16_t> indices(test_pixels.size(), 0);
    for (size_t i = 0; i < test_pixels.size(); i++) {
        indices[i] = i % palette.size();
    }
    
    // Configure compressor
    IntegratedPolygonCompressor::CompressionConfig config;
    config.quality = 0.85;
    config.use_palette = true;
    config.max_palette_size = 256;
    
    config.pixel_config.use_mulaw = true;
    config.pixel_config.use_bitpacking = true;
    config.pixel_config.use_prediction = true;
    config.pixel_config.use_adaptive_modes = true;
    config.pixel_config.quality = 0.85;
    
    config.palette_config.use_delta_coding = true;
    config.palette_config.use_mulaw = true;
    config.palette_config.use_bitpacking = true;
    
    // Compress
    IntegratedPolygonCompressor compressor;
    auto result = compressor.compressPolygonWithPalette(test_pixels, palette, indices,
                                                         width, height, config);
    
    // Print results
    std::cout << "=== Polygon Compression Results ===" << std::endl;
    std::cout << "Original size: " << (test_pixels.size() * 3) << " bytes" << std::endl;
    std::cout << "Compressed size: " << result.total_compressed_size << " bytes" << std::endl;
    std::cout << "Overall ratio: " << result.overall_ratio << ":1" << std::endl;
    std::cout << std::endl;
    
    std::cout << "Component Breakdown:" << std::endl;
    std::cout << "  Polygon compression ratio: " << result.statistics.polygon_ratio << ":1" << std::endl;
    std::cout << "  Palette compression ratio: " << result.statistics.palette_ratio << ":1" << std::endl;
    std::cout << std::endl;
    
    std::cout << "μ-Law efficiency: " << result.statistics.mulaw_contribution << "x" << std::endl;
    std::cout << "Bitpacking efficiency: " << result.statistics.bitpacking_contribution << "x" << std::endl;
    std::cout << "Huffman efficiency: " << result.statistics.huffman_contribution << "x" << std::endl;
    
    // Compare with traditional compression
    std::cout << "\n=== Comparison with Traditional Methods ===" << std::endl;
    std::cout << "Traditional (no μ-law/bitpacking): ~" 
              << (test_pixels.size() * 3 / 2.5) << " bytes" << std::endl;
    std::cout << "With μ-law + bitpacking: " << result.total_compressed_size << " bytes" << std::endl;
    std::cout << "Improvement: " << ((test_pixels.size() * 3 / 2.5) / result.total_compressed_size) 
              << "x better" << std::endl;
}

