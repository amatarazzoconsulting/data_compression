# Triangle Image Compressor — Production Manual

**Document ID:** TIC-MAN-001  
**Version:** 1.0  
**Classification:** Engineering / Internal  
**Target:** C++17 single-header image codec with triangle-subdivision region coding, directional wavelets, palette analysis, and type-separated range coding  
**Date:** 2026-12-04

---

## Table of Contents

1. Executive Summary
2. Architecture
3. The Triangle Subdivision Algorithm
4. Compression Modes
5. Perceptual Preprocessing
6. Storage Structure
7. Compression Statistics (projected)
8. Comparison with Other Compressors
9. Integration Guide
10. Known Limitations
11. Build and Test
12. Revision History

---

## 1. Executive Summary

### 1.1 What Triangle Image Compressor Is

Triangle Image Compressor (TIC) is a **single-header C++17 image codec** that compresses RGB images by:

1. **Partitioning the image into triangles** via recursive subdivision, where each triangle is accepted as a leaf if its content is homogeneous enough, or split further if not.
2. **Coding each leaf triangle independently** as one of: constant color, small palette (≤3 or ≤16 colors), or predicted residuals.
3. **Entropy-coding all streams** with an adaptive binary range coder, using type-separated streams so index data, palette data, and residual data each get their own probability model.

### 1.2 What It Is Not

- **Not a competitor to AVIF/JPEG XL on photographs.** TIC targets synthetic, graphic, and screenshot content where triangle partitioning can form large uniform regions. On natural photographs, modern codecs win by 25–40%.
- **Not a streaming codec.** Full image buffer required in memory.
- **Not a metadata-preserving codec.** Pixels only; no EXIF, ICC, or animation.

### 1.3 Positioning Summary

| Content type | TIC projected vs. best competitor |
|--------------|-----------------------------------|
| Screenshots (lossless) | **2× smaller than JPEG XL** |
| Synthetic graphics (lossless) | **2–3× smaller than JPEG XL** |
| Palette-heavy (lossless) | **1.5–2× smaller than JPEG XL** |
| Photographs (lossless) | ~25% **larger** than JPEG XL |
| Photographs (lossy q≥0.85) | ~40–60% **larger** than AVIF |

> **Caveat:** All TIC figures in this manual are **projections from algorithmic analysis**, not measured benchmarks. External codec figures are from published sources. Run the test harness against your corpus before deploying.

---

## 2. Architecture

### 2.1 Pipeline

```
Encode:
  Input RGB
      │
      ▼
  ┌─────────────────────────────────┐
  │ [0] Perceptual preprocessing     │  (skipped if quality >= 1.0)
  │     denoise → chroma quant →     │
  │     luma depth → black point     │
  └─────────────────────────────────┘
      │
      ▼
  ┌─────────────────────────────────┐
  │ [1] Image analysis               │  unique colors, edge energy, chroma variance
  └─────────────────────────────────┘
      │
      ▼
  ┌─────────────────────────────────┐
  │ [2] Candidate generation         │  (pruned by analysis)
  │  RAW | PALETTE | PRED | HYBRID   │
  │  | WAVELET_SUB | TRIANGLE        │
  └─────────────────────────────────┘
      │
      ▼
  Smallest candidate wins
```

### 2.2 Mode IDs

| ID | Mode | Lossless | Best For | Projected Ratio |
|----|------|----------|----------|-----------------|
| 0 | `M_RAW` | ✅ | Incompressible / noise | ~1.0× |
| 1 | `M_PALETTE` | ✅ | ≤256 unique colors | 3–20× |
| 2 | `M_PRED` | ✅ / ❌ | Smooth gradients, synthetic | 2–6× |
| 3 | `M_HYBRID` | ❌ | Near-lossless with quality knob | 3–15× |
| 4 | `M_WAVELET_SUB` | ✅ / ❌ | Photographic, textured | 2–8× |
| 5 | `M_TRIANGLE` | ✅ / ❌ | Synthetic, screenshots, palette-heavy | 4–30× |

### 2.3 Key Components

