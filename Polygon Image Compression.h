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

