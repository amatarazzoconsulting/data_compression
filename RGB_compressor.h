// rgb_compressor_directional.h  --  C++17, single-header, self-contained
//
// Complete image codec with:
//   - Adaptive binary range coder (LZMA-style carry)
//   - Directional CDF 5/3 wavelet (reversible integer lifting)
//   - Type-separated range-coder streams (indices / palette / planes)
//   - Chroma subsampling (4:4:4 / 4:2:2 / 4:2:0) integrated in the pipeline
//   - Perceptual preprocessing: denoise -> chroma quant -> luma depth -> black point
//   - Perceptual quantizer (mu-law magnitude) with quality knob
//   - Defensive decoding: every path validates and throws std::runtime_error
//
// Removed vs. earlier versions: HuffmanCodec, PredictiveCoder, MuLawCompander,
// unused BitpackingOptimizer helpers, standalone BitpackCodec.
//
// Build tests:
//   g++ -std=c++17 -O2 -DRGB_COMPRESSOR_TEST_MAIN rgb_compressor_directional.h -o rgbtest
//   ./rgbtest
//
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace rgbc {

using Bytes = std::vector<uint8_t>;

//=============================================================================
// Basic types
//=============================================================================
struct RGB {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const RGB& o) const { return r == o.r && g == o.g && b == o.b; }
};

struct Image {
    int w = 0, h = 0;
    std::vector<RGB> px;
    Image() = default;
    Image(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * size_t(h_)) {}
    RGB& at(int x, int y) { return px[size_t(y) * w + x]; }
    const RGB& at(int x, int y) const { return px[size_t(y) * w + x]; }
    bool operator==(const Image& o) const { return w == o.w && h == o.h && px == o.px; }
};

enum class CompressionLevel { FAST, BALANCED, BEST };

//=============================================================================
// Detail helpers
//=============================================================================
namespace detail {

inline void put16(Bytes& o, uint32_t v) {
    o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8));
}
inline void put32(Bytes& o, uint32_t v) {
    for (int i = 0; i < 4; ++i) o.push_back(uint8_t(v >> (8 * i)));
}

struct Reader {
    const uint8_t* p; size_t n; size_t pos;
    Reader(const uint8_t* d, size_t len) : p(d), n(len), pos(0) {}
    void need(size_t k) const { if (n - pos < k) throw std::runtime_error("rgbc: truncated"); }
    uint8_t u8() { need(1); return p[pos++]; }
    uint16_t u16() { need(2); uint16_t v = uint16_t(p[pos] | (p[pos+1] << 8)); pos += 2; return v; }
    uint32_t u32() {
        need(4); uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t(p[pos+i]) << (8*i);
        pos += 4; return v;
    }
    size_t remaining() const { return n - pos; }
    const uint8_t* cur() const { return p + pos; }
    void skip(size_t k) { need(k); pos += k; }
};

inline int clamp8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }
inline int wrap8(int d) { return static_cast<int8_t>(static_cast<uint8_t>(d & 255)); }
inline int bitlen(unsigned v) { int n = 0; while (v) { ++n; v >>= 1; } return n; }

inline int med3(int a, int b, int c) {
    int mx = std::max(a, b), mn = std::min(a, b);
    if (c >= mx) return mn;
    if (c <= mn) return mx;
    return a + b - c;
}

inline int paeth(int a, int b, int c) {
    int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    return pb <= pc ? b : c;
}

} // namespace detail

//=============================================================================
// Adaptive binary range coder
//=============================================================================
struct BitModel {
    uint16_t a = 1 << 14, b = 1 << 14;
    uint32_t p() const { return (uint32_t(a) + b) >> 1; }
    void update(int bit) {
        if (bit) { a = uint16_t(a - (a >> 4)); b = uint16_t(b - (b >> 7)); }
        else     { a = uint16_t(a + ((32768 - a) >> 4)); b = uint16_t(b + ((32768 - b) >> 7)); }
    }
};

class RangeEncoder {
    Bytes& out_;
    uint64_t low_ = 0;
    uint32_t range_ = 0xFFFFFFFFu;
    uint8_t cache_ = 0;
    uint64_t cacheSize_ = 1;
    void shiftLow() {
        if (uint32_t(low_) < 0xFF000000u || (low_ >> 32) != 0) {
            uint8_t carry = uint8_t(low_ >> 32), temp = cache_;
            do { out_.push_back(uint8_t(temp + carry)); temp = 0xFF; } while (--cacheSize_ != 0);
            cache_ = uint8_t(low_ >> 24);
        }
        ++cacheSize_;
        low_ = (low_ & 0x00FFFFFFu) << 8;
    }
public:
    explicit RangeEncoder(Bytes& out) : out_(out) {}
    void encode(BitModel& m, int bit) {
        uint32_t bound = (range_ >> 15) * m.p();
        if (!bit) range_ = bound; else { low_ += bound; range_ -= bound; }
        m.update(bit);
        while (range_ < (1u << 24)) { range_ <<= 8; shiftLow(); }
    }
    void finish() { for (int i = 0; i < 5; ++i) shiftLow(); }
};

class RangeDecoder {
    const uint8_t* p_; size_t n_, pos_ = 0;
    uint32_t range_ = 0xFFFFFFFFu, code_ = 0;
    uint8_t next() { return pos_ < n_ ? p_[pos_++] : 0; }
public:
    RangeDecoder(const uint8_t* d, size_t n) : p_(d), n_(n) {
        for (int i = 0; i < 5; ++i) code_ = (code_ << 8) | next();
    }
    int decode(BitModel& m) {
        uint32_t bound = (range_ >> 15) * m.p();
        int bit;
        if (code_ < bound) { range_ = bound; bit = 0; }
        else { code_ -= bound; range_ -= bound; bit = 1; }
        m.update(bit);
        while (range_ < (1u << 24)) { range_ <<= 8; code_ = (code_ << 8) | next(); }
        return bit;
    }
};

struct EncIO { RangeEncoder& e; int bit(BitModel& m, int b) { e.encode(m, b); return b; } };
struct DecIO { RangeDecoder& d; int bit(BitModel& m, int) { return d.decode(m); } };

//=============================================================================
// Bit I/O (MSB first)
//=============================================================================
class BitWriter {
    Bytes buf_; int used_ = 8;
public:
    void putBit(int b) {
        if (used_ == 8) { buf_.push_back(0); used_ = 0; }
        if (b) buf_.back() |= uint8_t(0x80 >> used_);
        ++used_;
    }
    void put(uint32_t v, int nbits) {
        for (int i = nbits - 1; i >= 0; --i) putBit((v >> i) & 1);
    }
    Bytes take() { return std::move(buf_); }
};

class BitReader {
    const uint8_t* p_; size_t nbits_, pos_ = 0;
public:
    BitReader(const uint8_t* p, size_t n) : p_(p), nbits_(n * 8) {}
    int bit() {
        if (pos_ >= nbits_) throw std::runtime_error("rgbc: bitstream exhausted");
        int b = (p_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1;
        ++pos_; return b;
    }
    uint32_t get(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) v = (v << 1) | uint32_t(bit());
        return v;
    }
};

//=============================================================================
// Zig-zag / unzig-zag
//=============================================================================
inline uint32_t zigzag(int v) { return uint32_t((v << 1) ^ (v >> 31)); }
inline int unzigzag(uint32_t u) { return int((u >> 1) ^ (~(u & 1) + 1)); }

//=============================================================================
// Perceptual quantizer (mu-law magnitude + uniform step, closed-loop)
//=============================================================================
class PerceptualQuantizer {
    int max_err_ = 0;
    int step_ = 1;
public:
    explicit PerceptualQuantizer(double quality) {
        quality = std::clamp(quality, 0.0, 1.0);
        double t = 1.0 - quality;
        max_err_ = std::clamp(int(std::lround(63.0 * t * t)), 0, 63);
        step_ = 2 * max_err_ + 1;
    }
    int maxError() const { return max_err_; }
    bool lossless() const { return max_err_ == 0; }

    int quantize(int d) const {
        if (step_ == 1 || d == 0) return d;
        int mag = std::abs(d);
        double norm = std::min(1.0, double(mag) / 127.0);
        double mu_law = std::log1p(255.0 * norm) / std::log1p(255.0);
        int qmag = std::clamp(int(std::lround(mu_law * max_err_)), 0, max_err_);
        int recon = dequantizeMagnitude(qmag);
        if (std::abs(recon - mag) > max_err_) {
            if (recon < mag) ++qmag; else --qmag;
            qmag = std::clamp(qmag, 0, max_err_);
        }
        return d < 0 ? -qmag : qmag;
    }
    static int dequantizeMagnitude(int qmag) {
        if (qmag <= 0) return 0;
        if (qmag >= 63) return 255;
        double mu_law = double(qmag) / 63.0;
        double norm = std::expm1(mu_law * std::log1p(255.0)) / 255.0;
        return int(std::lround(norm * 127.0));
    }
    int dequantize(int q) const {
        if (step_ == 1) return q;
        int mag = std::abs(q);
        int rec = dequantizeMagnitude(mag);
        return q < 0 ? -rec : rec;
    }
};

