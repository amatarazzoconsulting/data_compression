# NibbleStream Compressor

NibbleStream is a lossless, multi-layer text compression engine for ASCII and Unicode content. It combines nibble-level encoding, sliding-window pattern recognition, adaptive Huffman coding, the Burrows-Wheeler transform, entity tokenization, and field-aware numeric encoding.

Nibble encoding represents bytes as 4-bit units for data with limited character ranges. Sliding-window matching replaces repeated phrases and substrings with references. Adaptive Huffman coding assigns shorter codes to frequently occurring symbols while frequencies change through the stream. The Burrows-Wheeler transform rearranges text to cluster repeated symbols before entropy coding.

## Supported data

- Literary and structured text
- Dates, times, fractions, decimals, and large numbers
- Email addresses, social media identifiers, and domain-specific fields
- Unicode text and diacritics
- Binary blobs stored alongside textual fields

## Design

The engine uses a node-based representation containing offsets and lengths, visitor traversal for statistics and inspection, templated storage buffers, and binary file serialization. The pattern reconstruction stage restores tokens introduced during sliding-window compression. The compressed format is lossless and can be tuned by dictionary size, window depth, and Huffman parameters.

## Comparative strengths

NibbleStream is field aware and handles multilingual text, repeated words, and numeric blocks better than generic byte-stream algorithms in structured workloads. Its trade-off is potentially lower throughput than Zstd on very large streams.

## Source

- [NibbleStream Compressor.h](NibbleStream%20Compressor.h)
