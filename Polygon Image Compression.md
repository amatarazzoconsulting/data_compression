# Polygon Image Compression

The Polygon Image Compressor analyzes raster images and divides meaningful regions into geometric polygons or triangles. Edge detection and constrained triangulation provide a geometric skeleton, and perceptually similar neighboring regions can be merged using CIEDE2000 color differences.

## Encoding modes

- **Palette mode:** quantizes line art and flat regions in perceptual color space.
- **Wavelet mode:** applies multi-resolution YCbCr transform coding to natural photographs.
- **Gradient mode:** stores parameters for linear, radial, or conical color transitions.
- **Texture dictionary mode:** represents repeated fabric, brick, foliage, or pattern blocks as references and residual corrections.
- **Residual/predictive mode:** predicts pixels from left, above, median-edge, or linear-neighbor values and encodes differences.

## Compression pipeline

1. Detect edges and construct polygon primitives.
2. Merge compatible polygons using perceptual thresholds.
3. Select the most suitable palette, gradient, texture, or wavelet mode per region.
4. Predict pixel values and encode residual differences.
5. Apply mu-law companding to residuals.
6. Allocate variable bits to color components and pack values.
7. Apply Huffman or another entropy coder.
8. Store a header, palettes, polygon geometry, mode map, and compressed pixel streams.

Decoding reverses Huffman coding, unpacking, mu-law expansion, prediction, and polygon rasterization. The structure is especially effective for technical diagrams, maps, comics, web screenshots, and mixed-content images, while AVIF/HEIC remain stronger for general photographic coding.

## Source

- [Polygon Image Compression.h](Polygon%20Image%20Compression.h)