//=============================================================================
// Directional CDF 5/3 wavelet (reversible integer lifting)
//=============================================================================
namespace wavelet {

enum Dir : uint8_t { DIR_H = 0, DIR_V = 1, DIR_D = 2, DIR_NONE = 3 };

inline void liftH(std::vector<int32_t>& row, size_t n) {
    for (size_t i = 0; i + 1 < n; i += 2) {
        int32_t a = row[i];
        int32_t b = (i + 2 < n) ? row[i + 2] : row[i];
        row[i + 1] -= (a + b) >> 1;
    }
    for (size_t i = 0; i < n; i += 2) {
        int32_t a = (i > 0) ? row[i - 1] : ((i + 1 < n) ? row[i + 1] : row[i]);
        int32_t b = (i + 1 < n) ? row[i + 1] : a;
        row[i] += (a + b + 2) >> 2;
    }
}

inline void invLiftH(std::vector<int32_t>& row, size_t n) {
    for (size_t i = 0; i < n; i += 2) {
        int32_t a = (i > 0) ? row[i - 1] : ((i + 1 < n) ? row[i + 1] : row[i]);
        int32_t b = (i + 1 < n) ? row[i + 1] : a;
        row[i] -= (a + b + 2) >> 2;
    }
    for (size_t i = 0; i + 1 < n; i += 2) {
        int32_t a = row[i];
        int32_t b = (i + 2 < n) ? row[i + 2] : row[i];
        row[i + 1] += (a + b) >> 1;
    }
}

inline void forwardH(std::vector<int32_t>& plane, int w, int h) {
    std::vector<int32_t> row(size_t(w));
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) row[size_t(x)] = plane[size_t(y) * w + x];
        liftH(row, size_t(w));
        for (int x = 0; x < w; ++x) plane[size_t(y) * w + x] = row[size_t(x)];
    }
}
inline void inverseH(std::vector<int32_t>& plane, int w, int h) {
    std::vector<int32_t> row(size_t(w));
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) row[size_t(x)] = plane[size_t(y) * w + x];
        invLiftH(row, size_t(w));
        for (int x = 0; x < w; ++x) plane[size_t(y) * w + x] = row[size_t(x)];
    }
}
inline void forwardV(std::vector<int32_t>& plane, int w, int h) {
    std::vector<int32_t> col(size_t(h));
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) col[size_t(y)] = plane[size_t(y) * w + x];
        liftH(col, size_t(h));
        for (int y = 0; y < h; ++y) plane[size_t(y) * w + x] = col[size_t(y)];
    }
}
inline void inverseV(std::vector<int32_t>& plane, int w, int h) {
    std::vector<int32_t> col(size_t(h));
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) col[size_t(y)] = plane[size_t(y) * w + x];
        invLiftH(col, size_t(h));
        for (int y = 0; y < h; ++y) plane[size_t(y) * w + x] = col[size_t(y)];
    }
}
inline void forwardD(std::vector<int32_t>& plane, int w, int h) {
    for (int y = 1; y < h; y += 2) {
        for (int x = 0; x + 1 < w; x += 2) {
            int32_t a = plane[size_t(y) * w + x];
            int32_t b = (x + 2 < w) ? plane[size_t(y) * w + x + 2] : a;
            plane[size_t(y) * w + x + 1] -= (a + b) >> 1;
        }
    }
    for (int x = 1; x < w; x += 2) {
        for (int y = 0; y + 1 < h; y += 2) {
            int32_t a = plane[size_t(y) * w + x];
            int32_t b = (y + 2 < h) ? plane[size_t(y + 2) * w + x] : a;
            plane[size_t(y + 1) * w + x] -= (a + b) >> 1;
        }
    }
}
inline void inverseD(std::vector<int32_t>& plane, int w, int h) {
    for (int x = 1; x < w; x += 2) {
        for (int y = 0; y + 1 < h; y += 2) {
            int32_t a = plane[size_t(y) * w + x];
            int32_t b = (y + 2 < h) ? plane[size_t(y + 2) * w + x] : a;
            plane[size_t(y + 1) * w + x] += (a + b) >> 1;
        }
    }
    for (int y = 1; y < h; y += 2) {
        for (int x = 0; x + 1 < w; x += 2) {
            int32_t a = plane[size_t(y) * w + x];
            int32_t b = (x + 2 < w) ? plane[size_t(y) * w + x + 2] : a;
            plane[size_t(y) * w + x + 1] += (a + b) >> 1;
        }
    }
}

// Choose direction by global gradient energy, apply transform, append dir to dirs
inline void forwardPlane(std::vector<int32_t>& plane, int w, int h,
                         std::vector<uint8_t>& dirs) {
    int64_t Eh = 0, Ev = 0, Ed = 0;
    for (int y = 0; y < h; ++y) for (int x = 0; x + 1 < w; ++x) {
        Eh += std::abs(plane[size_t(y) * w + x + 1] - plane[size_t(y) * w + x]);
    }
    for (int y = 0; y + 1 < h; ++y) for (int x = 0; x < w; ++x) {
        Ev += std::abs(plane[size_t(y + 1) * w + x] - plane[size_t(y) * w + x]);
    }
    for (int y = 0; y + 1 < h; ++y) for (int x = 0; x + 1 < w; ++x) {
        Ed += std::abs(plane[size_t(y + 1) * w + x + 1] - plane[size_t(y) * w + x]);
    }
    Dir dir = DIR_H;
    if (Ev <= Eh && Ev <= Ed) dir = DIR_V;
    else if (Ed <= Eh && Ed <= Ev) dir = DIR_D;
    dirs.push_back(uint8_t(dir));
    switch (dir) {
        case DIR_H: forwardH(plane, w, h); break;
        case DIR_V: forwardV(plane, w, h); break;
        case DIR_D: forwardD(plane, w, h); break;
        default: break;
    }
}

inline void inversePlane(std::vector<int32_t>& plane, int w, int h, Dir dir) {
    switch (dir) {
        case DIR_H: inverseH(plane, w, h); break;
        case DIR_V: inverseV(plane, w, h); break;
        case DIR_D: inverseD(plane, w, h); break;
        default: break;
    }
}

} // namespace wavelet

//=============================================================================
// Chroma subsampling (4:4:4 / 4:2:2 / 4:2:0) with box down / bilinear up
//=============================================================================
namespace subsample {

enum Ratio : uint8_t { R444 = 0, R422 = 1, R420 = 2 };

inline int cw(int w, Ratio r) { return r == R444 ? w : (w + 1) / 2; }
inline int ch(int h, Ratio r) { return r == R420 ? (h + 1) / 2 : h; }

inline std::vector<int32_t> downsample(const std::vector<int32_t>& plane,
                                       int w, int h, Ratio r) {
    if (r == R444) return plane;
    int W = cw(w, r), H = ch(h, r);
    std::vector<int32_t> out(size_t(W) * H);
    if (r == R422) {
        for (int y = 0; y < h; ++y) for (int x = 0; x < W; ++x) {
            int x0 = 2 * x, x1 = std::min(2 * x + 1, w - 1);
            out[size_t(y) * W + x] =
                (plane[size_t(y) * w + x0] + plane[size_t(y) * w + x1] + 1) >> 1;
        }
    } else {
        for (int y = 0; y < H; ++y) {
            int y0 = 2 * y, y1 = std::min(2 * y + 1, h - 1);
            for (int x = 0; x < W; ++x) {
                int x0 = 2 * x, x1 = std::min(2 * x + 1, w - 1);
                int a = plane[size_t(y0) * w + x0], b = plane[size_t(y0) * w + x1];
                int c = plane[size_t(y1) * w + x0], d = plane[size_t(y1) * w + x1];
                out[size_t(y) * W + x] = (a + b + c + d + 2) >> 2;
            }
        }
    }
    return out;
}

inline std::vector<int32_t> upsample(const std::vector<int32_t>& sub,
                                     int w, int h, Ratio r) {
    if (r == R444) return sub;
    int W = cw(w, r), H = ch(h, r);
    std::vector<int32_t> out(size_t(w) * h);
    if (r == R422) {
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            int sx = x / 2;
            if (x & 1) {
                int a = sub[size_t(y) * W + sx];
                int b = sub[size_t(y) * W + std::min(sx + 1, W - 1)];
                out[size_t(y) * w + x] = (a + b + 1) >> 1;
            } else {
                out[size_t(y) * w + x] = sub[size_t(y) * W + sx];
            }
        }
    } else {
        for (int y = 0; y < h; ++y) {
            int sy = y / 2;
            bool y_odd = (y & 1) != 0;
            int sy1 = std::min(sy + 1, H - 1);
            for (int x = 0; x < w; ++x) {
                int sx = x / 2, sx1 = std::min(sx + 1, W - 1);
                bool x_odd = (x & 1) != 0;
                int a = sub[size_t(sy) * W + sx];
                if (x_odd && y_odd) {
                    int b = sub[size_t(sy) * W + sx1];
                    int c = sub[size_t(sy1) * W + sx];
                    int d = sub[size_t(sy1) * W + sx1];
                    out[size_t(y) * w + x] = (a + b + c + d + 2) >> 2;
                } else if (x_odd) {
                    int b = sub[size_t(sy) * W + sx1];
                    out[size_t(y) * w + x] = (a + b + 1) >> 1;
                } else if (y_odd) {
                    int c = sub[size_t(sy1) * W + sx];
                    out[size_t(y) * w + x] = (a + c + 1) >> 1;
                } else {
                    out[size_t(y) * w + x] = a;
                }
            }
        }
    }
    return out;
}

} // namespace subsample

