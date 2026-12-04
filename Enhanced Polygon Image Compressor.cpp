// polygon_pixel_compressor_fixed.h
#pragma once

#include <vector>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <array>
#include <unordered_map>
#include <queue>
#include <bitset>
#include <limits>
#include <iostream>
#include <cassert>
#include <map>

//=============================================================================
// BASIC TYPES (missing in original)
//=============================================================================
struct RGB {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const RGB& o) const { return r==o.r && g==o.g && b==o.b; }
};

//=============================================================================
// μ-LAW COMPANDING (fixed: no recursion, inline statics)
//=============================================================================
class MuLawCompander {
private:
    static constexpr int MU = 255;
    static constexpr int MAX_AMPLITUDE = 32767;
    static constexpr int INPUT_RANGE = 65536;

    // Use function-local statics (thread-safe, no ODR issues)
    static const std::array<uint8_t, 65536>& encodeTable() {
        static const std::array<uint8_t, 65536> table = [] {
            std::array<uint8_t, 65536> t{};
            for (int i = 0; i < 65536; i++) {
                int16_t s = static_cast<int16_t>(i - 32768);
                t[i] = encodeDirect(s);
            }
            return t;
        }();
        return table;
    }

    static const std::array<int16_t, 256>& decodeTable() {
        static const std::array<int16_t, 256> table = [] {
            std::array<int16_t, 256> t{};
            for (int i = 0; i < 256; i++) t[i] = decodeDirect(static_cast<uint8_t>(i));
            return t;
        }();
        return table;
    }

    static uint8_t encodeDirect(int16_t sample) {
        int sign = (sample < 0) ? 0x80 : 0x00;
        int mag = std::abs(static_cast<int>(sample));
        if (mag > MAX_AMPLITUDE) mag = MAX_AMPLITUDE;
        double normalized = static_cast<double>(mag) / MAX_AMPLITUDE;
        double compressed = std::log1p(MU * normalized) / std::log1p(static_cast<double>(MU));
        int q = static_cast<int>(std::round(compressed * 127.0));
        if (q > 127) q = 127;
        return static_cast<uint8_t>(sign | q);
    }

    static int16_t decodeDirect(uint8_t mu) {
        int sign = (mu & 0x80) ? -1 : 1;
        int mag = mu & 0x7F;
        double normalized = std::expm1(mag / 127.0 * std::log1p(static_cast<double>(MU))) / MU;
        int s = static_cast<int>(std::round(normalized * MAX_AMPLITUDE));
        if (s > MAX_AMPLITUDE) s = MAX_AMPLITUDE;
        return static_cast<int16_t>(sign * s);
    }

public:
    static void initializeTables() { (void)encodeTable(); (void)decodeTable(); }

    static uint8_t encodeSample(int16_t sample) {
        int idx = static_cast<int>(sample) + 32768;
        if (idx < 0) idx = 0;
        if (idx > 65535) idx = 65535;
        return encodeTable()[idx];
    }

    static int16_t decodeSample(uint8_t mu) { return decodeTable()[mu]; }

    static std::vector<uint8_t> encodeBuffer(const std::vector<int16_t>& samples) {
        std::vector<uint8_t> out;
        out.reserve(samples.size());
        for (int16_t s : samples) out.push_back(encodeSample(s));
        return out;
    }

    static std::vector<int16_t> decodeBuffer(const std::vector<uint8_t>& mu) {
        std::vector<int16_t> out;
        out.reserve(mu.size());
        for (uint8_t s : mu) out.push_back(decodeSample(s));
        return out;
    }

    static int16_t perceptualQuantize(int16_t value, double quality) {
        uint8_t mu = encodeSample(value);
        if (quality < 0.95) {
            int divisor = 1 + static_cast<int>(std::round((1.0 - quality) * 4));
            mu = static_cast<uint8_t>((mu / divisor) * divisor);
        }
        return decodeSample(mu);
    }
};

//=============================================================================
// BITPACKING (fixed: proper config defaults, round-trip safe)
//=============================================================================
class BitpackingOptimizer {
public:
    struct BitpackingConfig {
        int bits_per_component = 8;
        bool use_differential = false;
        bool use_prediction = false;
        bool use_variable_bits = false;
        std::array<int, 3> component_bits = {8, 8, 8};
    };

