# NibbleWebStream

NibbleWebStream is a structure-aware compression pipeline for HTML, CSS, JavaScript, JSON, XML, and mixed web bundles. It combines nibble encoding, whitespace and comment minification, syntax tokenization, DOM-aware serialization, JSON key tokenization, numeric block encoding, sliding-window matching, BWT, adaptive Huffman coding, and binary bundling.

HTML and CSS are parsed rather than treated as arbitrary bytes. Tags, attributes, CSS properties, JavaScript keywords, JSON keys, and repeated class names can be represented with short tokens. DOM trees are serialized with explicit node boundaries and text data, which removes repeated closing markup and structural syntax.

## Pipeline

1. Remove unnecessary formatting and comments.
2. Tokenize web-language constructs and JSON keys.
3. Serialize DOM and hierarchical structures compactly.
4. Split numeric sequences into encoded blocks.
5. Apply nibble encoding and sliding-window pattern matching.
6. Apply the Burrows-Wheeler transform.
7. Apply adaptive Huffman coding.
8. Optionally combine assets into a binary bundle with metadata.

The format is modular and reversible. Domain dictionaries can be tuned for frameworks, and bundles can include names and sizes for extraction, caching, versioning, and streaming.

## Source

- [NibbleWebStream.h](NibbleWebStream.h)