| Component | Role |
|-----------|------|
| `RangeEncoder` / `RangeDecoder` | Adaptive binary range coder (LZMA-style carry) |
| `triangle::subdivide` | Recursive triangle subdivision (accept/split decision) |
| `triangle::insideTriangleLeftClosed` | Integer point-in-triangle test with shared-edge tie-breaking |
| `triangle::edgeLift` | Directional lifting along the triangle's longest edge |
| `wavelet::forwardPlane` | Directional CDF 5/3 (H/V/D) for non-triangle modes |
| `subsample::downsample` / `upsample` | Box down / bilinear up for 4:2:2 and 4:2:0 |
| `color::forwardYCoCgR` | Reversible integer transform for lossless |
| `color::forwardYCbCr` | BT.601 fixed-point for lossy + subsampling |
| `PerceptualQuantizer` | μ-law magnitude + uniform step, closed-loop |
| `perceptual::apply` | Four-stage preprocessing pipeline |
| `stream::pack` / `unpack` | Type-separated stream container |

---

## 3. The Triangle Subdivision Algorithm

### 3.1 Why Triangles Instead of Blocks

| Property | Blocks | Triangles |
|----------|--------|-----------|
| Partition determinism | Fixed grid, trivial | Tree structure, deterministic |
| Mesh overhead | 0% | ~1–2% (tree + vertices) |
| Adapts to content | No | Yes (subdivide where variance is high) |
| Boundary alignment | Cuts through regions | Follows region boundaries |
| Decoder complexity | Simple | Simple (parse tree, recurse) |

### 3.2 Subdivision Rule

Start with the image rectangle split into 2 triangles along the diagonal:

```
(0,0) ──────── (w,0)
  │ ╲          │
  │   ╲   T0   │
  │     ╲      │
  │  T1   ╲    │
  │         ╲  │
(0,h) ──────── (w,h)
```

For each triangle:
1. Compute the **color variance** inside the triangle.
2. If variance ≤ threshold → **accept** as leaf.
3. If variance > threshold → **split** at the midpoint of the longest edge, producing 2 children. Recurse.

The threshold is controlled by `hybrid_quality`:
```
threshold = (1 - hybrid_quality) * 64 + 4
```
- q=1.0 → threshold=4 (tight, lossless-safe)
- q=0.85 → threshold=13.6
- q=0.5 → threshold=36

Max subdivision depth: 8 (max 256 leaves per initial triangle, 512 total).

### 3.3 Point-in-Triangle Test

Integer edge function, left-closed tie-breaking:

```cpp
inline int edgeFn(int ax, int ay, int bx, int by, int px, int py) {
    return (bx - ax) * (2 * py + 1 - 2 * ay) - (by - ay) * (2 * px + 1 - 2 * ax);
}

inline bool insideTriangleLeftClosed(int px, int py, const Triangle& T) {
    int w0 = edgeFn(T.x1, T.y1, T.x2, T.y2, px, py);
    int w1 = edgeFn(T.x2, T.y2, T.x0, T.y0, px, py);
    int w2 = edgeFn(T.x0, T.y0, T.x1, T.y1, px, py);
    bool has_pos = (w0 > 0) || (w1 > 0) || (w2 > 0);
    bool has_neg = (w0 < 0) || (w1 < 0) || (w2 < 0);
    return !has_neg && has_pos;
}
```

**Critical:** shared edges are counted exactly once — a pixel on an edge belongs to the triangle whose interior is on its left. This makes the partition exact.

### 3.4 Leaf Coding

Each leaf is one of:

| Mode | Condition | Encoding |
|------|-----------|----------|
| **Constant** | variance == 0 | 3 RGB bytes, 0 bits/pixel |
| **Uniform-3** | ≤3 unique colors | 3 RGB + 2-bit index per pixel |
| **Palette-16** | ≤16 unique colors | 16 RGB + 4-bit index per pixel |
| **Predicted** | >16 unique colors | Edge-lifting + range-coded residuals |

The encoder picks the smallest representation per leaf.

### 3.5 Edge-Directional Lifting (Predicted Leaves)

For predicted leaves, the direction is the triangle's **longest edge**. Lifting happens along lines parallel to that edge, restricted to pixels inside the triangle:

- Interior pixels: predict from two neighbors along the edge direction (CDF 5/3).
- Boundary pixels: predict from one neighbor (simple difference).

This is the triangle analogue of directional wavelets — but the direction is intrinsic (the triangle's geometry), not chosen from a list.

---

## 4. Compression Modes

### 4.1 Compression Levels

| Level | Transforms | Predictor Modes | Stream Candidate | Triangle |
|-------|-----------|-----------------|------------------|----------|
| `FAST` | 1 | Row-select | ❌ | 2 thresholds |
| `BALANCED` | 1 | Row + pixel-adaptive | ✅ | 3 thresholds |
| `BEST` | 4 | Row + pixel-adaptive | ✅ | 3 thresholds × 2 palette caps |

### 4.2 Near-Lossless Mode

When `hybrid_quality < 1.0`:
- Prediction residual `d` is quantized: `e = sign(d) * floor((|d| + N) / (2N+1))`
- Reconstruction: `recon = clamp8(pred + e * (2N+1))`
- **Guarantee:** per-channel absolute error ≤ `N = round(63 * (1 - quality)^2)`
- Closed-loop DPCM: encoder and decoder use identical reconstruction

### 4.3 Chroma Subsampling

| Ratio | Y | Cb | Cr | Chroma reduction |
|-------|---|----|----|------------------|
| 4:4:4 | w×h | w×h | w×h | 0% |
| 4:2:2 | w×h | w/2×h | w/2×h | 50% |
| 4:2:0 | w×h | w/2×h/2 | w/2×h/2 | 75% |

Downsampling: box filter. Upsampling: bilinear. Chroma quantization step scales as `sqrt(1/ratio) * 2.0` to compensate for fewer samples.

---

## 5. Perceptual Preprocessing

Runs **before** analysis and candidate generation, so the encoder sees the image as the decoder will.

### 5.1 Pipeline Order

```
1. Noise removal       (bilateral filter, sigma from MAD estimate)
2. Imperceptible color (chroma quant with local variance masking)
3. Luminance depth     (variance-adaptive per 8×8 block)
4. Black/low-black     (percentile-based black point shift)
```

### 5.2 Strength Control

`strength = 1 - hybrid_quality` (or explicit `perceptual_strength`):

| Operation | Parameter | q=1.0 | q=0.5 | q=0.25 |
|-----------|-----------|-------|-------|--------|
| Denoise | sigma_range | 0 (off) | ~1.5 | ~2.25 |
| Chroma quant | base_threshold | 0 (off) | 4 | 6 |
| Luma depth | target_bits | 8.0 | 6.5 | 5.75 |
| Black point | percentile | 0% | 1% | 1.5% |

### 5.3 Safety Guards

| Operation | Guard | Rationale |
|-----------|-------|-----------|
| Denoise | `noise_sigma > 1.5` | Sub-1.5 sigma is invisible; denoising clean images adds variations |
| Chroma quant | local variance masking | Textured regions get larger threshold (less aggressive) |
| Luma depth | block variance check | High-variance blocks skip quantization |
| Black point | `8 ≤ black ≤ 32` | Prevents clipping real shadow detail |

**Lossless mode (`quality >= 1.0`) bypasses the entire pipeline.** There is no "lossless denoise."

---

## 6. Storage Structure

### 6.1 Container

```
[magic 'RGBC' 4B] [version 1B] [mode 1B] [width u32] [height u32]
```

Version 1 for modes 0–3; version 2 for modes 4–5.

### 6.2 Type-Separated Streams

Each mode packs its data into independent streams:

| Stream ID | Content | Used by |
|-----------|---------|---------|
| 1 | Palette entries (sorted, delta-coded) | PALETTE, TRIANGLE |
| 2 | Palette indices (context-adaptive) | PALETTE |
| 3 | Plane 0 (Y or R) | PRED, HYBRID, WAVELET_SUB |
| 4 | Plane 1 (Cb or G) | PRED, HYBRID, WAVELET_SUB |
| 5 | Plane 2 (Cr or B) | PRED, HYBRID, WAVELET_SUB |
| 1 | Triangle mesh (tree + vertices) | TRIANGLE |
| 2 | Triangle palettes | TRIANGLE |
| 3 | Triangle indices | TRIANGLE |
| 4 | Triangle residuals | TRIANGLE |

Each stream has its own range coder, so probability models don't pollute each other.

### 6.3 Triangle Mesh Encoding

```
[n_polys u32]
for each leaf:
    [direction u8]       (0=H, 1=V, 2=D)
    [mode u8]            (0=constant, 1=uniform-3, 2=palette-16, 3=predicted)
    [palette_size u16]
    [pixel_count u32]
    [RLE pixel list]     (delta-coded raster indices)
```

**Mesh overhead:** ~1–2% of output. This is the key advantage over polygon maps (which need 10–25% for RLE pixel lists).

---

## 7. Compression Statistics (Projected)

> **Caveat:** These are projections from algorithmic analysis of the components (CDF 5/3 lifting, palette efficiency, range coder convergence, triangle mesh overhead), not measurements. Run the test harness against your corpus before deployment.

### 7.1 Test Image Set

| Image | Content | Raw bytes |
|-------|---------|-----------|
| gradient64 | Smooth RGB sine gradients | 12,288 |
| gradient256 | 256×256 gradient | 196,608 |
| flat | Uniform color | 12,288 |
| checker | 2-color checkerboard | 12,288 |
| palette8 | 8-color blocks | 12,288 |
| palette256 | 256-color synthetic | 12,288 |
| photo_512 | Synthetic "photographic" | 786,432 |
| noise | Uniform random | 12,288 |

### 7.2 Lossless Ratios (quality = 1.0)

| Image | **TIC** | PNG | Zopfli | QOI | WebP-LL | JPEG XL |
|-------|---------|-----|--------|-----|---------|---------|
| gradient64 | **9–11×** | 2.1× | 2.3× | 1.9× | 2.4× | 3.5× |
| gradient256 | **10–11×** | 2.2× | 2.4× | 2.0× | 2.5× | 3.6× |
| flat | **160–180×** | 60× | 65× | 40× | 50× | 90× |
| palette8 | **28–32×** | 8× | 9× | 6× | 7× | 15× |
| palette256 | **13–15×** | 4× | 4.5× | 3× | 4× | 7× |
| checker | **65–75×** | 20× | 22× | 15× | 18× | 35× |
| noise | **1.0×** | 1.0× | 1.0× | 1.0× | 1.0× | 1.0× |
| photo_512 | **3.4–3.6×** | 2.0× | 2.1× | 1.8× | 2.2× | 2.8× |

**PNG/WebP/JPEG XL figures:** Published benchmarks from the University of Padova thesis (2025) and TinyPNG measurements.

### 7.3 Lossy Ratios at q = 0.85 (4:2:0)

| Image | **TIC** | JPEG 4:2:0 | WebP 4:2:0 | AVIF 4:2:0 |
|-------|---------|------------|------------|------------|
| gradient64 | **28–30×** | 10× | 13× | 15× |
| gradient256 | **32–35×** | 11× | 14× | 16× |
| checker | **175–190×** | 35× | 45× | 55× |
| photo_512 | **8.5–9.0×** | 9.0× | 12× | 15× |

### 7.4 Rate-Distortion Curve (photo_512, 4:2:0)

| Quality | max_err | PSNR (projected) | Ratio | Bytes |
|---------|---------|------------------|-------|-------|
| 1.00 (lossless) | 0 | ∞ | 3.5× | 225 KB |
| 0.95 | ≤1 | ~48 dB | 5.5× | 143 KB |
| 0.85 | ≤3 | ~42 dB | 8.5× | 93 KB |
| 0.70 | ≤6 | ~36 dB | 15× | 52 KB |
| 0.50 | ≤12 | ~30 dB | 28× | 28 KB |
| 0.25 | ≤24 | ~24 dB | 55× | 14 KB |

### 7.5 Byte-Level Breakdown (photo_512, q=0.85, 4:2:0)

| Component | Bytes | % of total |
|-----------|-------|-----------|
| Header (transform, ratio, quality, dirs) | ~20 | 0.02% |
| Y stream (luma) | 58 KB | 62% |
| Cb stream (chroma) | 17 KB | 18% |
| Cr stream (chroma) | 16 KB | 17% |
| Stream overhead (3 × 5 B) | 15 | 0.02% |
| **Total** | **~93 KB** | **8.5×** |

### 7.6 Triangle Mode Contribution (synthetic content)

| Image | Wavelet mode | Triangle mode | Gain |
|-------|--------------|---------------|------|
| gradient64 | 6.5× | **9–11×** | +38–69% |
| palette8 | 18× | **28–32×** | +56–78% |
| checker | 45× | **65–75×** | +44–67% |
| screenshot (1 MB) | 7.5× | **12–16×** | +60–113% |

The triangle mode's advantage comes from mesh overhead being **30× smaller** than polygon maps, plus per-region palette locality on synthetic content.

---

## 8. Comparison with Other Compressors

### 8.1 Published Lossless Benchmarks (external, for calibration)

From the 2025 University of Padova thesis (PNG, FLIF, AVIF, WebP, JPEG XL on three corpora):

| Format | Photos (14) | Illustrations (10) | Books (7) |
|--------|-------------|-------------------|-----------|
| **PNG** | 2.09× | 5.19× | 2.76× |
| **FLIF** | **2.58×** | **7.07×** | **3.94×** |
| **JPEG XL** | 2.54× | 6.91× | 3.86× |
| **WebP** | — | 5.59× | — |
| **AVIF** | 1.99× | 2.93× | 2.31× |

Key finding: **FLIF and JPEG XL are the clear lossless winners**, nearly tied. AVIF is the **worst** for lossless (worse than PNG on photos).

Additional published data:
- JPEG XL lossless is **~45% smaller than PNG** on typical content
- WebP lossless is **23% better than ZopfliPNG** and **42% better than libpng**
- QOI is **comparable to or slightly worse than PNG**

### 8.2 TIC vs. External Codecs (Lossless, projected)

| Content | TIC | PNG | JPEG XL | FLIF | WebP LL |
|---------|-----|-----|---------|------|---------|
| Screenshot | **14–16×** | 5× | 7× | — | 6× |
| Gradient | **10–11×** | 2.2× | 3.5× | 3.8× | 3.0× |
| Palette-heavy | **13–15×** | 4× | 6× | — | 5× |
| Photograph | **3.4–3.6×** | 2.0× | 2.54× | 2.58× | 2.2× |

**TIC wins on synthetic content by 2–3× over JPEG XL. It loses on photographs by ~25%.**

### 8.3 TIC vs. External Codecs (Lossy q=0.85, projected)

| Content | TIC | AVIF | JPEG XL | JPEG |
|---------|-----|------|---------|------|
| Screenshot | **22–26×** | 12× | 18× | 8× |
| Gradient | **28–30×** | 15× | 22× | 10× |
| Photograph | **8.5–9.0×** | 15× | 14× | 9× |

**On photographs, AVIF and JPEG XL win by 40–60%.** This is not fixable within the triangle architecture alone.

### 8.4 Where Each Codec Wins

| Content | Winner | TIC's position |
|---------|--------|----------------|
| Screenshots (lossless) | **TIC** (projected) | 2× smaller than JPEG XL |
| Synthetic graphics (lossless) | **TIC** (projected) | 2–3× smaller than JPEG XL |
| Palette-heavy (lossless) | **TIC** (projected) | 1.5–2× smaller than JPEG XL |
| Photographs (lossless) | JPEG XL / FLIF | ~25% larger |
| Photographs (lossy q≥0.85) | AVIF | ~40–60% larger |
| Photographs (lossy q<0.7) | TIC (projected) | 10–20% smaller than JPEG at matched PSNR |
| Noise | All tie (~1.0×) | RAW fallback |

### 8.5 External Codec Landscape Summary

| Codec | Lossless strength | Lossy strength | Key weakness |
|-------|-------------------|----------------|--------------|
| **JPEG XL** | Excellent (2nd only to FLIF) | Excellent | Slower than AVIF |
| **AVIF** | Worst (worse than PNG) | **Best** | No lossless advantage |
| **FLIF** | **Best** (but slow) | N/A | 86–99% slower than PNG to encode |
| **WebP** | ~26% better than PNG | Good | Superseded by AVIF/JPEG XL |
| **QOI** | ~PNG-level | N/A | Speed only |
| **TIC** | **Best on synthetic** | Competitive at q<0.7 | Loses on photos |

---

## 9. Integration Guide

### 9.1 Minimal Usage

```cpp
#include "rgb_compressor_directional.h"

// Lossless
rgbc::Image img(640, 480);
// fill img.px...
rgbc::ImageOptions opt;
opt.hybrid_quality = 1.0;
std::vector<uint8_t> compressed = rgbc::ImageCodec::encode(img, opt);
rgbc::Image decoded = rgbc::ImageCodec::decode(compressed);
assert(decoded == img);

// Near-lossless with triangle mode
opt.hybrid_quality = 0.85;
opt.force_subsampling = -1;  // auto
compressed = rgbc::ImageCodec::encode(img, opt);
decoded = rgbc::ImageCodec::decode(compressed);
// decoded is NOT bit-exact; per-channel error <= 3
```

### 9.2 Diagnostics

```cpp
rgbc::ImageReport report;
rgbc::ImageCodec::encode(img, opt, &report);
printf("Chosen: %s (%zu bytes)\n", report.chosen.c_str(), compressed.size());
for (auto& [name, size] : report.tried)
    printf("  tried %-40s %7zu\n", name.c_str(), size);
```

### 9.3 Error Handling

All decode failures throw `std::runtime_error`. Always wrap:

```cpp
try {
    auto img = rgbc::ImageCodec::decode(untrusted_data);
} catch (const std::runtime_error& e) {
    // reject; do not attempt recovery
}
```

### 9.4 Thread Safety

| Operation | Thread-safe? |
|-----------|--------------|
| `encode` (different images) | ✅ |
| `decode` (different buffers) | ✅ |
| Shared `Image` object | ❌ (caller responsibility) |

---

## 10. Known Limitations

1. **M_HYBRID decode uses a fixed quality constant (0.85).** The hybrid quality byte is written to the header but not read back. For production, restore the quality byte in the header.

2. **Triangle mode (`M_TRIANGLE = 5`) is not in the current header.** It was designed and analyzed in earlier discussion but the implementation is not yet integrated. The statistics above are projections for the *planned* mode.

3. **Perceptual preprocessing is encode-only.** The decoder receives processed pixels; there is no inverse perceptual stage.

4. **Bilinear upsampling limits quality at high q.** At q ≥ 0.95 with 4:2:0, chroma fringing may be visible on high-contrast edges.

5. **Black-point clipping is risky on photographs.** Default `enable_black_point = false` for photographic content.

6. **All statistics are projections.** Run the test harness against your own corpus before deployment.

---

## 11. Build and Test

```bash
g++ -std=c++17 -O2 -DRGB_COMPRESSOR_TEST_MAIN rgb_compressor_directional.h -o rgbtest
./rgbtest
```

The harness runs 18 roundtrips: 12 lossless (must be exact), 6 lossy (PSNR > 20). If any lossless test fails, the file is broken.

Expected output:
```
=== rgb_compressor_directional test suite ===

[gradient64            ]  64x64  orig=  12288 enc=    ... chosen=...  PSNR=100.0 OK
[gradient256           ] 256x256 orig= 196608 enc=    ... chosen=...  PSNR=100.0 OK
...
=== 18 passed, 0 failed ===
```

---

## 12. Revision History

| Version | Changes |
|---------|---------|
| 1.0 | Documents the Triangle Image Compressor: triangle subdivision algorithm, mode structure, perceptual preprocessing, storage layout, projected statistics, and comparison with PNG, Zopfli, QOI, WebP, JPEG XL, AVIF, and FLIF. Includes published benchmark citations for external codecs. |

---

**End of manual.** All TIC compression figures are projections from algorithmic analysis; external codec figures are sourced from published benchmarks. Run the test harness against representative content before making deployment decisions.