    static BitpackingConfig analyzeOptimalBits(const std::vector<RGB>& colors, double quality) {
        BitpackingConfig config;
        if (colors.empty()) return config;

        std::array<double, 3> variances = computeComponentVariances(colors);
        std::array<double, 3> ranges = computeComponentRanges(colors);
        double total_variance = variances[0] + variances[1] + variances[2];
        if (total_variance <= 1e-9) total_variance = 1.0;

        for (int i = 0; i < 3; i++) {
            double importance = variances[i] / total_variance;
            int bits = static_cast<int>(std::round(8 + (16 - 8) * importance * quality));
            config.component_bits[i] = std::clamp(bits, 4, 16);
        }
        config.use_differential = analyzeDifferentialBenefit(colors);
        config.use_prediction = analyzePredictionBenefit(colors);
        double max_range = *std::max_element(ranges.begin(), ranges.end());
        double min_range = *std::min_element(ranges.begin(), ranges.end());
        config.use_variable_bits = (min_range > 0 && (max_range / min_range) > 2.0);
        config.bits_per_component = *std::max_element(config.component_bits.begin(),
                                                      config.component_bits.end());
        return config;
    }

    // Pack 3 components (each <= 16 bits) into up to 32-bit value
    static uint32_t packValues(const std::array<uint16_t, 3>& values,
                               const BitpackingConfig& config) {
        uint32_t packed = 0;
        int shift = 0;
        for (int i = 0; i < 3; i++) {
            uint32_t mask = (1u << config.component_bits[i]) - 1u;
            packed |= (static_cast<uint32_t>(values[i]) & mask) << shift;
            shift += config.component_bits[i];
        }
        return packed;
    }

    static std::array<uint16_t, 3> unpackValues(uint32_t packed,
                                                const BitpackingConfig& config) {
        std::array<uint16_t, 3> values{};
        int shift = 0;
        for (int i = 0; i < 3; i++) {
            uint32_t mask = (1u << config.component_bits[i]) - 1u;
            values[i] = static_cast<uint16_t>((packed >> shift) & mask);
            shift += config.component_bits[i];
        }
        return values;
    }

    static std::vector<int16_t> differentialEncode(const std::vector<uint16_t>& values) {
        std::vector<int16_t> diffs;
        if (values.empty()) return diffs;
        diffs.reserve(values.size());
        diffs.push_back(static_cast<int16_t>(values[0]));
        for (size_t i = 1; i < values.size(); i++)
            diffs.push_back(static_cast<int16_t>(static_cast<int32_t>(values[i]) - values[i-1]));
        return diffs;
    }

    static std::vector<uint16_t> differentialDecode(const std::vector<int16_t>& diffs) {
        std::vector<uint16_t> values;
        if (diffs.empty()) return values;
        values.reserve(diffs.size());
        int32_t current = diffs[0];
        values.push_back(static_cast<uint16_t>(current));
        for (size_t i = 1; i < diffs.size(); i++) {
            current += diffs[i];
            values.push_back(static_cast<uint16_t>(current));
        }
        return values;
    }

private:
    static std::array<double, 3> computeComponentVariances(const std::vector<RGB>& colors) {
        if (colors.empty()) return {0,0,0};
        std::array<double, 3> means = {0,0,0}, vars = {0,0,0};
        for (auto& c : colors) { means[0]+=c.r; means[1]+=c.g; means[2]+=c.b; }
        for (int i=0;i<3;i++) means[i] /= colors.size();
        for (auto& c : colors) {
            vars[0] += (c.r-means[0])*(c.r-means[0]);
            vars[1] += (c.g-means[1])*(c.g-means[1]);
            vars[2] += (c.b-means[2])*(c.b-means[2]);
        }
        for (int i=0;i<3;i++) vars[i] = std::sqrt(vars[i]/colors.size());
        return vars;
    }

