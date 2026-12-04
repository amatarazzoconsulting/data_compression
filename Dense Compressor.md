# Dense Compressor

The AdvancedHybridCompressorFullAPCT is designed for dense numerical and multimedia data. It combines modular arithmetic folding, adaptive nibble selection, the Adaptive Pattern Compression Transform (APCT), XOR prediction, and entropy coding.

Modular folding shifts values into a narrower block range while remaining reversible through modular unfolding. APCT detects repeating byte patterns and stores block templates or deviations. XOR prediction converts correlated neighboring values into difference-heavy sequences that are easier to run-length encode. Entropy coding is applied as the final block-level stage.

The implementation is block based. Each block carries its folding offset and a nibble stream describing the adaptive operations. Blocks can be decompressed independently, and the final pipeline reverses APCT, XOR, folding, and entropy operations in the opposite order.

## Compression pipeline

1. Split input into fixed-size blocks.
2. Detect APCT patterns and template information.
3. Calculate a folding offset from the block minimum and range.
4. Fold values modulo 256.
5. Generate packed nibble operations.
6. Apply XOR prediction.
7. Apply run-length/entropy encoding.
8. Store block metadata, nibble data, and encoded values.

## Typical uses

Dense numerical arrays, sensor CSV data, source archives, executables, mixed binary logs, text datasets, and structured binary files benefit most. Highly compressed MP4, MP3, FLAC, DIVX, and ISO content has limited remaining redundancy, so gains are smaller.

## Source

- [Dense Compressor.h](Dense%20Compressor.h)