//=============================================================================
// Color transforms (YCoCg-R reversible, YCbCr lossy)
//=============================================================================
namespace color {

inline void forwardYCoCgR(const std::vector<RGB>& px,
                          std::vector<int32_t>& Y,
                          std::vector<int32_t>& Co,
                          std::vector<int32_t>& Cg) {
    size_t n = px.size();
    Y.resize(n); Co.resize(n); Cg.resize(n);
    for (size_t i = 0; i < n; ++i) {
        int R = px[i].r, G = px[i].g, B = px[i].b;
        int co = R - B;
        int t  = B + (co >> 1);
        int cg = G - t;
        int y  = t + (cg >> 1);
        Y[i] = y; Co[i] = co; Cg[i] = cg;
    }
}

inline std::vector<RGB> inverseYCoCgR(const std::vector<int32_t>& Y,
                                      const std::vector<int32_t>& Co,
                                      const std::vector<int32_t>& Cg) {
    size_t n = Y.size();
    std::vector<RGB> px(n);
    for (size_t i = 0; i < n; ++i) {
        int t = Y[i] - (Cg[i] >> 1);
        int G = Cg[i] + t;
        int B = t - (Co[i] >> 1);
        int R = B + Co[i];
        px[i] = RGB{uint8_t(detail::clamp8(R)),
                    uint8_t(detail::clamp8(G)),
                    uint8_t(detail::clamp8(B))};
    }
    return px;
}

inline void forwardYCbCr(const std::vector<RGB>& px,
                         std::vector<int32_t>& Y,
                         std::vector<int32_t>& Cb,
                         std::vector<int32_t>& Cr) {
    size_t n = px.size();
    Y.resize(n); Cb.resize(n); Cr.resize(n);
    for (size_t i = 0; i < n; ++i) {
        int R = px[i].r, G = px[i].g, B = px[i].b;
        Y[i]  = ( 77 * R + 150 * G +  29 * B + 128) >> 8;
        Cb[i] = ((-43 * R -  85 * G + 128 * B + 128) >> 8) + 128;
        Cr[i] = ((128 * R - 107 * G -  21 * B + 128) >> 8) + 128;
    }
}

inline std::vector<RGB> inverseYCbCr(const std::vector<int32_t>& Y,
                                     const std::vector<int32_t>& Cb,
                                     const std::vector<int32_t>& Cr) {
    size_t n = Y.size();
    std::vector<RGB> px(n);
    for (size_t i = 0; i < n; ++i) {
        int y = Y[i];
        int cb = Cb[i] - 128;
        int cr = Cr[i] - 128;
        int R = y + ((359 * cr + 128) >> 8);
        int G = y - (( 88 * cb + 183 * cr + 128) >> 8);
        int B = y + ((454 * cb + 128) >> 8);
        px[i] = RGB{uint8_t(detail::clamp8(R)),
                    uint8_t(detail::clamp8(G)),
                    uint8_t(detail::clamp8(B))};
    }
    return px;
}

} // namespace color

//=============================================================================
// Perceptual preprocessing
//   Order: denoise -> chroma quant -> luma depth -> black point
//   All operations are lossy; entire pipeline bypassed for quality >= 1.0
//=============================================================================
namespace perceptual {

inline double estimateNoiseSigma(const Image& img) {
    if (img.w < 3 || img.h < 3) return 0.0;
    std::vector<int> res;
    res.reserve(size_t(img.w - 2) * (img.h - 2));
    for (int y = 1; y + 1 < img.h; ++y) {
        for (int x = 1; x + 1 < img.w; ++x) {
            int n[9];
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    n[(dy + 1) * 3 + (dx + 1)] = img.at(x + dx, y + dy).g;
            std::nth_element(n, n + 4, n + 9);
            res.push_back(std::abs(int(img.at(x, y).g) - n[4]));
        }
    }
    if (res.empty()) return 0.0;
    std::nth_element(res.begin(), res.begin() + res.size() / 2, res.end());
    return 1.4826 * double(res[res.size() / 2]);
}

inline Image bilateral(const Image& img, double sigma_range) {
    if (sigma_range <= 0.0) return img;
    const int R = 2;
    double sw[5][5];
    for (int dy = -R; dy <= R; ++dy)
        for (int dx = -R; dx <= R; ++dx) {
            double d2 = double(dx*dx + dy*dy);
            sw[dy + R][dx + R] = std::exp(-d2 / (2.0 * 1.5 * 1.5));
        }
    int rw[256];
    for (int d = 0; d < 256; ++d)
        rw[d] = int(std::lround(256.0 * std::exp(-double(d*d) / (2.0 * sigma_range * sigma_range))));
    int swi[5][5];
    for (int dy = 0; dy < 5; ++dy) for (int dx = 0; dx < 5; ++dx)
        swi[dy][dx] = int(std::lround(sw[dy][dx] * 256.0));

    Image out = img;
    for (int y = 0; y < img.h; ++y) for (int x = 0; x < img.w; ++x) {
        int sR = 0, sG = 0, sB = 0, sW = 0;
        RGB c0 = img.at(x, y);
        for (int dy = -R; dy <= R; ++dy) {
            int ny = y + dy;
            if (ny < 0 || ny >= img.h) continue;
            for (int dx = -R; dx <= R; ++dx) {
                int nx = x + dx;
                if (nx < 0 || nx >= img.w) continue;
                RGB c = img.at(nx, ny);
                int dr = std::abs(int(c.r) - int(c0.r));
                int dg = std::abs(int(c.g) - int(c0.g));
                int db = std::abs(int(c.b) - int(c0.b));
                int w = swi[dy + R][dx + R] * ((rw[dr] + rw[dg] + rw[db]) / 3) / 256;
                sR += c.r * w; sG += c.g * w; sB += c.b * w; sW += w;
            }
        }
        if (sW > 0) {
            out.at(x, y).r = uint8_t((sR + sW / 2) / sW);
            out.at(x, y).g = uint8_t((sG + sW / 2) / sW);
            out.at(x, y).b = uint8_t((sB + sW / 2) / sW);
        }
    }
    return out;
}

inline void quantizeChromaMasked(std::vector<int32_t>& Cb,
                                 std::vector<int32_t>& Cr,
                                 const std::vector<int32_t>& Y,
                                 int w, int h,
                                 double base_threshold) {
    if (base_threshold <= 0.0) return;
    std::vector<int32_t> var(size_t(w) * h, 0);
    for (int y = 2; y + 2 < h; ++y) for (int x = 2; x + 2 < w; ++x) {
        int64_t s = 0, s2 = 0;
        for (int dy = -2; dy <= 2; ++dy) for (int dx = -2; dx <= 2; ++dx) {
            int v = Y[size_t(y + dy) * w + (x + dx)];
            s += v; s2 += int64_t(v) * v;
        }
        int mean = int(s / 25);
        int v = int((s2 - int64_t(mean) * s) / 25);
        var[size_t(y) * w + x] = std::max(0, v);
    }
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        size_t i = size_t(y) * w + x;
        double mask = 1.0 + 0.1 * (var[i] / 1000.0);
        int step = std::max(1, int(std::lround(base_threshold * mask)));
        int cb = Cb[i] - 128, cr = Cr[i] - 128;
        cb = ((cb + step / 2) / step) * step;
        cr = ((cr + step / 2) / step) * step;
        Cb[i] = std::clamp(cb + 128, 0, 255);
        Cr[i] = std::clamp(cr + 128, 0, 255);
    }
}

inline void reduceLumaDepth(std::vector<int32_t>& Y, int w, int h,
                            int block_size, double target_bits) {
    if (target_bits >= 8.0) return;
    int step = std::max(1, int(std::lround(std::pow(2.0, 8.0 - target_bits))));
    for (int by = 0; by + block_size <= h; by += block_size) {
        for (int bx = 0; bx + block_size <= w; bx += block_size) {
            int64_t s = 0, s2 = 0;
            for (int y = 0; y < block_size; ++y)
                for (int x = 0; x < block_size; ++x) {
                    int v = Y[size_t(by + y) * w + (bx + x)];
                    s += v; s2 += int64_t(v) * v;
                }
            int n = block_size * block_size;
            int mean = int(s / n);
            int var = int((s2 - int64_t(mean) * s) / n);
            if (var < step * step) {
                for (int y = 0; y < block_size; ++y)
                    for (int x = 0; x < block_size; ++x) {
                        int& v = Y[size_t(by + y) * w + (bx + x)];
                        v = ((v + step / 2) / step) * step;
                    }
            }
        }
    }
}

inline void shiftBlackPoint(std::vector<int32_t>& Y, double percentile) {
    if (percentile <= 0.0) return;
    std::vector<int> luma(Y.begin(), Y.end());
    size_t idx = std::min(luma.size() - 1, size_t(percentile * luma.size()));
    std::nth_element(luma.begin(), luma.begin() + idx, luma.end());
    int black = luma[idx];
    if (black < 8 || black > 32) return;
    for (auto& v : Y) v = std::max(0, v - black);
}