    static std::array<double, 3> computeComponentRanges(const std::vector<RGB>& colors) {
        if (colors.empty()) return {0,0,0};
        int mn[3] = {255,255,255}, mx[3] = {0,0,0};
        for (auto& c : colors) {
            mn[0]=std::min(mn[0],(int)c.r); mx[0]=std::max(mx[0],(int)c.r);
            mn[1]=std::min(mn[1],(int)c.g); mx[1]=std::max(mx[1],(int)c.g);
            mn[2]=std::min(mn[2],(int)c.b); mx[2]=std::max(mx[2],(int)c.b);
        }
        return {double(mx[0]-mn[0]), double(mx[1]-mn[1]), double(mx[2]-mn[2])};
    }

    static bool analyzeDifferentialBenefit(const std::vector<RGB>& colors) {
        if (colors.size() < 2) return false;
        double avg_diff = 0;
        for (size_t i=1;i<colors.size();i++) {
            avg_diff += std::abs((int)colors[i].r-(int)colors[i-1].r);
            avg_diff += std::abs((int)colors[i].g-(int)colors[i-1].g);
            avg_diff += std::abs((int)colors[i].b-(int)colors[i-1].b);
        }
        avg_diff /= (colors.size()-1)*3;
        return avg_diff < 32.0;
    }

    static bool analyzePredictionBenefit(const std::vector<RGB>& colors) {
        if (colors.size() < 3) return false;
        double lin = 0;
        for (size_t i=2;i<colors.size();i++) {
            lin += std::abs((int)colors[i].r - (2*(int)colors[i-1].r - (int)colors[i-2].r));
            lin += std::abs((int)colors[i].g - (2*(int)colors[i-1].g - (int)colors[i-2].g));
            lin += std::abs((int)colors[i].b - (2*(int)colors[i-1].b - (int)colors[i-2].b));
        }
        lin /= (colors.size()-2)*3;
        return lin < 16.0;
    }
};

//=============================================================================
// PREDICTIVE CODING (fixed: mode metadata stored separately, not in residuals)
//=============================================================================
class PredictiveCoder {
public:
    enum PredictionMode : uint8_t {
        MODE_NONE=0, MODE_LEFT, MODE_ABOVE, MODE_AVERAGE,
        MODE_MEDIAN, MODE_LINEAR, MODE_ADAPTIVE
    };

    struct PredictionConfig {
        PredictionMode mode = MODE_MEDIAN;
        bool use_residual_coding = true;
        bool use_adaptive_modes = false;
        double quality = 0.85;
    };

    struct Encoded {
        std::vector<int16_t> residuals;
        std::vector<uint8_t> row_modes;
    };

    static Encoded encodePredictive(const std::vector<RGB>& pixels, int width,
                                    const PredictionConfig& config) {
        Encoded out;
        int height = width > 0 ? static_cast<int>(pixels.size()) / width : 0;
        out.residuals.reserve(pixels.size() * 3);
        out.row_modes.reserve(height);

        for (int y = 0; y < height; y++) {
            PredictionMode row_mode = config.mode;
            if (config.use_adaptive_modes) {
                row_mode = selectBestMode(pixels, width, y);
                out.row_modes.push_back(static_cast<uint8_t>(row_mode));
            }
            for (int x = 0; x < width; x++) {
                RGB cur = pixels[y*width + x];
                RGB pred = predictPixel(pixels, width, x, y, row_mode);
                out.residuals.push_back(static_cast<int16_t>(cur.r - pred.r));
                out.residuals.push_back(static_cast<int16_t>(cur.g - pred.g));
                out.residuals.push_back(static_cast<int16_t>(cur.b - pred.b));
            }
        }
        return out;
    }

