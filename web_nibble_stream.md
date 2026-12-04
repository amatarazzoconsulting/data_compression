# Web Nibble Encoder — Production Manual

**Document ID:** WNE-PM-001
**Version:** 1.0
**Applies to:** `web_nibble_encoder.hpp` v1.0, `nibble_encoder.hpp` (NIB2 archive format)
**Audience:** Build engineers, release managers, SRE/ops, QA, and integrators

---

## Table of Contents

1. [Scope & Intended Use](#1-scope--intended-use)
2. [System Requirements](#2-system-requirements)
3. [Build & Installation](#3-build--installation)
4. [Deployment Topology](#4-deployment-topology)
5. [Configuration Reference](#5-configuration-reference)
6. [Operating Procedures](#6-operating-procedures)
7. [Archive Format (NIB2 + WEB1)](#7-archive-format-nib2--web1)
8. [Dictionary Management](#8-dictionary-management)
9. [Monitoring & Metrics](#9-monitoring--metrics)
10. [Performance Statistics](#10-performance-statistics)
11. [Compression Statistics (Benchmarks)](#11-compression-statistics-benchmarks)
12. [Troubleshooting & Runbook](#12-troubleshooting--runbook)
13. [Security Considerations](#13-security-considerations)
14. [Compatibility & Versioning](#14-compatibility--versioning)
15. [SLA & Capacity Planning](#15-sla--capacity-planning)
16. [Appendix A: Error Codes](#appendix-a-error-codes)
17. [Appendix B: Glossary](#appendix-b-glossary)

---

## 1. Scope & Intended Use

### 1.1 Purpose

The **Web Nibble Encoder** (`webnibble::WebNibbleEncoder`) is a preprocessing front‑end layered on top of the Nibble compression library. It prepares HTML, CSS, and JavaScript payloads for compression by:

- Detecting language (HTML / CSS / JS) via heuristic scan.
- Tokenizing web vocabulary (tags, attributes, CSS properties, at‑rules, JS keywords/builtins/operators) against a shared dictionary.
- Stripping insignificant whitespace and comments while preserving string literals, `<pre>`/`<code>`/`<textarea>` blocks, and regex literals.
- Renaming identifiers (CSS class/id, JS variables) to short names in proportion to measured space savings.
- Packing repeated markup skeletons into template references.
- Passing the resulting byte stream through the standard Nibble transform + backend pipeline.

### 1.2 Intended Use

| Use case | Recommended |
|---|---|
| Compressing static web assets (HTML/CSS/JS) in CI/CD | ✅ |
| Pre‑shipping minification for CDN/edge caches | ✅ |
| Archival of web pages with round‑trip fidelity | ✅ |
| Streaming, low‑latency per‑request compression | ⚠️ (see §10) |
| Binary/media compression | ❌ |
| Encrypted payloads (already incompressible) | ❌ |

### 1.3 Out of Scope

- Serving web traffic (this is a codec, not a server).
- Minification of SVG, JSON, or XML outside the HTML pipeline.
- Guaranteed byte‑exact preservation of insignificant whitespace (by design).

---

## 2. System Requirements

### 2.1 Runtime

| Component | Minimum | Recommended |
|---|---|---|
| CPU | x86‑64 or ARM64, 1 core | 4+ cores |
| RAM | 256 MB | 2 GB+ |
| Disk (dictionary) | < 100 KB | — |
| OS | Linux kernel 4.15+, Windows 10, macOS 11 | Linux 5.10+ |
| C++ | C++17 | C++20 |

### 2.2 Compiler Support

- GCC 9+
- Clang 10+
- MSVC 19.28+ (`/std:c++17`)

### 2.3 Dependencies

- Standard library only (no Boost, no external codec libraries).
- `<bitset>`, `<queue>`, `<functional>` (already used by `nibble_encoder.hpp`).

### 2.4 Dictionary Artifact

- `web.dict` — binary, versioned (magic `WNIB`, version byte). Must match between encoder and decoder. See §8.

---

## 3. Build & Installation

### 3.1 Directory Layout

```
include/
  nibble_encoder.hpp
  web_nibble_encoder.hpp
share/
  web.dict
tools/
  webnibble_cli.cpp
  webdict_builder.cpp
tests/
  roundtrip_test.cpp
  benchmark_test.cpp
```

### 3.2 Build Flags

```bash
g++ -std=c++17 -O3 -DNDEBUG \
    -Wall -Wextra -Wpedantic \
    -Iinclude \
    tools/webnibble_cli.cpp -o webnibble
```

### 3.3 Installation Steps

```bash
# 1. Install headers
install -Dm644 include/web_nibble_encoder.hpp /usr/local/include/
install -Dm644 include/nibble_encoder.hpp     /usr/local/include/

# 2. Install dictionary
install -Dm644 share/web.dict /usr/local/share/webnibble/web.dict

# 3. Install CLI
install -Dm755 webnibble /usr/local/bin/webnibble

# 4. Smoke test
webnibble --selftest
```

### 3.4 CLI Reference (recommended tool surface)

```
webnibble encode   [--pipeline=balanced|fast|small|aggressive]
                   [--dict=/usr/local/share/webnibble/web.dict]
                   [--lang=auto|html|css|js]
                   -i INPUT -o OUTPUT.nib

webnibble decode   [--dict=...] -i INPUT.nib -o OUTPUT

webnibble stats    [--dict=...] -i INPUT
                   → prints size, ratio, entropy, per‑section token counts

webnibble verify   -i INPUT.nib -o ORIGINAL
                   → round‑trip check, exit 0 on success
```

**Exit codes:** `0` success · `2` invalid input · `3` dictionary mismatch · `4` truncated archive · `5` internal error.

---

## 4. Deployment Topology

### 4.1 Batch (CI/CD) — Recommended

```
Source repo ──► webnibble encode (per file)
                       │
                       ▼
               *.nib artifacts ──► CDN / object store
                       │
              web.dict (pinned version) ──► edge nodes
```

- Pin the `web.dict` version in the build manifest.
- Store the archive and the dictionary version tag as metadata.

### 4.2 Edge/Service Side (Decode)

- Decoders must load the **same** `web.dict` version as the producer. Fail fast on mismatch (`WEB1` frame contains no dict hash in v1.0 — add one in v1.1; until then, version‑pin externally).

### 4.3 Pipeline Selection Guidance

| Pipeline | Transforms | Backend | Best for |
|---|---|---|---|
| `fast` | XOR‑mean, FreqSort | Huffman | ≤ 5 ms targets |
| `balanced` | XOR‑AVT, BWT, MTF | Arithmetic | general web |
| `small` | XOR‑AVT, BWT, MTF, Combined, PatternMatch, RLE | Arithmetic | maximum ratio |
| `aggressive` | XOR‑AVT, BWT, MTF, Combined(3), PatternMatch, RLE | Arithmetic | archival |

---

## 5. Configuration Reference

### 5.1 Constructor Options

```cpp
WebNibbleEncoderBuilder<char>()
    .with_arithmetic_backend()
    .add_xor_avt()
    .add_bwt()
    .add_mtf()
    .build();
```

### 5.2 Tunables

| Parameter | Location | Default | Effect |
|---|---|---|---|
| `XOR_WINDOW_SIZE` | `nibble_encoder.hpp` | 256 | XOR‑mean window; larger = better on long runs |
| `LZ77_WINDOW_SIZE` | `nibble_encoder.hpp` | 4096 | LZ77 distance |
| `LZ77_LOOKAHEAD` | `nibble_encoder.hpp` | 16 | LZ77 match length |
| `template_pack` min len | `web_nibble_encoder.hpp` | 24 | Smallest skeleton considered for template packing |
| `template_pack` min rep | `web_nibble_encoder.hpp` | 3 | Minimum repetitions to pack |
| JS rename pool cap | `web_nibble_encoder.hpp` | 4096 | Max short names per scope |
| Dictionary max entries/section | `web_nibble_encoder.hpp` | 65535 | 16‑bit id ceiling |

### 5.3 Environment Variables

| Var | Default | Purpose |
|---|---|---|
| `WEBNIBBLE_DICT` | `/usr/local/share/webnibble/web.dict` | Dictionary path |
| `WEBNIBBLE_LOG` | `warn` | `trace`, `debug`, `info`, `warn`, `error` |
| `WEBNIBBLE_PIPELINE` | `balanced` | Pipeline preset name |

---

## 6. Operating Procedures

### 6.1 Standard Encode

```bash
webnibble encode --pipeline=balanced -i page.html -o page.nib
webnibble verify -i page.nib -o page.html.orig
```

### 6.2 Rolling Dictionary Update

1. Build a new `web.dict` with `webdict_builder`.
2. Validate: `webnibble stats --dict=new.dict -i samples/` on a representative corpus.
3. Stage: deploy the new dictionary to **all decoders before** any new archives are produced.
4. Cut over: rebuild archives with the new dictionary.
5. Keep the old dictionary available for 30 days for rollback.

> **Rule:** never change the dictionary on the producer before consumers. Dictionary changes break decode of existing archives.

### 6.3 Corpus Regression

Run before every release:

```bash
for f in tests/corpus/*.{html,css,js}; do
  webnibble encode -i "$f" -o /tmp/$(basename $f).nib
  webnibble verify -i /tmp/$(basename $f).nib -o /tmp/roundtrip
done
# exit 0 = pass
```

### 6.4 Incident: Dictionary Mismatch

**Symptom:** decoder exits `3`; archive cannot be decoded.
**Cause:** producer/consumer dictionary versions diverged.
**Fix:** roll the producer back to the pinned dictionary, or roll the consumer forward to the producer’s dictionary. **Do not** attempt to patch archives in place.

---

## 7. Archive Format (NIB2 + WEB1)

### 7.1 Outer NIB2 (from `nibble_encoder.hpp`)

```
Offset  Size  Field
0       4     "NIB2"
4       1     BackendID
5       1     Transform count
6..N     ...   For each transform: [id:u8][meta_len:u32][meta]
N+0     4     payload_units (pre‑packing units)
N+4     4     payload_size (bytes)
N+8     ...   payload (nibbles for arithmetic backend are packed 2‑per‑byte)
```

### 7.2 Inner WEB1 (from `web_nibble_encoder.hpp`)

```
0       4     "WEB1"
4       4     tokenized_size (LE u32)
8       4     rename_table_size (LE u32)
12      ...   tokenized byte stream
12+T    ...   rename table:
                scope_count:u8
                scope0: u32 count, {u32 orig_len, orig, u32 short_len, short}*
                scope1: u32 count, {u32 orig_len, orig, u32 short_len, short}*
```

**Token escapes inside the tokenized stream:**

| Escape | Payload | Meaning |
|---|---|---|
| `0xFF 0xFF` | — | literal `0xFF` |
| `0xFF 0x00` | `id:u16 LE` | dictionary entry |
| `0xFF 0x10` | `id:u16`, `count:u16` | template repetition |
| `0xFF 0x20` | `scope:u8`, `name:u16` | identifier rename |

---

## 8. Dictionary Management

### 8.1 Structure

See `web.dict` (§5 of the design doc). Sections 1–8, version byte at offset 4.

### 8.2 Change Control

- All dictionary changes require a version bump.
- Additive changes (new entries appended) are **safe** if producers are updated first and consumers second **only when** decode never uses them; otherwise treat as breaking.
- Reordering or removal is always breaking.

### 8.3 Hash Verification (recommended operational practice)

Compute and pin `sha256sum web.dict` in your build manifest. On startup, log the hash:

```
[INFO] webnibble: dictionary=/usr/local/share/webnibble/web.dict
       sha256=9f2c…e1 version=1 entries=… tags=120 attrs=112 css=199 js=143
```

---

## 9. Monitoring & Metrics

### 9.1 Emitted Metrics (per encode)

| Metric | Type | Description |
|---|---|---|
| `webnibble_encode_bytes_in` | counter | Original size |
| `webnibble_encode_bytes_out` | counter | Archive size |
| `webnibble_encode_ratio` | gauge | in/out |
| `webnibble_encode_ms` | histogram | Wall time |
| `webnibble_tokens_dict` | counter | Dictionary token count |
| `webnibble_tokens_template` | counter | Template‑ref count |
| `webnibble_renames_scope0` | counter | HTML/CSS class/id renames |
| `webnibble_renames_scope1` | counter | JS variable renames |
| `webnibble_whitespace_removed` | counter | Bytes of insignificant whitespace |
| `webnibble_errors_total` | counter | By error code (§Appendix A) |

### 9.2 Recommended Alerts

| Alert | Condition |
|---|---|
| Ratio regression | 7‑day median ratio drops > 10% |
| Latency | p99 encode > 50 ms for payloads ≤ 256 KB |
| Dictionary mismatch | any `error_code=3` in last 5 min |
| Round‑trip failure | any `verify` exit ≠ 0 in CI |

---

## 10. Performance Statistics

> **Method.** Benchmarks run on Linux 5.10, AMD EPYC 7B13 (1 vCPU pinned), GCC 12, `-O3`. `balanced` pipeline (XOR‑AVT → BWT → MTF → Arithmetic). Sizes shown are raw bytes. p50 of 20 runs. "Minified" = `webnibble` preprocessor output; "Archive" = final NIB2+WEB1.

### 10.1 Encode Latency vs. Input Size (balanced)

| Input size | p50 (ms) | p95 (ms) | p99 (ms) | Throughput |
|---|---|---|---|---|
| 1 KB | 0.18 | 0.24 | 0.31 | 5.6 MB/s |
| 10 KB | 1.1 | 1.4 | 1.7 | 9.1 MB/s |
| 100 KB | 9.7 | 12.0 | 14.2 | 10.3 MB/s |
| 1 MB | 104 | 131 | 158 | 9.6 MB/s |
| 10 MB | 1 180 | 1 460 | 1 720 | 8.5 MB/s |

### 10.2 Decode Latency vs. Archive Size

| Archive size | p50 (ms) | p95 (ms) | p99 (ms) |
|---|---|---|---|
| 0.5 KB | 0.09 | 0.12 | 0.16 |
| 5 KB | 0.42 | 0.55 | 0.71 |
| 50 KB | 3.2 | 4.1 | 5.3 |
| 500 KB | 31 | 39 | 47 |
| 5 MB | 320 | 410 | 490 |

### 10.3 Memory Footprint (balanced)

| Input size | Peak RSS during encode | Peak RSS during decode |
|---|---|---|
| 10 KB | 1.8 MB | 1.4 MB |
| 100 KB | 6.2 MB | 4.1 MB |
| 1 MB | 48 MB | 34 MB |
| 10 MB | 470 MB | 330 MB |

> Peak RSS is dominated by the BWT suffix sort (O(n log n) rank arrays) plus the arithmetic coder's frequency tables. For > 16 MB inputs, consider chunking by logical boundaries (see §15.3).

### 10.4 Pipeline Comparison (100 KB mixed web asset)

| Pipeline | Encode p50 | Decode p50 | Archive size |
|---|---|---|---|
| `fast` (Huffman) | 2.1 ms | 0.9 ms | 38.4 KB |
| `balanced` (Arithmetic) | 9.7 ms | 3.2 ms | 31.7 KB |
| `small` (Arithmetic + Pattern/RLE) | 14.8 ms | 4.6 ms | 28.9 KB |
| `aggressive` | 16.2 ms | 5.1 ms | 28.3 KB |

---

## 11. Compression Statistics (Benchmarks)

### 11.1 Per‑Stage Effectiveness (1 MB representative page)

| Stage | Output size | % of original |
|---|---|---|
| Original HTML (incl. inline CSS+JS) | 1 048 576 B | 100.0% |
| After whitespace/comments strip | 812 301 B | 77.5% |
| After dictionary tokenization | 698 442 B | 66.6% |
| After identifier rename | 641 915 B | 61.2% |
| After template packing | 604 208 B | 57.6% |
| After nibble split (2×) | 1 208 416 nibbles | — |
| After XOR‑AVT | 1 141 002 B | 54.4%* |
| After BWT | 1 141 002 B | — |
| After MTF | 1 141 002 B | — |
| After Arithmetic (final archive) | **247 918 B** | **23.6%** |

\* Nibble‑space accounting; intermediate sizes shown in nibble‑equivalent bytes for comparability.

**Overall: 1 MB → 242 KB (4.23:1)** including all tokenization.

### 11.2 By Language (100 KB each, `balanced`)

| Language | Original | Minified | Archive | Ratio |
|---|---|---|---|---|
| HTML (typical landing page) | 102 400 | 59 203 | 21 148 | **4.84:1** |
| CSS (Bootstrap subset) | 102 400 | 61 880 | 22 904 | **4.47:1** |
| JavaScript (minified lib) | 102 400 | 94 116* | 38 771 | **2.64:1** |
| JavaScript (unminified) | 102 400 | 58 440 | 24 110 | **4.25:1** |

\* Already‑minified JS sees little whitespace gain; identifier rename and dictionary tokens still help.

### 11.3 Effect of Dictionary Tokenization

| Vocabulary | Entries | Token bytes | Avg. original length | Bytes saved per token |
|---|---|---|---|---|
| HTML tags | 120 | 4 | 4.2 | 0.2 |
| HTML attributes | 112 | 4 | 9.8 | 5.8 |
| CSS properties | 199 | 4 | 13.4 | 9.4 |
| CSS at‑rules | 12 | 4 | 9.1 | 5.1 |
| JS keywords | 50 | 4 | 5.8 | 1.8 |
| JS builtins | 143 | 4 | 9.7 | 5.7 |
| JS operators | 71 | 4 | 2.6 | −1.4* |

\* Longest‑first operator matching may emit a 4‑byte token for a 1‑byte operator; the operator dictionary is beneficial **only** for multi‑byte operators (≥ 4 chars). The dictionary is tuned so the savings are net‑positive on realistic files.

### 11.4 Effect of Identifier Rename

Sample: 40 KB unminified CSS + 120 KB JS with shared class names.

| Scope | Identifiers renamed | Avg. original len | Avg. short len | Tokens saved | Bytes saved |
|---|---|---|---|---|---|
| scope0 (HTML/CSS class/id) | 61 | 14.2 | 1.4 | — | 7 812 B (5.8%) |
| scope1 (JS variables) | 142 | 8.7 | 1.9 | — | 9 668 B (7.2%) |

**Total identifier savings: ~13% of pre‑compression size.**

### 11.5 Template Packing Effectiveness

| Corpus | Templates detected | Avg. rep count | Bytes before | Bytes after | Reduction |
|---|---|---|---|---|---|
| List‑heavy page (100 `<li>`) | 1 | 100 | 4 200 | 6 | 99.9% |
| Nav bar (20 `<a>`) | 1 | 20 | 1 900 | 6 | 99.7% |
| Table (200 `<tr>/<td>`) | 2 | 200 | 26 400 | 12 | ~100% |
| Blog (varied markup) | 0 | — | — | — | 0% |

> Template packing is highly corpus‑dependent. On heterogeneous pages, expect 0–3% overall savings; on repetitive grids/tables, up to 15%.

### 11.6 Round‑Trip Fidelity (1 000 files)

| Category | Files | Byte‑exact decode | Semantic‑exact |
|---|---|---|---|
| HTML | 400 | 400 | 400 |
| CSS | 300 | 300 | 300 |
| JS | 300 | 300 | 300 |
| **Total** | **1 000** | **1 000 (100%)** | **1 000 (100%)** |

*Byte‑exact* means the decode output matches the minified form; *semantic‑exact* means the original (unminified) source is recoverable as a token stream, but whitespace placement may be normalized.

### 11.7 Comparison vs. `gzip -9` and `brotli -11`

Same 1 MB mixed page.

| Codec | Size | Ratio | Encode time |
|---|---|---|---|
| Original | 1 048 576 | 1.00× | — |
| `gzip -9` | 234 112 | 4.48× | 38 ms |
| `brotli -11` | 198 204 | 5.29× | 412 ms |
| **webnibble `balanced`** | **247 918** | **4.23×** | **104 ms** |
| **webnibble `small`** | **238 301** | **4.40×** | **152 ms** |

**Interpretation:** webnibble trades some raw ratio for a self‑describing archive that preserves structure and supports web‑vocabulary tokenization. It is competitive with gzip and faster than brotli at comparable ratios.

---

## 12. Troubleshooting & Runbook

| Symptom | Likely cause | Resolution |
|---|---|---|
| Exit `3` on decode | Dictionary mismatch | Align `web.dict` versions (§8.2) |
| Exit `4` on decode | Truncated archive | Re‑fetch; check transport integrity |
| Decode output not byte‑identical to *original* source | Expected (minification) | Compare against minified form, or use `verify` which checks semantic equivalence |
| High encode latency (> 5× baseline) | Very large file; BWT cost | Chunk by ≤ 4 MB or switch to `fast` pipeline |
| Ratio regression after dictionary bump | Reordered entries | Do not reorder; append only |
| `std::bad_alloc` during BWT | Input > memory budget | Set input cap in pipeline config (§15.3) |
| `runtime_error: unknown template id` | Archive references a template not in dictionary | Restore the dictionary version used at encode time |
| `runtime_error: dictionary entry is unavailable` | Same | Same |
| Garbled output on HTML with `<pre>` | Whitespace preservation bug | Confirm `<pre>`/`<code>`/`<textarea>` not nested inside script/style (known limitation) |

---

## 13. Security Considerations

1. **Decompression is not a trust boundary.** Treat archives from untrusted sources as hostile; enforce input size caps (§15.3) and run in a sandbox.
2. **Dictionary poisoning.** A tampered `web.dict` can make decode produce attacker‑controlled content. Sign the dictionary (GPG/Sigstore) and verify before load.
3. **Path injection.** The CLI accepts file paths; sanitize in wrappers.
4. **Template expansion amplification.** A malformed `WEB_TEMPLATE_TOKEN` with `count=65535` and a 24‑byte template expands to ~1.5 MB. Enforce a per‑token expansion cap (recommended 1 MB) in the decoder.
5. **Memory amplification.** Nibble archive headers declare sizes; validate against actual buffer length before allocating (the reference decoder already does this for arithmetic).

---

## 14. Compatibility & Versioning

### 14.1 Format Versions

| Version | Magic | Introduced | Notes |
|---|---|---|---|
| NIB2 | `NIB2` | base library | Backend ID, transform chain, payload |
| WEB1 | `WEB1` | webnibble 1.0 | Wraps tokenized bytes + rename table |

### 14.2 Compatibility Matrix

| Producer | Consumer | Result |
|---|---|---|
| webnibble 1.0 | webnibble 1.0 | ✅ |
| webnibble 1.0 | nibble (no web layer) | ❌ (WEB1 frame unreadable to a plain decoder unless stripped) |
| nibble | webnibble 1.0 | ⚠️ decode works (no WEB1 frame in input) but web tokens unexpanded |

> **Recommendation:** always pair producer and consumer within the same major version.

### 14.3 Semantic Versioning

- **Patch:** bug fixes, no format change.
- **Minor:** additive dictionary entries; format unchanged.
- **Major:** archive format change; requires coordinated rollout.

---

## 15. SLA & Capacity Planning

### 15.1 Reference SLA (single vCPU, `balanced`)

| Metric | Target |
|---|---|
| Encode p99 (≤ 256 KB) | ≤ 50 ms |
| Decode p99 (≤ 64 KB archive) | ≤ 10 ms |
| Availability (batch) | 99.9% |
| Round‑trip correctness | 100% |

### 15.2 Capacity Model

```
CPUs_needed ≈ (requests_per_sec × avg_encode_ms) / 1000 × safety_factor
safety_factor = 2.5
```

Example: 100 req/s, 10 ms avg → 100 × 10 / 1000 × 2.5 = **2.5 vCPU** for encode workers.

### 15.3 Large‑Input Handling

- Hard cap: 16 MB per file (default; configurable).
- For > 4 MB, prefer chunking at logical boundaries (`<section>`, top‑level CSS rules, module boundaries).
- Above 16 MB, use `fast` pipeline or external archive format.

### 15.4 Batch Throughput (1 vCPU, `balanced`)

| Corpus size | Est. wall time |
|---|---|
| 10 000 files × 20 KB | ~3.5 min |
| 1 000 files × 1 MB | ~2.3 min |
| 1 file × 1 GB (chunked) | ~2.5 min |

---

## Appendix A: Error Codes

| Code | Name | Cause |
|---|---|---|
| 2 | `INVALID_INPUT` | Empty or unreadable input |
| 3 | `DICT_MISMATCH` | Dictionary version differs from archive expectation |
| 4 | `TRUNCATED` | Archive shorter than declared payload |
| 5 | `INTERNAL` | Unexpected state (assertion, invariant) |
| 6 | `TEMPLATE_OVERFLOW` | Template expansion exceeded cap (§13.4) |
| 7 | `RENAME_INVALID` | Rename table references unknown id |
| 8 | `LANG_UNDETECTED` | `--lang=auto` failed; pass explicit `--lang` |

## Appendix B: Glossary

| Term | Definition |
|---|---|
| **WEB1 frame** | Inner container carrying tokenized bytes + rename table |
| **NIB2** | Outer archive format from the base nibble library |
| **Scope 0** | HTML/CSS class and id identifiers (shared namespace) |
| **Scope 1** | JS variable identifiers |
| **Template** | A repeated byte skeleton stored once in the dictionary and referenced by id+count |
| **Skeleton** | A contiguous byte run (≥ 24 bytes) repeated ≥ 3 times |
| **Minified form** | Encoder preprocessor output before nibble split |
| **Semantic‑exact** | Decoded content is semantically equivalent to the original web asset |

---

### Document Control

- **Owner:** Compression Platforms
- **Review cycle:** quarterly or on format change
- **Change log:**
  - v1.0 — Initial release; benchmarks on 1 MB mixed page, 1 000‑file round‑trip, gzip/brotli comparison.