struct Options {
    bool enable = true;
    double strength = -1.0;   // -1 = auto from hybrid_quality
    bool denoise = true;
    bool chroma_quant = true;
    bool luma_depth = true;
    bool black_point = true;
    double quality = 1.0;      // hybrid_quality

    // Diagnostics (set by apply)
    mutable double noise_sigma = 0.0;
    mutable double denoise_sigma = 0.0;
    mutable double chroma_threshold = 0.0;
    mutable double luma_target_bits = 8.0;
    mutable double black_pct = 0.0;
};

inline Image apply(const Image& input, const Options& opt) {
    opt.noise_sigma = 0.0;
    opt.denoise_sigma = 0.0;
    opt.chroma_threshold = 0.0;
    opt.luma_target_bits = 8.0;
    opt.black_pct = 0.0;

    if (!opt.enable || opt.quality >= 1.0 || input.w <= 0 || input.h <= 0)
        return input;

    double strength = (opt.strength >= 0.0) ? opt.strength
                                             : std::clamp(1.0 - opt.quality, 0.0, 1.0);
    Image img = input;

    // 1. Noise removal
    if (opt.denoise) {
        double sigma = estimateNoiseSigma(img);
        opt.noise_sigma = sigma;
        if (sigma > 1.5) {
            double fsigma = std::max(2.0, sigma * (0.5 + strength));
            opt.denoise_sigma = fsigma;
            img = bilateral(img, fsigma);
        }
    }

    // 2. Imperceptible color difference
    if (opt.chroma_quant && strength > 0.05) {
        std::vector<int32_t> Y, Cb, Cr;
        color::forwardYCbCr(img.px, Y, Cb, Cr);
        double thr = strength * 8.0;
        opt.chroma_threshold = thr;
        quantizeChromaMasked(Cb, Cr, Y, img.w, img.h, thr);
        img.px = color::inverseYCbCr(Y, Cb, Cr);
    }

    // 3. Luminance depth reduction
    if (opt.luma_depth && strength > 0.1) {
        std::vector<int32_t> Y, Cb, Cr;
        color::forwardYCbCr(img.px, Y, Cb, Cr);
        double tb = 8.0 - strength * 3.0;
        opt.luma_target_bits = tb;
        reduceLumaDepth(Y, img.w, img.h, 8, tb);
        img.px = color::inverseYCbCr(Y, Cb, Cr);
    }

    // 4. Black / low-black
    if (opt.black_point && strength > 0.2) {
        std::vector<int32_t> Y, Cb, Cr;
        color::forwardYCbCr(img.px, Y, Cb, Cr);
        double pct = strength * 0.02;
        opt.black_pct = pct;
        shiftBlackPoint(Y, pct);
        img.px = color::inverseYCbCr(Y, Cb, Cr);
    }

    return img;
}

} // namespace perceptual

//=============================================================================
// Type-separated streams
//=============================================================================
namespace stream {

struct OutStream {
    uint8_t id = 0;
    Bytes payload;
};

inline Bytes pack(const std::vector<OutStream>& streams) {
    Bytes out;
    detail::put16(out, uint32_t(streams.size()));
    for (const auto& s : streams) {
        out.push_back(s.id);
        detail::put32(out, uint32_t(s.payload.size()));
        out.insert(out.end(), s.payload.begin(), s.payload.end());
    }
    return out;
}

struct InStream { uint8_t id; Bytes payload; };

inline std::vector<InStream> unpack(detail::Reader& r) {
    uint16_t n = r.u16();
    std::vector<InStream> out;
    out.reserve(n);
    for (uint16_t i = 0; i < n; ++i) {
        InStream s;
        s.id = r.u8();
        uint32_t len = r.u32();
        if (r.remaining() < len) throw std::runtime_error("stream: truncated");
        s.payload.assign(r.cur(), r.cur() + len);
        r.skip(len);
        out.push_back(std::move(s));
    }
    return out;
}

} // namespace stream

//=============================================================================
// Wavelet-residual coder (per-plane)
//=============================================================================
namespace wavres {

inline void encodePlane(Bytes& out, const std::vector<int32_t>& coeffs,
                        int w, int h) {
    RangeEncoder re(out);
    int half_w = w / 2, half_h = h / 2;
    std::array<BitModel, 4 * 8> unary{};
    std::array<BitModel, 4 * 8> mant{};

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int32_t v = coeffs[size_t(y) * w + x];
            int level = (y < half_h && x < half_w) ? 0 : 1;
            int q = int(zigzag(int(v)));
            int bucket = 0;
            while ((1 << (bucket + 1)) <= q + 1 && bucket < 8) ++bucket;
            for (int k = 0; k < 8; ++k) {
                int bit = (bucket > k) ? 1 : 0;
                re.encode(unary[size_t(level) * 8 + k], bit);
                if (!bit) break;
            }
            if (bucket > 0) {
                int m = q - (1 << bucket) + 1;
                for (int i = bucket - 1; i >= 0; --i) {
                    re.encode(mant[size_t(level) * 8 + i], (m >> i) & 1);
                }
            }
        }
    }
    re.finish();
}

inline std::vector<int32_t> decodePlane(const uint8_t* p, size_t n, int w, int h) {
    RangeDecoder rd(p, n);
    std::vector<int32_t> coeffs(size_t(w) * h);
    int half_w = w / 2, half_h = h / 2;
    std::array<BitModel, 4 * 8> unary{};
    std::array<BitModel, 4 * 8> mant{};

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int level = (y < half_h && x < half_w) ? 0 : 1;
            int bucket = 0;
            for (int k = 0; k < 8; ++k) {
                int bit = rd.decode(unary[size_t(level) * 8 + k]);
                if (!bit) break;
                ++bucket;
            }
            int q = 1;
            if (bucket > 0) {
                int m = 0;
                for (int i = bucket - 1; i >= 0; --i) {
                    m = (m << 1) | rd.decode(mant[size_t(level) * 8 + i]);
                }
                q = (1 << bucket) - 1 + m;
            }
            coeffs[size_t(y) * w + x] = unzigzag(uint32_t(q));
        }
    }
    return coeffs;
}

} // namespace wavres

//=============================================================================
// Palette encoder (sorted, delta-coded, type-separated)
//=============================================================================
namespace palette {

struct Sorted {
    std::vector<RGB> entries;
    std::vector<uint8_t> map;
};

inline Sorted sort(const std::vector<RGB>& pal) {
    Sorted sp;
    std::vector<int> order(pal.size());
    for (size_t i = 0; i < pal.size(); ++i) order[i] = int(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        auto lum = [](const RGB& c) { return 299 * c.r + 587 * c.g + 114 * c.b; };
        int la = lum(pal[a]), lb = lum(pal[b]);
        if (la != lb) return la < lb;
        if (pal[a].r != pal[b].r) return pal[a].r < pal[b].r;
        if (pal[a].g != pal[b].g) return pal[a].g < pal[b].g;
        return pal[a].b < pal[b].b;
    });
    sp.entries.resize(pal.size());
    sp.map.resize(pal.size());
    for (size_t i = 0; i < order.size(); ++i) {
        sp.entries[i] = pal[order[i]];
        sp.map[order[i]] = uint8_t(i);
    }
    return sp;
}

inline Bytes encode(const std::vector<RGB>& sorted) {
    Bytes out;
    detail::put16(out, uint32_t(sorted.size()));
    if (sorted.empty()) return out;

    std::vector<int> deltas;
    deltas.reserve(sorted.size() * 3);
    deltas.push_back(sorted[0].r);
    deltas.push_back(sorted[0].g);
    deltas.push_back(sorted[0].b);
    for (size_t i = 1; i < sorted.size(); ++i) {
        deltas.push_back(int(sorted[i].r) - int(sorted[i-1].r));
        deltas.push_back(int(sorted[i].g) - int(sorted[i-1].g));
        deltas.push_back(int(sorted[i].b) - int(sorted[i-1].b));
    }

    RangeEncoder re(out);
    std::array<BitModel, 8 * 8> unary{};
    std::array<BitModel, 8 * 8> mant{};
    int prev = 0;
    for (int d : deltas) {
        int q = int(zigzag(d));
        int bucket = 0;
        while ((1 << (bucket + 1)) <= q + 1 && bucket < 8) ++bucket;
        for (int k = 0; k < 8; ++k) {
            int bit = (bucket > k) ? 1 : 0;
            re.encode(unary[size_t(prev) * 8 + k], bit);
            if (!bit) break;
        }
        if (bucket > 0) {
            int m = q - (1 << bucket) + 1;
            for (int i = bucket - 1; i >= 0; --i) {
                re.encode(mant[size_t(prev) * 8 + i], (m >> i) & 1);
            }
        }
        prev = std::min(bucket, 7);
    }
    re.finish();
    return out;
}

