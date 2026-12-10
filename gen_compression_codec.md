# Production Manual: Universal Multimedia Compression Toolchain (UMCT)

## 1. System Overview
The Universal Multimedia Compression Toolchain (UMCT) is a cross-platform build and execution environment designed to unify disparate compression algorithms (LZW, LZMA, custom transforms, JPEG, MP3, OGG, and custom video codecs) under a single, binary-compatible C ABI. 

The system consists of two primary executable components:
1. **`toolchain_generator.py`**: The build-time utility that resolves dependencies, scaffolds new codecs, generates C++ ABI wrappers, and produces Python `ctypes` bindings.
2. **`comp_tool`**: The runtime console application that dynamically loads compiled `.dll` or `.so` plugins to perform asynchronous, multi-threaded compression and decompression on files, directories, and wildcards.

---

## 2. Toolchain Generator (`toolchain_generator.py`)

This Python-based utility reads a YAML configuration file and generates the necessary C++ boilerplate, CMake build scripts, and Python bindings. It also checks the host system for required third-party multimedia libraries.

### Command Line Options

**`-c, --config <file_path>`**
Specifies the path to the `codecs.yaml` configuration file. This file defines the list of compressors, their types (general, image, audio, video), source repositories, and third-party system dependencies. The generator parses this file to determine which C++ wrapper files need to be created and which CMake `FetchContent` modules must be initialized.

**`-s, --scaffold <codec_name> <codec_type>`**
Generates the foundational C++ directory structure and boilerplate code for a brand-new, proprietary codec. The `<codec_type>` argument must be one of `image`, `audio`, `video`, or `general`. This is used when a developer wants to integrate a newly invented algorithm into the UMCT ecosystem without writing the ABI-compliant wrapper from scratch.

**`-d, --check-deps`**
Runs a non-destructive system audit to verify the presence of required third-party libraries (e.g., `libjpeg-turbo`, `lame`, `libvorbis`). It queries the system via `pkg-config` and CMake. If a dependency is missing, it outputs the specific `FetchContent` URL that the CMake build system will use to download and compile the missing library from source during the build phase.

**`-p, --gen-python`**
Generates the `pycompressor.py` module. This file contains high-level Python classes that use the `ctypes` library to load the compiled `.dll` or `.so` files, map the C ABI function pointers, and provide Pythonic methods (e.g., `compress_image()`, `encode_audio()`) that automatically handle JSON configuration serialization and memory buffer allocation.

**`-o, --output-dir <directory>`**
Overrides the default output directory for all generated artifacts. By default, the generator creates `plugins/`, `bindings/`, and `codecs/` directories in the current working directory. This option is essential for integrating the generator into larger CI/CD pipelines where build artifacts must be isolated.

### Generated Code Output Snippets

**Snippet A: Generated C++ Plugin Wrapper (`plugins/jpeg_encoder_wrapper.cpp`)**
```cpp
#include "compressor_abi.h"
#include <jpeglib.h>
#include <nlohmann/json.hpp>
#include <vector>

// Internal state structure
struct JpegHandle {
    int quality;
    int width;
    int height;
};

comp_status_t jpeg_init(compressor_handle_t* handle, const char* config_json) {
    auto cfg = nlohmann::json::parse(config_json);
    auto* h = new JpegHandle();
    h->quality = cfg.value("quality", 85);
    h->width = cfg.value("width", 0);
    h->height = cfg.value("height", 0);
    *handle = h;
    return COMP_OK;
}

comp_status_t jpeg_compress(compressor_handle_t handle, const uint8_t* in, size_t in_sz, 
                            uint8_t* out, size_t* out_sz, progress_callback_t cb, void* ud) {
    // libjpeg-turbo compression logic here...
    // Invokes cb(progress, ud) during scanline processing
    return COMP_OK;
}

extern "C" COMPRESSOR_API const compressor_api_t* get_compressor_api() {
    static compressor_api_t api = {
        "jpeg_encoder", "1.0.4",
        jpeg_init, jpeg_compress, jpeg_decompress, jpeg_destroy
    };
    return &api;
}
```