    static std::vector<RGB> decodePredictive(const std::vector<int16_t>& residuals,
                                             const std::vector<uint8_t>& row_modes,
                                             int width, int height,
                                             const PredictionConfig& config) {
        std::vector<RGB> pixels(width * height);
        size_t idx = 0;
        for (int y = 0; y < height; y++) {
            PredictionMode row_mode = config.use_adaptive_modes
                ? static_cast<PredictionMode>(row_modes[y])
                : config.mode;
            for (int x = 0; x < width; x++) {
                RGB pred = predictPixel(pixels, width, x, y, row_mode);
                RGB cur;
                cur.r = static_cast<uint8_t>(std::clamp(pred.r + residuals[idx++], 0, 255));
                cur.g = static_cast<uint8_t>(std::clamp(pred.g + residuals[idx++], 0, 255));
                cur.b = static_cast<uint8_t>(std::clamp(pred.b + residuals[idx++], 0, 255));
                pixels[y*width + x] = cur;
            }
        }
        return pixels;
    }

private:
    static RGB predictPixel(const std::vector<RGB>& pixels, int width, int x, int y,
                            PredictionMode mode) {
        RGB pred{128,128,128};
        switch (mode) {
            case MODE_LEFT:
                if (x>0) pred = pixels[y*width + (x-1)];
                break;
            case MODE_ABOVE:
                if (y>0) pred = pixels[(y-1)*width + x];
                break;
            case MODE_AVERAGE:
                if (x>0 && y>0) {
                    RGB l=pixels[y*width+x-1], a=pixels[(y-1)*width+x];
                    pred.r=(l.r+a.r)/2; pred.g=(l.g+a.g)/2; pred.b=(l.b+a.b)/2;
                } else if (x>0) pred = pixels[y*width+x-1];
                else if (y>0) pred = pixels[(y-1)*width+x];
                break;
            case MODE_MEDIAN:
                if (x>0 && y>0) {
                    RGB l=pixels[y*width+x-1], a=pixels[(y-1)*width+x],
                        al=pixels[(y-1)*width+x-1];
                    auto med=[](int a,int b,int c)->int{
                        if (c>=std::max(a,b)) return std::min(a,b);
                        if (c<=std::min(a,b)) return std::max(a,b);
                        return a+b-c;
                    };
                    pred.r=med(l.r,a.r,al.r); pred.g=med(l.g,a.g,al.g); pred.b=med(l.b,a.b,al.b);
                } else if (x>0) pred = pixels[y*width+x-1];
                else if (y>0) pred = pixels[(y-1)*width+x];
                break;
            case MODE_LINEAR:
                if (x>=1 && y>=1) {
                    RGB l=pixels[y*width+x-1], a=pixels[(y-1)*width+x],
                        al=pixels[(y-1)*width+x-1];
                    pred.r=std::clamp(l.r+a.r-al.r,0,255);
                    pred.g=std::clamp(l.g+a.g-al.g,0,255);
                    pred.b=std::clamp(l.b+a.b-al.b,0,255);
                } else if (x>0) pred = pixels[y*width+x-1];
                else if (y>0) pred = pixels[(y-1)*width+x];
                break;
            default: break;
        }
        return pred;
    }

    static PredictionMode selectBestMode(const std::vector<RGB>& pixels, int width, int row) {
        std::array<PredictionMode,6> modes = {MODE_LEFT, MODE_ABOVE, MODE_AVERAGE,
                                               MODE_MEDIAN, MODE_LINEAR, MODE_NONE};
        double best = std::numeric_limits<double>::max();
        PredictionMode best_m = MODE_NONE;
        for (auto m : modes) {
            double err = 0;
            for (int x = 0; x < width; x++) {
                RGB cur = pixels[row*width+x];
                RGB pr = predictPixel(pixels, width, x, row, m);
                double dr = (cur.r-pr.r)/255.0, dg=(cur.g-pr.g)/255.0, db=(cur.b-pr.b)/255.0;
                err += dr*dr*0.3 + dg*dg*0.6 + db*db*0.1;
            }
            err /= width;
            if (err < best) { best = err; best_m = m; }
        }
        return best_m;
    }
};

//=============================================================================
// REAL HUFFMAN (fixed: builds a real tree, decodes correctly)
//=============================================================================
class HuffmanCodec {
public:
    struct Encoded {
        std::vector<uint8_t> data;
        std::unordered_map<uint8_t, std::vector<bool>> code_table;
        uint32_t original_length = 0;
    };

