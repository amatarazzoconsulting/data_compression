# Lossless and Near Lossless Audio Compression

The Perceptual Hybrid Audio Compressor uses a block-based, adaptive architecture for audio coding. It can select MDCT direct coding, sinusoidal carrier modeling, linear predictive coding (LPC), sparse voxel modeling, shaped noise, matching pursuit, fractal self-similarity coding, or hybrid combinations based on signal characteristics.

## Core modes

- **MDCT direct:** fallback for complex, non-stationary audio; combines transform coding and perceptual masking.
- **Carrier:** represents sustained tonal content with sinusoidal frequency, amplitude, phase, and decay parameters.
- **LPC:** efficient for speech and strongly correlated signals.
- **Voxel:** sparse time-frequency-amplitude representation for impulsive and percussive content.
- **Noise:** models reverb, ambience, and noise-like material with a spectral envelope and seeded noise synthesis.
- **Matching pursuit:** reconstructs mixed signals from reusable time-frequency atoms.
- **Fractal:** reuses earlier blocks for repetitive music and synthesized loops.

## APCT and quality control

An APCT byte-level stage folds values, applies XOR residual prediction, and evaluates RLE, Huffman, delta/Golomb, LZ, or uncompressed representations. Quality modes control transform precision and quantization: master/studio/high modes emphasize transparency, while standard/mobile/low modes reduce bitrate and tolerate progressively larger artifacts.

The implementation includes a Bark-scale psychoacoustic model, perceptual weights, masking thresholds, MDCT quantization, and a quality-aware block encoder. Lossless reconstruction requires retaining and reversing the original mode data and residual values; mode reconstruction itself is also needed for perceptual decompression.

## Source

- [Lossless and Near Lossless Audio Compression.h](Lossless%20and%20Near%20Lossless%20Audio%20Compression.h)