**Snippet B: Scaffolded Custom Video Codec Header (`codecs/custom_video_codec/custom_video_codec.h`)**
```cpp
#pragma once
#include <vector>
#include <cstdint>
#include <memory>

namespace umct {
    class CustomVideoCodec {
    public:
        struct Config {
            int framerate;
            int gop_size;
            int bitrate_kbps;
        };

        CustomVideoCodec(const Config& cfg);
        ~CustomVideoCodec();

        // Core interface methods to be mapped to the C ABI
        std::vector<uint8_t> encode_frame(const uint8_t* yuv_data, size_t size);
        bool decode_frame(const uint8_t* bitstream, size_t size, uint8_t* out_yuv);
    };
}
```

---

## 3. Compression Console Application (`comp_tool`)

The runtime CLI tool is compiled via CMake (using `g++` or `clang`) into a standalone executable. It handles the dynamic loading of the shared libraries, memory management, multi-threading, and file system traversal.

### Command Line Options

**`-p, --plugin <path_to_dll_or_so>`**
Explicitly defines the path to the shared library plugin to be loaded. The tool uses `dlopen` (Linux/macOS) or `LoadLibrary` (Windows) to map the binary into memory and locate the `get_compressor_api` entrypoint. This is mandatory unless `--auto-detect` is used.

**`-i, --input <path_or_wildcard>`**
Specifies the target data to be processed. This can be a single file, a directory path (which will be recursively traversed), or a wildcard pattern (e.g., `*.wav`, `images_??.png`). The tool utilizes C++17 `std::filesystem` to resolve these paths efficiently across all supported operating systems.

**`-o, --output <path>`**
Defines the destination for the processed data. If the input is a single file, this should be a file path. If the input is a directory or wildcard, this must be an existing directory where the tool will mirror the source file names with the appropriate compressed extensions.

**`-C, --config <json_string>`**
Passes a JSON-formatted string directly to the plugin's `init` function. This allows the user to tweak algorithm-specific parameters at runtime without recompiling the plugin. For example: `'{"bitrate": 320, "sample_rate": 44100}'` for an MP3 encoder, or `'{"quality": 95}'` for JPEG.

**`-x, --decompress`**
Reverses the operational mode of the tool. Instead of calling the `compress` function pointer in the ABI, the tool will route the input data through the `decompress` function pointer. The tool automatically handles the reallocation of output buffers based on the size-querying phase of the ABI.

**`-t, --threads <integer>`**
Sets the maximum number of concurrent worker threads for directory and wildcard processing. The tool employs a thread pool architecture. Each thread loads its own instance of the plugin to ensure thread safety, as many legacy C-based codecs (like standard `libjpeg`) are not inherently thread-safe without explicit locking.

**`-a, --auto-detect`**
Bypasses the need for the `--plugin` argument by reading the first 12 bytes (magic numbers) of the input file(s). The tool matches these signatures against an internal database (e.g., `FF D8 FF` for JPEG, `ID3` for MP3) and automatically loads the corresponding plugin from a predefined system path. 

### Console Execution Output Snippets

**Snippet C: Auto-Detection and Asynchronous Progress**
```bash
$ ./comp_tool --auto-detect -i ./media/song.wav -o ./media/song.mp3 -C '{"bitrate": 320}'
[INFO] Analyzing magic numbers for ./media/song.wav...
[INFO] Detected: Audio/WAV (PCM). Auto-selecting plugin: mp3_encoder.so
[INFO] Initializing plugin with config: {"bitrate": 320}
[INFO] Starting compression...
[PROGRESS] [██████████████████████████████] 100% | 14.2 MB/s | ETA: 0s
[SUCCESS] Compressed ./media/song.wav -> ./media/song.mp3 (Ratio: 11.4%)
```

**Snippet D: Multi-threaded Directory Wildcard Processing**
```bash
$ ./comp_tool -p plugins/jpeg_encoder.so -i "./raw_images/*.tiff" -o ./web_ready/ -C '{"quality": 85}' -t 4
[INFO] Loading plugin: plugins/jpeg_encoder.so
[INFO] Resolving wildcard: ./raw_images/*.tiff (Found 1,024 files)
[INFO] Spawning 4 worker threads...
[Thread 1] Processing image_001.tiff... [====================] 100%
[Thread 3] Processing image_003.tiff... [====================] 100%
[Thread 2] Processing image_002.tiff... [====================] 100%
[Thread 4] Processing image_004.tiff... [====================] 100%
...
[SUMMARY] Processed 1024 files in 14.5 seconds. Total space saved: 4.2 GB.
```