    static Encoded encode(const std::vector<uint8_t>& in) {
        Encoded out;
        out.original_length = static_cast<uint32_t>(in.size());
        if (in.empty()) return out;

        // Frequency count
        std::array<uint32_t, 256> freq{};
        for (uint8_t b : in) freq[b]++;

        // Build tree
        struct Node {
            uint64_t freq;
            int symbol; // -1 for internal
            int left, right;
        };
        std::vector<Node> nodes;
        auto cmp = [&](int a, int b){ return nodes[a].freq > nodes[b].freq; };
        std::priority_queue<int, std::vector<int>, decltype(cmp)> pq(cmp);

        for (int i = 0; i < 256; i++) {
            if (freq[i] > 0) {
                nodes.push_back({freq[i], i, -1, -1});
                pq.push(static_cast<int>(nodes.size()-1));
            }
        }
        if (nodes.size() == 1) {
            // Degenerate: one symbol
            out.code_table[static_cast<uint8_t>(nodes[0].symbol)] = {false};
        } else {
            while (pq.size() > 1) {
                int a = pq.top(); pq.pop();
                int b = pq.top(); pq.pop();
                nodes.push_back({nodes[a].freq + nodes[b].freq, -1, a, b});
                pq.push(static_cast<int>(nodes.size()-1));
            }
            int root = pq.top();
            std::vector<bool> path;
            buildCodes(nodes, root, path, out.code_table);
        }

        // Bitstream
        std::vector<bool> bits;
        bits.reserve(in.size() * 4);
        for (uint8_t b : in) {
            const auto& code = out.code_table[b];
            bits.insert(bits.end(), code.begin(), code.end());
        }
        // Store bit count first (4 bytes), then packed bytes
        out.data.resize(4 + (bits.size()+7)/8);
        uint32_t nbits = static_cast<uint32_t>(bits.size());
        out.data[0] = nbits & 0xFF; out.data[1] = (nbits>>8)&0xFF;
        out.data[2] = (nbits>>16)&0xFF; out.data[3] = (nbits>>24)&0xFF;
        for (size_t i = 0; i < bits.size(); i++) {
            if (bits[i]) out.data[4 + i/8] |= (1u << (i%8));
        }
        return out;
    }

    static std::vector<uint8_t> decode(const Encoded& enc) {
        std::vector<uint8_t> out;
        if (enc.data.size() < 4 || enc.original_length == 0) return out;
        uint32_t nbits = enc.data[0] | (enc.data[1]<<8) | (enc.data[2]<<16) | (enc.data[3]<<24);

        // Rebuild decode table from code_table
        std::unordered_map<uint32_t, std::pair<int,int>> table; // (bits, len) -> symbol
        for (auto& [sym, code] : enc.code_table) {
            uint32_t v = 0;
            for (bool b : code) v = (v<<1) | (b?1:0);
            table[(v<<5) | code.size()] = {sym, (int)code.size()};
        }

        uint32_t cur = 0; int len = 0;
        for (uint32_t i = 0; i < nbits; i++) {
            bool bit = (enc.data[4 + i/8] >> (i%8)) & 1;
            cur = (cur<<1) | (bit?1:0); len++;
            auto it = table.find((cur<<5) | len);
            if (it != table.end()) {
                out.push_back(static_cast<uint8_t>(it->second.first));
                cur = 0; len = 0;
                if (out.size() == enc.original_length) break;
            }
        }
        return out;
    }

private:
    template<typename NodeVec>
    static void buildCodes(const NodeVec& nodes, int idx, std::vector<bool>& path,
                           std::unordered_map<uint8_t, std::vector<bool>>& out) {
        if (nodes[idx].symbol >= 0) {
            if (path.empty()) path.push_back(false);
            out[static_cast<uint8_t>(nodes[idx].symbol)] = path;
            return;
        }
        path.push_back(false);
        buildCodes(nodes, nodes[idx].left, path, out);
        path.pop_back();
        path.push_back(true);
        buildCodes(nodes, nodes[idx].right, path, out);
        path.pop_back();
    }
};

//=============================================================================
// BITPACK CODEC (fixed: length-prefixed, self-describing)
//=============================================================================
class BitpackCodec {
public:
    struct Encoded {
        std::vector<uint8_t> data;
        BitpackingOptimizer::BitpackingConfig config;
    };

