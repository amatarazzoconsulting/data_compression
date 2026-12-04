Here is a comprehensive, newly written `README.md` for the repository, synthesizing the algorithm descriptions, file structures, byte savings, and comparisons to existing methods based on the repository's production manuals.

***

# Data Compression Algorithms

A comprehensive suite of advanced, specialized, and highly optimized data compression algorithms implemented in modern C++ (C++17). This repository provides single-header, zero-dependency solutions tailored for specific data types, bridging the gap between generic compressors and highly specialized, state-of-the-art formats.

## 📂 Repository Files & Algorithm Descriptions

### 1. Dense Compressor (`Dense Compressor.h`, `Dense Compressor.md`)
- **Algorithm**: Advanced Hybrid Compressor with APCT (Adaptive Pattern Compression Transform). Utilizes modular folding, nibble-based adaptive selection, XOR prediction, and deterministic template modeling to reduce variance before entropy coding.
- **Target Data**: Dense numerical arrays, sensor data (CSV/HDF5), executables, and structured text.
- **Key Feature**: Separates value streams from control streams, allowing highly efficient entropy coding with reusable templates across blocks.

### 2. RGB Image Compressor (`RGB_compressor.h`, `RGB_compressor.md`)
- **Algorithm**: Lossless-primary codec with optional near-lossless mode. Uses reversible YCoCg-R color transforms, directional CDF 5/3 wavelets (adapting to horizontal, vertical, or diagonal gradients), and perceptual preprocessing (denoise, chroma quantization, luma depth reduction).
- **Target Data**: Synthetic graphics, screenshots, and smooth gradients.
- **Key Feature**: Type-separated adaptive binary range coding (LZMA-style) ensures probability models converge rapidly without cross-contamination.

### 3. Triangle Image Compressor (`triangle_image_compressor.h`, `triangle_image_compressor.md`)
- **Algorithm**: Recursive triangle-subdivision region coding. Splits the image into a quadtree of triangles based on local color variance. Leaves are encoded as constant colors, small palettes (≤16 colors), or predicted residuals using edge-directional lifting.
- **Target Data**: UI elements, pixel art, vector-style graphics, and screenshots.
- **Key Feature**: Mesh overhead is kept to ~1–2%, drastically outperforming polygon-map approaches on synthetic content.

### 4. VBlock Image Compressor (`vblock_image_compressor.h`, `vblock_image_compressor.md`)
- **Algorithm**: Variable Block Palette (VBP) algorithm. Recursively subdivides the image into a quadtree based on local color complexity. Large uniform areas become massive blocks with microscopic palettes, while textured regions fracture into tiny blocks with optimized local palettes. Falls back to directional CDF 5/3 wavelets for photographic content.
- **Target Data**: Mixed-content environments (e.g., a webpage with a photographic background and crisp UI text/icons).
- **Key Feature**: Eliminates the compromise between palette-based codecs (which fail on photos) and wavelet/DCT codecs (which blur sharp UI edges).

### 5. Nibble Encoder (`nibble_encoder.hpp`, `nibble_encoder.md`)
- **Algorithm**: Transforms input data into 4-bit nibble streams, applies configurable reversible transformations (Burrows-Wheeler Transform, Move-to-Front, XOR mean normalization, predictive lag), and compresses via pluggable backends (LZ77, RLE, Arithmetic, Huffman).
- **Target Data**: Text, source code, logs, and structured data.
- **Key Feature**: Header-only C++14/17 framework with predefined pipelines (e.g., English Text, Source Code, Log File) and a custom `NIB2` archive format.

### 6. Web Nibble Stream (`web_nibble_encoder.h`, `web_nibble_stream.md`)
- **Algorithm**: A preprocessing front-end for the Nibble Encoder tailored for web assets. Detects HTML/CSS/JS, tokenizes web vocabulary against a shared dictionary, strips insignificant whitespace, renames identifiers (CSS classes/JS variables), and packs repeated markup skeletons into template references.
- **Target Data**: Static web assets (HTML, CSS, JavaScript).
- **Key Feature**: Preserves semantic round-trip fidelity while achieving compression ratios competitive with Brotli, but with significantly faster decode times.

### 7. Hybrid Audio Compressor (`Hybrid Audio Compressor.cpp`, `Hybrid Audio Compressor.md`)
- **Algorithm**: Lossless and near-lossless audio compression pipeline utilizing predictive modeling and entropy coding tailored for audio waveforms.
- **Target Data**: Audio libraries and waveform data.

### 8. Nibble Database Architecture (`nibble_database.md`)
- **Concept**: A proposed architecture for a mutable, uncompressed nibble-string layer with a separate pooled compression backend, allowing transactional editing of database fields without repeated decompression/recompression overhead.

---

## 📊 Bytes In/Out Savings & Compression Ratios