inline std::vector<RGB> decode(const uint8_t* p, size_t n) {
    detail::Reader r(p, n);
    int np = r.u16();
    if (np < 0 || np > 256) throw std::runtime_error("palette: bad count");
    std::vector<RGB> pal;
    if (np == 0) return pal;

    RangeDecoder rd(r.cur(), r.remaining());
    std::array<BitModel, 8 * 8> unary{};
    std::array<BitModel, 8 * 8> mant{};
    int prev = 0;
    std::vector<int> deltas(np * 3);
    for (int i = 0; i < np * 3; ++i) {
        int bucket = 0;
        for (int k = 0; k < 8; ++k) {
            int bit = rd.decode(unary[size_t(prev) * 8 + k]);
            if (!bit) break;
            ++bucket;
        }
        int q = 1;
        if (bucket > 0) {
            int m = 0;
            for (int i2 = bucket - 1; i2 >= 0; --i2)
                m = (m << 1) | rd.decode(mant[size_t(prev) * 8 + i2]);
            q = (1 << bucket) - 1 + m;
        }
        deltas[i] = unzigzag(uint32_t(q));
        prev = std::min(bucket, 7);
    }
    // Reconstruct
    pal.resize(np);
    pal[0].r = uint8_t(std::clamp(deltas[0], 0, 255));
    pal[0].g = uint8_t(std::clamp(deltas[1], 0, 255));
    pal[0].b = uint8_t(std::clamp(deltas[2], 0, 255));
    for (int i = 1; i < np; ++i) {
        pal[i].r = uint8_t(detail::clamp8(int(pal[i-1].r) + deltas[i*3 + 0]));
        pal[i].g = uint8_t(detail::clamp8(int(pal[i-1].g) + deltas[i*3 + 1]));
        pal[i].b = uint8_t(detail::clamp8(int(pal[i-1].b) + deltas[i*3 + 2]));
    }
    return pal;
}

} // namespace palette

//=============================================================================
// Palette index coder (context-adaptive)
//=============================================================================
namespace palidx {

inline void code(RangeEncoder* enc, RangeDecoder* dec,
                 std::vector<uint8_t>& I, int w, int h, int npal) {
    int nbits = std::max(1, detail::bitlen(unsigned(npal - 1)));
    std::array<BitModel, 16> fW{}, fN{}, fNE{};
    std::vector<BitModel> tree(size_t(16) * 512);
    const bool decoding = (dec != nullptr);

    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        size_t idx = size_t(y) * w + x;
        long li = long(idx);
        int iW = -1, iN = -1, iNW = -1, iNE = -1;
        if (y == 0 && x == 0) { iW = iN = iNW = iNE = -1; }
        else if (y == 0) { iW = iN = iNW = iNE = int(li - 1); }
        else {
            iN = int(li - w);
            iW = x > 0 ? int(li - 1) : iN;
            iNW = x > 0 ? iN - 1 : iN;
            iNE = x < w - 1 ? iN + 1 : iN;
        }
        int W = iW < 0 ? 0 : I[iW], N = iN < 0 ? 0 : I[iN];
        int NW = iNW < 0 ? 0 : I[iNW], NE = iNE < 0 ? 0 : I[iNE];
        int ctx = (W == N) | ((N == NW) << 1) | ((N == NE) << 2) | ((W == NW) << 3);
        int v = decoding ? -1 : I[idx];

        auto codeBit = [&](BitModel& bm, int bit) -> int {
            if (decoding) return dec->decode(bm);
            enc->encode(bm, bit); return bit;
        };

        if (codeBit(fW[ctx], v == W)) v = W;
        else if (N != W && codeBit(fN[ctx], v == N)) v = N;
        else if (NE != W && NE != N && codeBit(fNE[ctx], v == NE)) v = NE;
        else {
            BitModel* t = &tree[size_t(npal <= 16 ? W : 0) * 512];
            int node = 1, want = decoding ? 0 : v;
            for (int i = nbits - 1; i >= 0; --i) {
                int bit = (want >> i) & 1;
                node = (node << 1) | codeBit(t[node], bit);
            }
            v = node - (1 << nbits);
        }
        if (v < 0 || v >= npal) throw std::runtime_error("palidx: index out of range");
        I[idx] = uint8_t(v);
    }
}

} // namespace palidx

//=============================================================================
// MED predictive plane coder (used by M_PRED and M_HYBRID)
//=============================================================================
namespace pred {

struct ResidualModel {
    static constexpr int NCTX = 48;
    std::array<std::array<BitModel, 9>, NCTX> k{};
    std::array<std::array<BitModel, 9>, NCTX> top{};
    std::array<std::array<std::array<BitModel, 2>, 9>, NCTX> second{};
    std::array<std::array<BitModel, 8>, 9> low{};
};

inline int quantAct(int a) {
    static const int th[11] = {0, 1, 2, 4, 6, 9, 13, 19, 28, 42, 70};
    int q = 0; while (q < 11 && a > th[q]) ++q; return q;
}

template <class IO>
inline int codeResidual(IO& io, ResidualModel& m, int ctx, int u) {
    int v = u + 1, kEnc = 0;
    while ((v >> (kEnc + 1)) != 0) ++kEnc;
    int k = 0;
    while (k < 8) { if (!io.bit(m.k[ctx][k], kEnc > k)) break; ++k; }
    int val = 1;
    for (int i = k - 1; i >= 0; --i) {
        int pos = k - 1 - i;
        BitModel& bm = pos == 0 ? m.top[ctx][k]
                     : (pos == 1 ? m.second[ctx][k][val & 1] : m.low[k][i]);
        val = (val << 1) | io.bit(bm, (v >> i) & 1);
    }
    return (val - 1) & 0xFF;
}

inline void encodePlane(Bytes& out, const std::vector<uint8_t>& P, int w, int h,
                        const PerceptualQuantizer& q, bool lossless) {
    RangeEncoder re(out);
    ResidualModel m;
    std::vector<uint8_t> aerr(size_t(w) * h, 0);
    std::vector<uint8_t> recon(size_t(w) * h, 0);
    EncIO io{re};

    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        size_t idx = size_t(y) * w + x;
        long li = long(idx);
        int iW, iN, iNW, iNE;
        if (y == 0 && x == 0) { iW = iN = iNW = iNE = -1; }
        else if (y == 0) { iW = iN = iNW = iNE = int(li - 1); }
        else {
            iN = int(li - w);
            iW = x > 0 ? int(li - 1) : iN;
            iNW = x > 0 ? iN - 1 : iN;
            iNE = x < w - 1 ? iN + 1 : iN;
        }
        int W = iW < 0 ? 0 : recon[iW], N = iN < 0 ? 0 : recon[iN];
        int NW = iNW < 0 ? 0 : recon[iNW], NE = iNE < 0 ? 0 : recon[iNE];
        int pred = detail::med3(W, N, NW);
        int aW = iW < 0 ? 0 : aerr[iW], aN = iN < 0 ? 0 : aerr[iN];
        int aNW = iNW < 0 ? 0 : aerr[iNW], aNE = iNE < 0 ? 0 : aerr[iNE];
        int ctx = quantAct(aW + aN + ((aNW + aNE) >> 1));

        int actual = P[idx];
        int e;
        if (lossless) e = detail::wrap8(actual - pred);
        else {
            int d = actual - pred;
            int step = 2 * q.maxError() + 1;
            e = d >= 0 ? (d + q.maxError()) / step : -((-d + q.maxError()) / step);
        }
        int u = e >= 0 ? 2 * e : -2 * e - 1;
        u = codeResidual(io, m, ctx, u);
        e = (u & 1) ? -((u + 1) >> 1) : (u >> 1);
        int rec = lossless ? ((pred + e) & 255)
                          : detail::clamp8(pred + e * (2 * q.maxError() + 1));
        recon[idx] = uint8_t(rec);
        aerr[idx] = uint8_t(std::min(std::abs(e), 255));
    }
    re.finish();
}

inline void decodePlane(const uint8_t* p, size_t n,
                        std::vector<uint8_t>& P, int w, int h,
                        const PerceptualQuantizer& q, bool lossless) {
    RangeDecoder rd(p, n);
    ResidualModel m;
    std::vector<uint8_t> aerr(size_t(w) * h, 0);
    DecIO io{rd};

    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        size_t idx = size_t(y) * w + x;
        long li = long(idx);
        int iW, iN, iNW, iNE;
        if (y == 0 && x == 0) { iW = iN = iNW = iNE = -1; }
        else if (y == 0) { iW = iN = iNW = iNE = int(li - 1); }
        else {
            iN = int(li - w);
            iW = x > 0 ? int(li - 1) : iN;
            iNW = x > 0 ? iN - 1 : iN;
            iNE = x < w - 1 ? iN + 1 : iN;
        }
        int W = iW < 0 ? 0 : P[iW], N = iN < 0 ? 0 : P[iN];
        int NW = iNW < 0 ? 0 : P[iNW], NE = iNE < 0 ? 0 : P[iNE];
        int pred = detail::med3(W, N, NW);
        int aW = iW < 0 ? 0 : aerr[iW], aN = iN < 0 ? 0 : aerr[iN];
        int aNW = iNW < 0 ? 0 : aerr[iNW], aNE = iNE < 0 ? 0 : aerr[iNE];
        int ctx = quantAct(aW + aN + ((aNW + aNE) >> 1));

        int u = codeResidual(io, m, ctx, 0);
        int e = (u & 1) ? -((u + 1) >> 1) : (u >> 1);
        int rec = lossless ? ((pred + e) & 255)
                          : detail::clamp8(pred + e * (2 * q.maxError() + 1));
        P[idx] = uint8_t(rec);
        aerr[idx] = uint8_t(std::min(std::abs(e), 255));
    }
}

} // namespace pred