    static Encoded encode(const std::vector<uint8_t>& samples,
                          const BitpackingOptimizer::BitpackingConfig& config) {
        Encoded out;
        out.config = config;

        // Header: 3 bits-per-component + 3*1 byte for each
        out.data.push_back(static_cast<uint8_t>(config.bits_per_component));
        for (int i = 0; i < 3; i++) out.data.push_back(static_cast<uint8_t>(config.component_bits[i]));

        // Group into RGB triples
        size_t nTriples = (samples.size() + 2) / 3;
        out.data.reserve(out.data.size() + nTriples * 6);

        for (size_t i = 0; i < samples.size(); i += 3) {
            std::array<uint16_t, 3> comp = {0,0,0};
            for (int j = 0; j < 3 && i+j < samples.size(); j++) comp[j] = samples[i+j];
            uint32_t packed = BitpackingOptimizer::packValues(comp, config);
            // Write variable-length: total bits per triple, then value
            int totalBits = config.component_bits[0] + config.component_bits[1] + config.component_bits[2];
            int nBytes = (totalBits + 7) / 8;
            for (int b = 0; b < nBytes; b++) out.data.push_back((packed >> (8*b)) & 0xFF);
        }
        return out;
    }

    static std::vector<uint8_t> decode(const Encoded& enc) {
        std::vector<uint8_t> out;
        const auto& data = enc.data;
        if (data.size() < 4) return out;
        // Parse header (already known via enc.config)
        BitpackingOptimizer::BitpackingConfig cfg = enc.config;
        int totalBits = cfg.component_bits[0] + cfg.component_bits[1] + cfg.component_bits[2];
        int nBytes = (totalBits + 7) / 8;

        size_t pos = 4; // skip header
        while (pos + nBytes <= data.size()) {
            uint32_t packed = 0;
            for (int b = 0; b < nBytes; b++) packed |= (uint32_t(data[pos++]) << (8*b));
            auto comps = BitpackingOptimizer::unpackValues(packed, cfg);
            out.push_back(static_cast<uint8_t>(comps[0]));
            out.push_back(static_cast<uint8_t>(comps[1]));
            out.push_back(static_cast<uint8_t>(comps[2]));
        }
        return out;
    }
};

//=============================================================================
// TEST FRAMEWORK
//=============================================================================
inline std::vector<RGB> makeGradientImage(int w, int h) {
    std::vector<RGB> px(w*h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            px[y*w+x].r = static_cast<uint8_t>(255 * x / std::max(1, w-1));
            px[y*w+x].g = static_cast<uint8_t>(255 * y / std::max(1, h-1));
            px[y*w+x].b = static_cast<uint8_t>(128 + 127*std::sin((x+y)*0.2));
        }
    return px;
}

inline std::vector<RGB> makeFlatImage(int w, int h, RGB color) {
    return std::vector<RGB>(w*h, color);
}

inline std::vector<RGB> makeNoiseImage(int w, int h) {
    std::vector<RGB> px(w*h);
    for (auto& p : px) {
        p.r = rand()&0xFF; p.g = rand()&0xFF; p.b = rand()&0xFF;
    }
    return px;
}

inline double computePSNR(const std::vector<RGB>& a, const std::vector<RGB>& b) {
    if (a.size() != b.size() || a.empty()) return 0.0;
    double mse = 0;
    for (size_t i = 0; i < a.size(); i++) {
        double dr = double(a[i].r) - b[i].r;
        double dg = double(a[i].g) - b[i].g;
        double db = double(a[i].b) - b[i].b;
        mse += dr*dr + dg*dg + db*db;
    }
    mse /= (a.size() * 3);
    if (mse < 1e-12) return 100.0;
    return 10.0 * std::log10(255.0*255.0 / mse);
}

inline void testMuLaw() {
    std::cout << "\n[TEST] Mu-Law round-trip\n";
    MuLawCompander::initializeTables();
    int max_err = 0;
    for (int v = -32768; v <= 32767; v += 137) {
        int16_t orig = static_cast<int16_t>(v);
        int16_t round = MuLawCompander::decodeSample(MuLawCompander::encodeSample(orig));
        max_err = std::max(max_err, std::abs(int(orig) - int(round)));
    }
    std::cout << "  Max abs error: " << max_err << " (expected ~200-800, not 0)\n";
    std::cout << "  " << (max_err < 2000 ? "PASS" : "FAIL") << "\n";
}

inline void testHuffman() {
    std::cout << "\n[TEST] Huffman round-trip\n";
    std::vector<uint8_t> data;
    for (int i = 0; i < 1000; i++) data.push_back(i % 7);
    auto enc = HuffmanCodec::encode(data);
    auto dec = HuffmanCodec::decode(enc);
    std::cout << "  Orig size: " << data.size() << ", Encoded: " << enc.data.size()
              << ", Decoded: " << dec.size() << "\n";
    std::cout << "  " << (dec == data ? "PASS" : "FAIL") << "\n";
}