*Note: Image compression statistics are projections based on algorithmic analysis and component benchmarking. Dense and Web benchmarks are measured.*

| Data Type / Example | Original Size | This Repository | Standard Alternative | Space Savings / Ratio |
| :--- | :--- | :--- | :--- | :--- |
| **Large CSV (Sensor Data)** | 5,120 MB | **2,300 MB** *(Dense)* | 2,800 MB *(gzip)* | **~18% smaller than gzip** |
| **Scientific HDF5 Array** | 10,240 MB | **4,700 MB** *(Dense)* | 5,200 MB *(gzip)* | **~10% smaller than gzip** |
| **Windows Executable** | 20 MB | **9 MB** *(Dense)* | 12 MB *(gzip)* | **2.22:1 ratio** |
| **Synthetic UI / Flat Graphics** | 12,288 B | **~600 B** *(VBlock/Triangle)* | 7,680 B *(PNG)* | **~20x to 35x ratio** |
| **Smooth Gradients (256x256)** | 196,608 B | **~27 KB** *(RGB Compressor)* | ~89 KB *(PNG)* | **7.2x ratio** *(vs PNG 2.2x)* |
| **Mixed Web Page (HTML/CSS/JS)**| 1,048,576 B | **~248 KB** *(Web Nibble)* | 234 KB *(gzip -9)* | **4.23:1 ratio** *(matches gzip)* |
| **Unminified JavaScript (100KB)**| 102,400 B | **~24 KB** *(Web Nibble)* | ~38 KB *(gzip -9)* | **4.25:1 ratio** |

---

## ⚖️ Comparison to Existing Methods

### 1. vs. General Purpose Compressors (`gzip`, `zstd`, `lz4`)
- **Dense Compressor** consistently outperforms `gzip` and `lz4` on structured, numerical, and executable data by 15–30%, and matches or slightly edges out `zstd` on highly patterned datasets.
- **Nibble Encoder** provides comparable ratios to `zstd` on text/logs when using the BWT+MTF+Arithmetic pipeline, with the added benefit of being a single, dependency-free C++ header.

### 2. vs. Image Codecs (`PNG`, `WebP`, `JPEG XL`, `AVIF`)
- **Synthetic Content & Screenshots**: The **RGB** and **Triangle** compressors dominate, projecting to be **2–3× smaller than JPEG XL** and **1.5–3× smaller than PNG/Zopfli**. 
- **Photographic Content**: The repository honestly acknowledges that modern codecs like **AVIF** and **JPEG XL** win by 20–40% on natural photographs. However, **VBlock** bridges this gap for *mixed* content (e.g., photos with sharp UI overlays), where pure wavelet codecs smear text and pure palette codecs fail on the photo.
- **Decode Speed**: All image codecs in this repo are designed for rapid, single-pass decoding without the heavy computational overhead of AVIF/JPEG XL.

### 3. vs. Web Compression (`Brotli`, `gzip`)
- **Web Nibble Stream** achieves a **4.23:1 to 4.84:1** compression ratio on typical web assets, matching `gzip -9` and approaching `brotli -11` (5.29:1).
- **Advantage**: Unlike Brotli, which operates blindly on bytes, Web Nibble understands web semantics. It renames identifiers, packs repeated DOM templates, and tokenizes CSS properties, yielding better structural compression and faster decode times (~3.2ms for 50KB vs Brotli's higher computational cost).

---

## 🚀 Getting Started

All core algorithms are designed as **single-header C++17** libraries with zero external dependencies. 

### Example: Dense Compressor
```cpp
#include "Dense Compressor.h"

std::vector<uint8_t> input_data = /* ... */;
auto compressed = AdvancedHybridCompressor::compress(input_data);
auto decompressed = AdvancedHybridCompressor::decompress(compressed);
```

### Example: Web Nibble Stream
```bash
# Encode a web asset
webnibble encode --pipeline=balanced -i index.html -o index.nib

# Verify round-trip fidelity
webnibble verify -i index.nib -o index_original.html
```

---

## ⚠️ Known Limitations & Honest Positioning
- **Not a universal winner**: These algorithms are highly specialized. Do not expect the Triangle Compressor to beat AVIF on 4K photographs, or the Nibble Encoder to outperform specialized video codecs on media streams.
- **Memory Usage**: Algorithms like the Web Nibble BWT pipeline or VBlock quadtree subdivision require memory proportional to the input size. Chunking is recommended for files >16MB.
- **Dictionary Management**: The Nibble and Web Nibble encoders rely on shared dictionaries. The decoder *must* have the exact same dictionary version as the encoder, requiring careful version pinning in production environments.

## 📜 License
MIT License. See the `LICENSE` file for details.

---
*Documentation generated based on repository production manuals. All projected compression figures are derived from algorithmic analysis and component benchmarking. Run the included test harnesses against your specific corpus before production deployment.*