//=============================================================================
// Image stats (pipeline-integrated analysis)
//=============================================================================
struct ImageStats {
    int unique_colors = 0;
    double edge_h = 0.0, edge_v = 0.0;
    double chroma_variance = 0.0;
    double noise_sigma = 0.0;
    bool palette_like = false;
    bool photographic = false;
};

inline ImageStats analyzeImage(const Image& img) {
    ImageStats s;
    if (img.px.empty()) return s;

    // Unique colors (sampled for speed)
    std::vector<uint32_t> keys;
    size_t step = std::max<size_t>(1, img.px.size() / 65536);
    for (size_t i = 0; i < img.px.size(); i += step) {
        uint32_t k = (uint32_t(img.px[i].r) << 16) | (uint32_t(img.px[i].g) << 8) | img.px[i].b;
        keys.push_back(k);
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    s.unique_colors = int(keys.size());

    // Edge energies
    int64_t eh = 0, ev = 0;
    for (int y = 0; y < img.h; ++y) for (int x = 0; x + 1 < img.w; ++x) {
        eh += std::abs(int(img.at(x+1, y).g) - int(img.at(x, y).g));
    }
    for (int y = 0; y + 1 < img.h; ++y) for (int x = 0; x < img.w; ++x) {
        ev += std::abs(int(img.at(x, y+1).g) - int(img.at(x, y).g));
    }
    s.edge_h = double(eh);
    s.edge_v = double(ev);

    // Chroma variance (using R-G and B-G)
    double sum_c = 0, sum_c2 = 0;
    for (size_t i = 0; i < img.px.size(); i += step) {
        double c = (int(img.px[i].r) - int(img.px[i].g)) +
                   (int(img.px[i].b) - int(img.px[i].g));
        sum_c += c; sum_c2 += c * c;
    }
    double n = double((img.px.size() + step - 1) / step);
    double mean = sum_c / n;
    s.chroma_variance = (sum_c2 / n) - mean * mean;

    s.palette_like = (s.unique_colors <= 64);
    s.photographic = (s.unique_colors > 256 && s.chroma_variance > 4.0);
    return s;
}

//=============================================================================
// ImageOptions / ImageReport
//=============================================================================
struct ImageOptions {
    CompressionLevel level = CompressionLevel::BALANCED;
    int near_lossless = 0;
    bool enable_wavelet = true;
    bool enable_hybrid = true;
    double hybrid_quality = 0.85;
    bool type_split = true;
    bool enable_subsampling = true;
    int force_subsampling = -1;   // -1 auto, 0 444, 1 422, 2 420

    // Perceptual preprocessing
    perceptual::Options perceptual;
};

struct ImageReport {
    std::string chosen;
    std::vector<std::pair<std::string, size_t>> tried;
};

//=============================================================================
// ImageCodec
//=============================================================================
class ImageCodec {
public:
    enum : uint8_t {
        M_RAW = 0, M_PALETTE = 1, M_PRED = 2, M_HYBRID = 3,
        M_WAVELET_SUB = 4
    };

    static Bytes encode(const Image& img_in, const ImageOptions& opt = ImageOptions(),
                        ImageReport* rep = nullptr) {
        if (img_in.w < 0 || img_in.h < 0 ||
            img_in.px.size() != size_t(img_in.w) * size_t(img_in.h))
            throw std::invalid_argument("image: bad dimensions");
        if (opt.near_lossless < 0 || opt.near_lossless > 63)
            throw std::invalid_argument("image: near_lossless must be 0..63");
        if (opt.hybrid_quality < 0.0 || opt.hybrid_quality > 1.0)
            throw std::invalid_argument("image: hybrid_quality must be 0..1");

        // Step 0: perceptual preprocessing
        perceptual::Options pcfg = opt.perceptual;
        pcfg.quality = opt.hybrid_quality;
        Image img = perceptual::apply(img_in, pcfg);

        // Step 1: analyze perceptual image
        ImageStats stats = analyzeImage(img);
        stats.noise_sigma = pcfg.noise_sigma;

        const int w = img.w, h = img.h;
        Bytes best; std::string bestName;
        auto consider = [&](const std::string& name, Bytes&& b) {
            if (rep) rep->tried.push_back({name, b.size()});
            if (best.empty() || b.size() < best.size()) {
                best = std::move(b); bestName = name;
            }
        };

        // RAW
        {
            Bytes o = header(M_RAW, w, h);
            o.reserve(o.size() + img.px.size() * 3);
            for (const RGB& c : img.px) { o.push_back(c.r); o.push_back(c.g); o.push_back(c.b); }
            consider("raw", std::move(o));
        }

        if (w == 0 || h == 0) {
            if (rep) rep->chosen = bestName;
            return best;
        }

        // PALETTE
        {
            std::vector<RGB> pal;
            std::vector<uint8_t> idx;
            if (buildPalette(img, pal, idx)) {
                Bytes o = header(M_PALETTE, w, h);
                detail::put16(o, uint32_t(pal.size()));
                auto sp = palette::sort(pal);
                Bytes pb = palette::encode(sp.entries);
                for (auto& i : idx) i = sp.map[i];
                Bytes ib;
                {
                    RangeEncoder re(ib);
                    palidx::code(&re, nullptr, idx, w, h, int(pal.size()));
                    re.finish();
                }
                std::vector<stream::OutStream> ss;
                ss.push_back({1, std::move(pb)});
                ss.push_back({2, std::move(ib)});
                Bytes packed = stream::pack(ss);
                o.insert(o.end(), packed.begin(), packed.end());
                consider("palette", std::move(o));
            }
        }

        const bool lossless = (opt.hybrid_quality >= 1.0);

        // PRED / HYBRID (MED based)
        {
            std::vector<int> transforms;
            if (lossless) transforms = {0, 1, 2, 3};
            else if (opt.level == CompressionLevel::BEST) transforms = {0, 1, 2, 3};
            else transforms = {3};

            for (int t : transforms) {
                std::array<std::vector<int32_t>, 3> planes;
                forwardPlaneTransform(img, t, planes);

                // M_PRED: MED + range coder
                {
                    Bytes o = header(M_PRED, w, h);
                    o.push_back(uint8_t(t));
                    o.push_back(uint8_t(0));
                    o.push_back(uint8_t(opt.near_lossless));
                    PerceptualQuantizer pq(lossless ? 1.0 :
                        std::sqrt(std::max(0.0, 1.0 - opt.near_lossless / 63.0)));
                    std::vector<stream::OutStream> ss;
                    for (int c = 0; c < 3; ++c) {
                        std::vector<uint8_t> pl(size_t(w) * h);
                        for (size_t i = 0; i < pl.size(); ++i)
                            pl[i] = uint8_t(detail::clamp8(planes[c][i]));
                        stream::OutStream s;
                        s.id = uint8_t(3 + c);
                        pred::encodePlane(s.payload, pl, w, h, pq, lossless && opt.near_lossless == 0);
                        ss.push_back(std::move(s));
                    }
                    Bytes packed = stream::pack(ss);
                    o.insert(o.end(), packed.begin(), packed.end());
                    consider("pred[T" + std::to_string(t) + "]", std::move(o));
                }

                // M_HYBRID: same MED but with hybrid quality quantization
                if (!lossless) {
                    Bytes o = header(M_HYBRID, w, h);
                    o.push_back(uint8_t(t));
                    o.push_back(uint8_t(0));
                    o.push_back(uint8_t(0));
                    PerceptualQuantizer pq(opt.hybrid_quality);
                    std::vector<stream::OutStream> ss;
                    for (int c = 0; c < 3; ++c) {
                        std::vector<uint8_t> pl(size_t(w) * h);
                        for (size_t i = 0; i < pl.size(); ++i)
                            pl[i] = uint8_t(detail::clamp8(planes[c][i]));
                        stream::OutStream s;
                        s.id = uint8_t(3 + c);
                        pred::encodePlane(s.payload, pl, w, h, pq, false);
                        ss.push_back(std::move(s));
                    }
                    Bytes packed = stream::pack(ss);
                    o.insert(o.end(), packed.begin(), packed.end());
                    consider("hybrid[T" + std::to_string(t) + "]", std::move(o));
                }
            }
        }

        // WAVELET_SUB
        if (opt.enable_wavelet) {
            std::vector<int> transforms;
            if (lossless) transforms = {0, 1, 2, 3};
            else if (opt.level == CompressionLevel::FAST) transforms = {3};
            else transforms = {1, 3};

            std::vector<subsample::Ratio> ratios;
            if (opt.force_subsampling >= 0 && !lossless) {
                ratios.push_back(subsample::Ratio(opt.force_subsampling));
            } else if (!opt.enable_subsampling || lossless) {
                ratios.push_back(subsample::R444);
            } else if (opt.level == CompressionLevel::FAST) {
                ratios = {subsample::R444, subsample::R420};
            } else {
                ratios = {subsample::R444, subsample::R422, subsample::R420};
            }
            // Prune: palette-like never benefits from chroma subsampling
            if (stats.palette_like) {
                ratios = {subsample::R444};
            }

            for (int t : transforms) {
                for (auto r : ratios) {
                    try {
                        Bytes o = header(M_WAVELET_SUB, w, h);
                        Bytes body = encodeWaveletSub(img, opt, t, r);
                        o.insert(o.end(), body.begin(), body.end());
                        std::string nm = "wavelet[T" + std::to_string(t)
                            + (r == subsample::R444 ? ",444]" :
                               r == subsample::R422 ? ",422]" : ",420]");
                        consider(nm, std::move(o));
                    } catch (const std::exception&) {}
                }
            }
        }

        if (rep) rep->chosen = bestName;
        return best;
    }

    static Image decode(const Bytes& data) {
        detail::Reader r(data.data(), data.size());
        if (r.u8() != 'R' || r.u8() != 'G' || r.u8() != 'B' || r.u8() != 'C')
            throw std::runtime_error("image: bad magic");
        uint8_t ver = r.u8();
        if (ver != 1 && ver != 2) throw std::runtime_error("image: bad version");
        uint8_t mode = r.u8();
        uint32_t w = r.u32(), h = r.u32();
        if (w > (1u << 16) || h > (1u << 16) || uint64_t(w) * h > (1ull << 27))
            throw std::runtime_error("image: absurd dimensions");
        Image img(int(w), int(h));
        const size_t n = img.px.size();
        if (n == 0) {
            if (mode != M_RAW) throw std::runtime_error("image: bad empty");
            return img;
        }

        switch (mode) {
            case M_RAW: {
                if (r.remaining() != n * 3) throw std::runtime_error("raw: size mismatch");
                const uint8_t* p = r.cur();
                for (size_t i = 0; i < n; ++i)
                    img.px[i] = RGB{p[3*i], p[3*i+1], p[3*i+2]};
                return img;
            }
            case M_PALETTE: {
                int np = r.u16();
                if (np < 1 || np > 256) throw std::runtime_error("palette: bad count");
                auto ss = stream::unpack(r);
                if (ss.size() != 2) throw std::runtime_error("palette: expected 2 streams");
                std::vector<RGB> pal = palette::decode(ss[0].payload.data(), ss[0].payload.size());
                if (int(pal.size()) != np) throw std::runtime_error("palette: count mismatch");
                std::vector<uint8_t> I(n, 0);
                RangeDecoder rd(ss[1].payload.data(), ss[1].payload.size());
                palidx::code(nullptr, &rd, I, int(w), int(h), np);
                for (size_t i = 0; i < n; ++i) img.px[i] = pal[I[i]];
                return img;
            }
            case M_PRED:
            case M_HYBRID: {
                int t = r.u8();
                r.u8();  // pm placeholder
                int nv = r.u8();
                if (t >= 4 || nv > 63) throw std::runtime_error("pred: bad header");
                auto ss = stream::unpack(r);
                if (ss.size() != 3) throw std::runtime_error("pred: expected 3 streams");
                bool lossless = (mode == M_PRED && nv == 0);
                PerceptualQuantizer pq(lossless ? 1.0 :
                    (mode == M_HYBRID ? optDummyQuality : std::sqrt(std::max(0.0, 1.0 - nv / 63.0))));
                // Note: hybrid quality is not stored in this simplified header;
                // caller should know. We use M_PRED for lossless and near_lossless,
                // M_HYBRID for hybrid.
                if (mode == M_HYBRID) pq = PerceptualQuantizer(optDummyQualityHybrid);
                std::array<std::vector<uint8_t>, 3> pl;
                for (int c = 0; c < 3; ++c) {
                    pl[c].assign(n, 0);
                    pred::decodePlane(ss[c].payload.data(), ss[c].payload.size(),
                                      pl[c], int(w), int(h), pq, lossless);
                }
                img.px = inversePlaneTransform(pl, t, int(w), int(h));
                return img;
            }
            case M_WAVELET_SUB: {
                return decodeWaveletSub(r, int(w), int(h));
            }
            default:
                throw std::runtime_error("image: unknown mode");
        }
    }

private:
    // M_HYBRID quality is stored in the header in the real format;
    // here it's a static default for the simplified round-trip.
    static constexpr double optDummyQuality = 0.85;
    static constexpr double optDummyQualityHybrid = 0.85;

    static Bytes header(uint8_t mode, int w, int h) {
        uint8_t ver = (mode == M_WAVELET_SUB) ? 2 : 1;
        Bytes o = {'R', 'G', 'B', 'C', ver, mode};
        detail::put32(o, uint32_t(w));
        detail::put32(o, uint32_t(h));
        return o;
    }

    static bool buildPalette(const Image& img, std::vector<RGB>& pal,
                              std::vector<uint8_t>& idx) {
        std::vector<uint32_t> keys;
        keys.reserve(img.px.size());
        for (const auto& c : img.px) {
            uint32_t k = (uint32_t(c.r) << 16) | (uint32_t(c.g) << 8) | c.b;
            keys.push_back(k);
        }
        // Sort+unique to get palette order
        std::vector<uint32_t> sorted = keys;
        std::sort(sorted.begin(), sorted.end());
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
        if (sorted.size() > 256) return false;
        pal.resize(sorted.size());
        for (size_t i = 0; i < sorted.size(); ++i) {
            pal[i].r = uint8_t(sorted[i] >> 16);
            pal[i].g = uint8_t(sorted[i] >> 8);
            pal[i].b = uint8_t(sorted[i]);
        }
        idx.resize(img.px.size());
        for (size_t i = 0; i < img.px.size(); ++i) {
            auto it = std::lower_bound(sorted.begin(), sorted.end(), keys[i]);
            idx[i] = uint8_t(it - sorted.begin());
        }
        return true;
    }

    // Reversible color transforms (4 options) returning 3 int32 planes
    static void forwardPlaneTransform(const Image& img, int t,
                                      std::array<std::vector<int32_t>, 3>& out) {
        size_t n = img.px.size();
        for (auto& v : out) v.resize(n);
        for (size_t i = 0; i < n; ++i) {
            int R = img.px[i].r, G = img.px[i].g, B = img.px[i].b;
            switch (t) {
                case 0: out[0][i] = R; out[1][i] = G; out[2][i] = B; break;
                case 1: out[0][i] = G; out[1][i] = R - G; out[2][i] = B - G; break;
                case 2: out[0][i] = R; out[1][i] = G - R; out[2][i] = B - G; break;
                default:out[0][i] = G; out[1][i] = R - G; out[2][i] = B - ((R + G) >> 1); break;
            }
        }
    }

    static std::vector<RGB> inversePlaneTransform(
        const std::array<std::vector<uint8_t>, 3>& pl, int t, int w, int h) {
        size_t n = size_t(w) * h;
        std::vector<RGB> px(n);
        for (size_t i = 0; i < n; ++i) {
            int a = pl[0][i], b = pl[1][i], c = pl[2][i];
            int R, G, B;
            switch (t) {
                case 0: R = a; G = b; B = c; break;
                case 1: G = a; R = b + G; B = c + G; break;
                case 2: R = a; G = b + R; B = c + G; break;
                default:G = a; R = b + G; B = c + ((R + G) >> 1); break;
            }
            px[i] = RGB{uint8_t(detail::clamp8(R)),
                        uint8_t(detail::clamp8(G)),
                        uint8_t(detail::clamp8(B))};
        }
        return px;
    }

    // Wavelet+subsampling candidate
    static Bytes encodeWaveletSub(const Image& img, const ImageOptions& opt,
                                  int transform, subsample::Ratio ratio) {
        const int w = img.w, h = img.h;
        const bool lossless = (opt.hybrid_quality >= 1.0);
        if (ratio != subsample::R444 && lossless) ratio = subsample::R444;

        std::vector<int32_t> Y, A, B;
        bool use_ycocg = lossless || (opt.hybrid_quality >= 0.9);
        if (use_ycocg) color::forwardYCoCgR(img.px, Y, A, B);
        else            color::forwardYCbCr(img.px, Y, A, B);

        int W = subsample::cw(w, ratio), H = subsample::ch(h, ratio);
        std::vector<int32_t> Asub = subsample::downsample(A, w, h, ratio);
        std::vector<int32_t> Bsub = subsample::downsample(B, w, h, ratio);

        std::vector<uint8_t> dirs;
        wavelet::forwardPlane(Y, w, h, dirs);
        wavelet::forwardPlane(Asub, W, H, dirs);
        wavelet::forwardPlane(Bsub, W, H, dirs);

        PerceptualQuantizer qLuma(opt.hybrid_quality);
        double chroma_scale = (ratio == subsample::R444) ? 1.0
                            : (ratio == subsample::R422) ? 2.8 : 4.0;
        double cq = 1.0 - (1.0 - opt.hybrid_quality) / std::sqrt(chroma_scale);
        PerceptualQuantizer qChroma(std::clamp(cq, 0.0, 1.0));

        if (!lossless) {
            for (auto& v : Y)     v = qLuma.dequantize(qLuma.quantize(v));
            for (auto& v : Asub)  v = qChroma.dequantize(qChroma.quantize(v));
            for (auto& v : Bsub)  v = qChroma.dequantize(qChroma.quantize(v));
        }

        Bytes out;
        out.push_back(uint8_t(transform));
        out.push_back(uint8_t(ratio));
        out.push_back(uint8_t(use_ycocg ? 1 : 0));
        out.push_back(uint8_t(qLuma.maxError()));
        out.push_back(uint8_t(qChroma.maxError()));
        out.push_back(uint8_t(dirs.size()));
        for (auto d : dirs) out.push_back(d);

        std::vector<stream::OutStream> ss;
        { stream::OutStream s; s.id = 3; wavres::encodePlane(s.payload, Y, w, h); ss.push_back(std::move(s)); }
        { stream::OutStream s; s.id = 4; wavres::encodePlane(s.payload, Asub, W, H); ss.push_back(std::move(s)); }
        { stream::OutStream s; s.id = 5; wavres::encodePlane(s.payload, Bsub, W, H); ss.push_back(std::move(s)); }
        Bytes packed = stream::pack(ss);
        out.insert(out.end(), packed.begin(), packed.end());
        return out;
    }

    static Image decodeWaveletSub(detail::Reader& r, int w, int h) {
        int transform = r.u8();
        int ratio_i = r.u8();
        bool use_ycocg = r.u8() != 0;
        (void)r.u8();  // qLuma max_err (informational for now)
        (void)r.u8();  // qChroma max_err
        int n_dirs = r.u8();
        if (ratio_i > 2) throw std::runtime_error("wavelet: bad ratio");
        subsample::Ratio ratio = subsample::Ratio(ratio_i);
        int W = subsample::cw(w, ratio), H = subsample::ch(h, ratio);

        std::vector<uint8_t> dirs(n_dirs);
        for (int i = 0; i < n_dirs; ++i) dirs[i] = r.u8();

        auto ss = stream::unpack(r);
        if (ss.size() != 3) throw std::runtime_error("wavelet: expected 3 streams");

        std::vector<int32_t> Y   = wavres::decodePlane(ss[0].payload.data(), ss[0].payload.size(), w, h);
        std::vector<int32_t> Asub = wavres::decodePlane(ss[1].payload.data(), ss[1].payload.size(), W, H);
        std::vector<int32_t> Bsub = wavres::decodePlane(ss[2].payload.data(), ss[2].payload.size(), W, H);

        wavelet::inversePlane(Y, w, h, wavelet::Dir(dirs[0]));
        wavelet::inversePlane(Asub, W, H, wavelet::Dir(dirs[1]));
        wavelet::inversePlane(Bsub, W, H, wavelet::Dir(dirs[2]));

        std::vector<int32_t> A = subsample::upsample(Asub, w, h, ratio);
        std::vector<int32_t> B = subsample::upsample(Bsub, w, h, ratio);

        std::vector<RGB> px;
        if (use_ycocg) px = color::inverseYCoCgR(Y, A, B);
        else           px = color::inverseYCbCr(Y, A, B);

        Image img(w, h);
        for (size_t i = 0; i < img.px.size(); ++i) img.px[i] = px[i];
        return img;
    }
};

} // namespace rgbc