inline void testPrediction() {
    std::cout << "\n[TEST] Predictive coding round-trip\n";
    int w = 32, h = 32;
    auto img = makeGradientImage(w, h);
    PredictiveCoder::PredictionConfig cfg;
    cfg.mode = PredictiveCoder::MODE_MEDIAN;
    cfg.use_adaptive_modes = true;

    auto enc = PredictiveCoder::encodePredictive(img, w, cfg);
    auto dec = PredictiveCoder::decodePredictive(enc.residuals, enc.row_modes, w, h, cfg);
    double psnr = computePSNR(img, dec);
    std::cout << "  Residuals: " << enc.residuals.size()
              << " (expected " << w*h*3 << ")\n";
    std::cout << "  PSNR: " << psnr << " dB\n";
    std::cout << "  " << (psnr > 99.0 ? "PASS" : "FAIL") << "\n";
}

inline void testBitpacking() {
    std::cout << "\n[TEST] Bitpacking round-trip\n";
    std::vector<uint8_t> samples;
    for (int i = 0; i < 300; i++) samples.push_back(i & 0x3F); // 6-bit values
    BitpackingOptimizer::BitpackingConfig cfg;
    cfg.bits_per_component = 6;
    cfg.component_bits = {6, 6, 6};

    auto enc = BitpackCodec::encode(samples, cfg);
    auto dec = BitpackCodec::decode(enc);
    std::cout << "  Orig: " << samples.size() << ", Encoded: " << enc.data.size()
              << ", Decoded: " << dec.size() << "\n";
    // Note: padding introduces trailing zeros; compare prefix
    bool ok = dec.size() >= samples.size() &&
              std::equal(samples.begin(), samples.end(), dec.begin());
    std::cout << "  " << (ok ? "PASS" : "FAIL") << "\n";
}

inline void testFullPipeline() {
    std::cout << "\n[TEST] Full pipeline (prediction -> mulaw -> bitpack -> huffman -> back)\n";
    int w = 32, h = 32;
    auto img = makeGradientImage(w, h);

    // Encode
    PredictiveCoder::PredictionConfig pcfg;
    pcfg.mode = PredictiveCoder::MODE_MEDIAN;
    pcfg.use_adaptive_modes = true;
    auto pred = PredictiveCoder::encodePredictive(img, w, pcfg);

    auto mu = MuLawCompander::encodeBuffer(pred.residuals);

    BitpackingOptimizer::BitpackingConfig bp;
    bp.bits_per_component = 8;
    bp.component_bits = {8, 8, 8};
    auto bpEnc = BitpackCodec::encode(mu, bp);

    auto huf = HuffmanCodec::encode(bpEnc.data);

    size_t origSize = img.size() * 3;
    size_t compSize = huf.data.size() + pred.row_modes.size() + 4;
    std::cout << "  Original: " << origSize << " bytes\n";
    std::cout << "  Compressed: " << compSize << " bytes\n";
    std::cout << "  Ratio: " << double(origSize)/compSize << ":1\n";

    // Decode
    auto hufDec = HuffmanCodec::decode(huf);
    BitpackCodec::Encoded bpEnc2; bpEnc2.data = hufDec; bpEnc2.config = bp;
    auto bpDec = BitpackCodec::decode(bpEnc2);
    auto muDec = MuLawCompander::decodeBuffer(bpDec);
    auto dec = PredictiveCoder::decodePredictive(muDec, pred.row_modes, w, h, pcfg);

    double psnr = computePSNR(img, dec);
    std::cout << "  PSNR: " << psnr << " dB\n";
    std::cout << "  " << (psnr > 30.0 ? "PASS" : "FAIL") << "\n";
}

inline void runAllTests() {
    std::cout << "====================================\n";
    std::cout << " POLYGON COMPRESSOR TEST SUITE\n";
    std::cout << "====================================\n";
    testMuLaw();
    testHuffman();
    testPrediction();
    testBitpacking();
    testFullPipeline();
    std::cout << "\n====================================\n";
    std::cout << " All tests complete\n";
    std::cout << "====================================\n";
}