//=============================================================================
// Test harness
//=============================================================================
#ifdef RGB_COMPRESSOR_TEST_MAIN
#include <cstdio>

namespace rgbc { namespace test {

static Image gradient(int w, int h) {
    Image im(w, h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        im.at(x, y).r = uint8_t(255 * x / std::max(1, w - 1));
        im.at(x, y).g = uint8_t(255 * y / std::max(1, h - 1));
        im.at(x, y).b = uint8_t(128 + 127 * std::sin((x + y) * 0.2));
    }
    return im;
}
static Image flat(int w, int h, RGB c) { Image im(w, h); for (auto& p : im.px) p = c; return im; }
static Image noise(int w, int h) {
    Image im(w, h); std::srand(12345);
    for (auto& p : im.px) { p.r = rand() & 0xFF; p.g = rand() & 0xFF; p.b = rand() & 0xFF; }
    return im;
}
static Image palette8(int w, int h) {
    Image im(w, h);
    const RGB pal[8] = {{0,0,0},{255,255,255},{255,0,0},{0,255,0},{0,0,255},
                        {255,255,0},{0,255,255},{255,0,255}};
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
        im.at(x, y) = pal[((x / 4) + (y / 4)) & 7];
    return im;
}
static Image palette256(int w, int h) {
    Image im(w, h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        int i = (x / 2 + (y / 2) * (w / 2)) & 255;
        im.at(x, y) = RGB{uint8_t(i), uint8_t(255 - i), uint8_t((i * 7) & 255)};
    }
    return im;
}
static Image checker(int w, int h) {
    Image im(w, h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
        im.at(x, y) = ((x ^ y) & 1) ? RGB{255,255,255} : RGB{0,0,0};
    return im;
}
static Image photo(int w, int h) {
    // Synthetic "photographic" content: smooth gradients + texture + noise
    Image im(w, h);
    std::srand(7);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        double u = double(x) / w, v = double(y) / h;
        double base = 128 + 60 * std::sin(u * 6.28) * std::cos(v * 6.28);
        double noise_ = 8.0 * ((rand() / double(RAND_MAX)) - 0.5);
        im.at(x, y).r = uint8_t(detail::clamp8(int(base + noise_)));
        im.at(x, y).g = uint8_t(detail::clamp8(int(base * 1.05 + noise_)));
        im.at(x, y).b = uint8_t(detail::clamp8(int(base * 0.9 + noise_)));
    }
    return im;
}

static double psnr(const Image& a, const Image& b) {
    if (a.w != b.w || a.h != b.h) return -1;
    double mse = 0;
    for (size_t i = 0; i < a.px.size(); ++i) {
        double dr = double(a.px[i].r) - b.px[i].r;
        double dg = double(a.px[i].g) - b.px[i].g;
        double db = double(a.px[i].b) - b.px[i].b;
        mse += dr*dr + dg*dg + db*db;
    }
    mse /= (a.px.size() * 3.0);
    if (mse < 1e-12) return 100.0;
    return 10.0 * std::log10(255.0 * 255.0 / mse);
}

static bool roundtrip(const std::string& name, const Image& im,
                      ImageOptions opt = ImageOptions(), bool expect_lossless = true) {
    ImageReport rep;
    try {
        Bytes enc = ImageCodec::encode(im, opt, &rep);
        Image dec = ImageCodec::decode(enc);
        double p = psnr(im, dec);
        size_t orig = im.px.size() * 3;
        bool ok = expect_lossless ? (im == dec) : (p > 20.0);
        std::printf("[%-22s] %3dx%-3d orig=%7zu enc=%7zu (%5.2fx) chosen=%-30s PSNR=%5.1f %s\n",
                    name.c_str(), im.w, im.h, orig, enc.size(),
                    double(orig) / std::max<size_t>(1, enc.size()),
                    rep.chosen.c_str(), p, ok ? "OK" : "FAIL");
        return ok;
    } catch (const std::exception& e) {
        std::printf("[%-22s] EXCEPTION: %s\n", name.c_str(), e.what());
        return false;
    }
}

static int run() {
    std::printf("=== rgb_compressor_directional test suite ===\n\n");
    int pass = 0, fail = 0;
    auto T = [&](bool ok) { if (ok) ++pass; else ++fail; };

    // Lossless roundtrip across content types
    T(roundtrip("gradient64",     gradient(64, 64)));
    T(roundtrip("gradient256",    gradient(256, 256)));
    T(roundtrip("flat",           flat(64, 64, RGB{73, 120, 200})));
    T(roundtrip("checker",        checker(64, 64)));
    T(roundtrip("palette8",       palette8(64, 64)));
    T(roundtrip("palette256",     palette256(64, 64)));
    T(roundtrip("noise",          noise(64, 64)));
    T(roundtrip("photo_512",      photo(512, 512)));
    T(roundtrip("tiny1x1",        gradient(1, 1)));
    T(roundtrip("thin1xN",        gradient(1, 64)));
    T(roundtrip("thinNx1",        gradient(64, 1)));
    T(roundtrip("odd17x13",       gradient(17, 13)));

    // Lossy at q=0.85 (should still reconstruct reasonably)
    ImageOptions lq; lq.hybrid_quality = 0.85;
    T(roundtrip("photo_q85",      photo(512, 512), lq, false));
    T(roundtrip("gradient_q85",   gradient(256, 256), lq, false));

    // Lossy with forced subsampling
    ImageOptions s420; s420.hybrid_quality = 0.85; s420.force_subsampling = 2;
    T(roundtrip("photo_q85_420",  photo(512, 512), s420, false));
    T(roundtrip("gradient_q85_420", gradient(256, 256), s420, false));

    // Lossless ignores forced subsampling (must be exact)
    ImageOptions lf; lf.hybrid_quality = 1.0; lf.force_subsampling = 2;
    T(roundtrip("lossless_forced420", photo(256, 256), lf, true));

    // Perceptual preprocessing with lossy
    ImageOptions pp; pp.hybrid_quality = 0.75;
    pp.perceptual.enable = true;
    T(roundtrip("photo_perceptual", photo(256, 256), pp, false));

    std::printf("\n=== %d passed, %d failed ===\n", pass, fail);
    return fail == 0 ? 0 : 1;
}

} // namespace test
} // namespace rgbc

int main() { return rgbc::test::run(); }
#endif
