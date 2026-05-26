# Phaser 3100MFP — Reverse Engineering Findings

## Source artifact

`Phaser3100MFP_Mac_Installer.dmg` (13.5 MB, 2008-05-22) retrieved from Wayback Machine snapshot 2023-11-20. Linux tarball not preserved anywhere public.

Extracted: `~/repos/printer/xerox-driver/unpacked/Library/Printers/Xerox/filter/rastertoprinter`

- Mach-O universal binary (PPC + i386), 194 KB total
- Linked against: Carbon, CoreFoundation, libcups.2 (1.1 API), libcupsimage.2
- Symbols NOT stripped — function names readable

## Confirmed facts about the printer

- Speaks proprietary **GDI_RL** (Sagem GDI Raster Line) protocol
- Has PJL parser (acknowledges `\x1B%-12345X@PJL ... @PJL INFO STATUS` with 10s "подождите" on LCD)
- Does NOT parse bare PCL or PostScript inside PJL — tested via `lp -o raw` queue
- USB endpoint identifier: `usb://XEROX/Phaser%203100MFP?serial=L509236LE572792`
- 1284 device ID: `MFG:XEROX;MDL: Phaser 3100MFP;CMD:AUTOMATIC,PJL,GDI_RL`

## Wire format (so far)

### Per-page header (written by `_StartPage`, fn at 0x3153)
Two `fwrite` calls back-to-back, both to `stdout`:

1. **78-byte ASCII signature**:
   ```
   ) SAG-GDI RL;0;0;Comment Copyright Sagem Communication 2005. Version 1.0.0.0\r\n
   ```
   Located at vmaddr 0x11A40 in `__const`. The leading `) ` and the trailing `\r\n` are integral parts of the signature. The `0;0` semicolon fields are likely protocol version major/minor.

2. **8-byte binary magic**: `10 00 02 00 00 00 00 00`
   Located at vmaddr 0x11A20. May be page-id/seq-num. Endianness suggests little-endian uint16/uint32 fields: maybe `[len=0x0010, ver=0x0002, reserved=0x00000000]`.

### Page footer
Written by `_EndPage` (fn at 0x31AD). Not yet analyzed.

### Job-level setup
Written by `_BeginJob` (fn at 0x221A) — sends PJL commands. Known commands from string table:
- `\x1B%-12345X@PJL`
- `@PJL SET DUPLEX=ON` / `OFF`
- `@PJL SET MANUAL_DUPLEX=ON` / `OFF`
- `@PJL SET MANUAL_DUPLEX_ORDER=ODD_REVERSED_EVEN_REVERSED`
- `@PJL SET MANUAL_DUPLEX_NOTIFICATION=ODD_REVERSED_START` / `_END`
- `@PJL SET MANUAL_DUPLEX_NOTIFICATION=EVEN_REVERSED_START` / `_END`
- `@PJL USTATUS DEVICE = OFF`

End-of-job written by `_SetEndPJLCommand` (fn at 0x677D).

## `_CompressLine` (0x3AC9) — the encoder

### Signature (deduced)
```c
void _CompressLine(
    int arg1,                       // ebp+0x08: probably output buffer ptr or pixel index
    int arg2,                       // ebp+0x0C: probably output buffer ptr or pixel index
    int arg3,                       // ebp+0x10: probably line buffer length
    cups_page_header_t header       // ebp+0x14..0x1B8 (420 bytes, passed by value!)
);
```

### What we proved
- The 420-byte trailing block on the stack is `cups_page_header_t` (CUPS 1.1 header struct, sizeof exactly 420 bytes). PPD says `*cupsVersion: 1.1` — matches.
- Field at struct offset **0x174 = 372** is read first; this is `cupsWidth` (verified against the CUPS 1.1 header layout).
- First action: `malloc((cupsWidth + 7) / 8)` and zero it → **output is 1-bit-per-pixel** (dithered from 8bpp grayscale input).
- 17 function calls inside _CompressLine:
  - 1× `_malloc`
  - 5× `_strcmp` (matching option strings: `interleaves`, etc.)
  - 5× `_cupsGetOption`
  - 5× `_free`
  - 5× `_SendBlankData` (0x446C)

### Encoding alphabets (in `__const`)
- **vmaddr 0x11DC3** (~51 chars): `!&*.147:=?ADFHJLNPQSUWXZ[]^_acdfghjklmopqrsuvwxyz{|}~` — looks like a *base-N digit alphabet* for run-length codes.
- **vmaddr 0x11EF9** (95 chars descending): `~}|{zyx...!  ` — looks like an *8-bit-gray → printable-ASCII gamma curve* (256 inputs map to 95 output codes via threshold/range).

### What this likely means about the format
GDI_RL is most likely a **printable-ASCII run-length encoding** of 1-bit raster data, where:
- Each raster line gets dithered to 1bpp
- Runs of black/white are encoded using the 51-char alphabet for run lengths
- ASCII characters keep the wire format human-debuggable (Sagem heritage — fax-derived)

## All extracted function names (relevant subset)

| Address | Name | Role (inferred) |
|---|---|---|
| 0x2126 | `_main` | Entry: parse argv, loop pages |
| 0x221A | `_BeginJob` | Output job-level PJL setup |
| 0x3153 | `_StartPage` | Write SAG-GDI header + 8-byte magic per page |
| 0x31AD | `_EndPage` | Per-page terminator |
| 0x375E | `_EndJob` | Job-level cleanup |
| 0x39D1 | `_CancelJob` | Abort job |
| 0x3AC9 | `_CompressLine` | **RLE encode one scanline** (core, ~2.4 KB) |
| 0x446C | `_SendBlankData` | Empty-line shortcut |
| 0x4899 | `_printCompressData` | **Emit compressed bytes** to stdout (~630 B) |
| 0x4B11 | `_Mduplex` | Manual duplex page reorder |
| 0x4F16 | `_Interleaves` | Interleaved-page handling |
| 0x5949 | `_InterMduplex` | Combined |
| 0x5D4E | `_lightAlter` | Eco-toner / brightness adjust |
| 0x6610 | `_SetOddPJLCommand` | PJL for odd-page side |
| 0x666F | `_SetEvenPJLCommand` | PJL for even-page side |
| 0x677D | `_SetEndPJLCommand` | Final PJL EOJ |
| 0x6837 | `_PrintDocument` | High-level page loop |
| 0x6945 | `_MergeWatermarkData` | Overlay watermark |
| 0x6A4E | `_GetCoverPage` | Front/back covers |
| 0x7578 | `_checkJobPage` | Validate page params |
| 0x76 2B | `_printInstructionPage` | Duplex instruction pages |

Plus the standard `_cupsCMYK*`, `_cupsDither*`, `_cupsLut*`, `_cupsRGB*` helpers (~30 funcs) — these are mostly from the **CUPS sample driver source** (cups-1.1.x ships these in the `cups` source under `filter/`).

## What's NOT yet known

- Exact body of `_CompressLine` after the dither buffer is allocated — the actual byte emission logic (~2 KB of code unread)
- Format produced by `_printCompressData` — wraps bytes with what?
- Per-page footer bytes (`_EndPage`)
- Job-end bytes (`_EndJob` / `_SetEndPJLCommand`)
- Dither algorithm and gamma curve used (probably standard Floyd-Steinberg from `_cupsDitherLine` + the `0x11EF9` LUT)

## Open strategic question

To complete the driver, two paths converge somewhere:

### Path A: Pure static reverse
- ~1-2 days more: trace _CompressLine fully (it's ~600 instructions)
- ~0.5 day: _printCompressData, _EndPage, _EndJob
- ~2-3 days: write native arm64 filter
- ~1-3 days: validate against real printer

### Path B: Dynamic capture + minimal reverse
- ~0.5 day: set up i386 macOS emulation (UTM with Mojave) OR a Linux/i386 Docker with darling
- Run `rastertoprinter` against a known 1-page CUPS-raster test input
- Save stdout to file
- Now we have **ground truth bytes**, much easier to fill in encoding details
- ~1-2 days: write native filter using both static + dynamic data
- ~1-2 days: validate

**Path B is faster if emulation works.** Estimate: 3-4 days vs 5-7 days for pure static.

## Updated: `_printCompressData` decoded fully (2026-05-26)

The function emits **line-based RLE blocks** to a per-page temp file:

```c
void _printCompressData(uint32_t num_lines, uint32_t line_size_bytes, void *line_buf) {
    // Build 6-byte block header:
    uint8_t hdr[6];
    hdr[0] = 0x12;                  // block marker
    hdr[1] = 0x00;                  // sub-type (always 0 so far)
    uint32_t total = num_lines * line_size_bytes;
    hdr[2..5] = total (little-endian uint32);

    // Path-A: per-page raster
    char path[20];
    sprintf(path, "/tmp/XeroxPage%d", *page_counter);   // global 0x1205C
    FILE *f = fopen(path, "wb");

    // Path-B/C/D variants use fixed paths "/tmp/cover" etc. for special modes
    // — selected via globals 0x12010, 0x12058, 0x12040, 0x12034 (mode flags)

    fwrite(hdr, 1, 6, f);                              // block header
    for (int i = 0; i < num_lines; i++)
        fwrite(line_buf, 1, line_size_bytes, f);       // line repeated N times
    fclose(f);
}
```

### What this tells us about the wire format

Each raster block on the wire is:
```
0x12 0x00 [size_LE_uint32] [line_data_1] [line_data_2] ... [line_data_N]
```
where `size = N * line_size_bytes` and `line_data_i` are all identical (this function alone is called when consecutive scanlines are duplicates — `_CompressLine` decides this).

**Compression model**: vertical run-length encoding at the scanline level. If N consecutive scanlines have identical dithered content, they're emitted as one block.

### Temp-file architecture (revised understanding)

1. `_StartPage` writes the SAG-GDI per-page header (8-byte magic + 78-byte ASCII) **to STDOUT** (= directly to printer).
2. `_CompressLine` (called per input scanline) dithers to 1bpp, detects vertical runs, calls `_printCompressData` to write blocks **to /tmp/XeroxPageN**.
3. `_EndPage` (or `_PrintDocument`) catenates the /tmp/XeroxPageN content to STDOUT after all pages are processed — allows duplex page reordering, watermark merge, etc.

So the final byte stream to the printer is roughly:
```
[per-page-1: SAG-GDI header][temp-file-1 contents][end-of-page]
[per-page-2: SAG-GDI header][temp-file-2 contents][end-of-page]
...
[end-of-job PJL]
```

Where temp-file-N contents = a sequence of `0x12 0x00 [size] [pixels]` blocks.

## Updated time-to-finish estimate

After this session: **3 of 4 critical format pieces are decoded** (header, magic, block format). What remains:

1. **End-of-page byte sequence** — read `_EndPage` (~600 bytes asm). Estimated: 30 min.
2. **End-of-job byte sequence** — read `_EndJob` and `_SetEndPJLCommand`. Estimated: 30 min.
3. **What dithering threshold/method** _CompressLine uses (Floyd-Steinberg? Bayer? Custom curve via 0x11EF9 LUT?). Estimated: 1-2h.
4. **Native filter implementation in C** for Apple Silicon. Estimated: 4-6h.
5. **Validation against real printer**. Estimated: 2-4h iterative.

**Total remaining: ~8-12 focused hours** to a working print filter.

## Updated: full wire format decoded (2026-05-26, session 2)

### `_EndPage` (0x31AD) — writes 21-byte page metadata block (type 0x11)

After all raster blocks for a page, `_EndPage` appends a 21-byte struct to the same per-page temp file:

| Offset | Default | Field |
|--------|---------|-------|
| 0 | 0x11 | block marker |
| 1 | 0x00 | sub-type/reserved |
| 2 | 0x0F | payload length (= 15) |
| 3-6 | 0x00 ×4 | reserved |
| 7 | 0x00 | **InputSlot** (0=Auto, 1=Tray1, 3=Manual) |
| 8 | 0x04 | reserved |
| 9 | 0x04 | reserved |
| 10-11 | 0x00 0x00 | **page_number - 1** (LE16) |
| 12-13 | 0x25 0x13 | **width** in pixels (LE16) ← cupsWidth low/high |
| 14-15 | 0xDA 0x18 | **height** in pixels (LE16) ← cupsHeight low/high |
| 16 | 0x00 | inter-paper flag (`_checkInterPaper` result) |
| 17 | 0x00 | **MediaType** (0=plain, 3=Thick) |
| 18 | 0x01 | reserved |
| 19 | 0x00 | **EcoTonerMode** (0/1) |
| 20 | 0x00 | **MirrorPrint** (0/1) |

Written via `fwrite(struct, 1, 0x15, fopen("/tmp/XeroxPage%d", "wb"))`.

### `_EndJob` (0x375E) — writes 6-byte end-of-job marker (type 0x13)

After all pages processed, `_EndJob` writes a fixed 6-byte sequence:

```
0x13 0x00 0x00 0x00 0x00 0x00
```

(Block marker 0x13, all-zero payload — pure EOJ sentinel.) Also written via `fopen(..., "wb")` to per-page file.

### Three block types confirmed

| First byte | Meaning | Length | Source |
|-----------|---------|--------|--------|
| `0x11` | Page metadata | 21 bytes (fixed) | `_EndPage` |
| `0x12` | Raster data run | 6 + N*line_size bytes | `_printCompressData` |
| `0x13` | End of job | 6 bytes (fixed) | `_EndJob` |

Each block starts with `[type_byte, 0x00]` followed by type-specific data.

### Full per-page temp file format

```
/tmp/XeroxPage<N>:
  [block 0x12 ... raster block 1 ...]
  [block 0x12 ... raster block 2 ...]
  ...
  [block 0x11 ... 21-byte page metadata ...]
  [block 0x13 0x00 0x00 0x00 0x00 0x00]   ← only in the file written last (end of job)
```

### Dithering pipeline (in `_BeginJob`, NOT `_CompressLine`!)

The 8bpp→1bpp conversion happens **before** `_CompressLine`:

```c
// _BeginJob's per-line loop:
cupsRasterReadPixels(raster, scan_buf, line_bytes);   // 8bpp grayscale into scan_buf

// uses OPEN SOURCE CUPS sample driver functions:
_cupsDitherLine(dither_ctx, scan_buf, /*planes=*/1, packed_intermediate);
_cupsPackHorizontal(packed_intermediate, packed_bits_buf, ...);
// packed_bits_buf is now 1bpp packed → stored at global 0x12028

// then:
if (packed_bits_buf[0] != 0) {       // not blank
    CompressLine(arg1, packed_bits_buf, arg3, page_header, num_opts, opts);
    // CompressLine applies left margin offset (start_x from global 0x12060)
}

// run-detection:
if (rep cmpsb (cur_line, prev_line) DIFFERS) {
    printCompressData(run_count, line_size, prev_line);   // emit accumulated run
    run_count = 1;
}
```

**The dithering is the CUPS sample driver code, OPEN SOURCE under the CUPS license**. Source at `cups-1.1.x/filter/`. Means we don't need to reverse-engineer it — just link against (or copy from) `cups_*_dither.c` from upstream CUPS sources.

### `_CompressLine` decoded (loop at 0x3C6E)

`_CompressLine` is mostly **margin-offset bit-shift** — copies 1bpp bits from input to output buffer with an offset of `start_x` (from global 0x12060). The CUPS bit_mask_table at `0x11900` (`{0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01}`) drives the per-bit copying.

```c
for (int i = 0; i < cupsWidth - start_x; i++) {
    int abs_x = start_x + i;
    uint8_t bit = (src[abs_x >> 3] & bit_mask[abs_x & 7]) >> ((~abs_x) & 7);
    if (bit == 1)
        dst[i >> 3] |= bit_mask[i & 7];
}
```

That single loop is the bit-relevant operation. The rest of CompressLine (~600 lines) is just branching for special modes (interleaves, cover, watermark, manual duplex), each variant calling `_SendBlankData` + `_free` for cleanup paths.

## Wire format — final reconstruction

```
TO STDOUT (printer):

[_BeginJob output: PJL setup]
  \x1B%-12345X@PJL
  @PJL USTATUS DEVICE = OFF
  @PJL SET DUPLEX=OFF
  (etc. — DUPLEX/MANUAL_DUPLEX setup if applicable)

For each page p in [1..N]:
  [_StartPage output to stdout]
    ) SAG-GDI RL;0;0;Comment Copyright Sagem Communication 2005. Version 1.0.0.0\r\n   (78 bytes)
    \x10\x00\x02\x00\x00\x00\x00\x00                                                    (8 bytes)

  [contents of /tmp/XeroxPage<p>, appended verbatim:]
    block 0x12 [run-of-raster] × M_p
    block 0x11 [21-byte page metadata]
    (block 0x13 only on last page's file)

[_SetEndPJLCommand output: PJL EOJ]
  \x1B%-12345X@PJL EOJ
  \x1B%-12345X
```

(The exact catenation order — whether SAG-GDI per page comes before or after the temp file contents — is determined by `_PrintDocument` at 0x6837, which we haven't fully decoded.)

## Status: ~90% wire format known

**What is COMPLETELY decoded:**
- All three block types (0x11, 0x12, 0x13) with byte-level field layouts
- SAG-GDI per-page header (78-byte ASCII + 8-byte magic)
- PJL command set used
- Dithering pipeline (uses open-source CUPS sample functions)
- Run-length encoding logic
- Margin offset (`_CompressLine`)

**What is still unknown (small remaining items):**
- The exact catenation order in `_PrintDocument` (raster-first or metadata-first per page?)
- Whether SAG-GDI header repeats per page or once per job
- The 21-byte page metadata block bytes 8-9 (always `0x04 0x04`?) and byte 18 (always `0x01`?) — likely fixed but unverified
- _SetEndPJLCommand exact bytes

**Estimate to working filter:** ~6-8 hours focused C coding + test cycles. The unknown items can be reverse-validated against the real printer (try different orderings, see which one prints).

## SUCCESS — full driver working (2026-05-26, session 3 final)

After three rounds of revision the filter prints real images correctly.

### Final wire-format corrections vs initial guess

Three things had to change from the static-analysis-only model to make the printer accept content:

1. **`@PJL ENTER LANGUAGE = GDI_RL`** in the PJL prologue is required for USB flow control. Without it, the USB pipe stalls at ~50 KB. The disassembly showed all PJL strings but the actual write logic of `_BeginJob` (which I had mis-mapped) confirmed this was emitted.

2. **Per-line data is run-length encoded**, not raw 1bpp. Encoding is in the REAL `_CompressLine` at 0x446c (different function from the bit-shifter I was first reading at 0x3ac9, which is actually `_ShiftfromBinding`). RLE format:
   - `count ≤ 63`: 1 byte = `(bit << 6) | count`
   - `count > 63`: 2 bytes = `0x80 | (bit << 6) | (count & 0x3F)` then `(count >> 6) & 0xFF`
   - bit = 0 → no ink (white), bit = 1 → ink (black)

3. **One `0x12` block per page**, not many. The function I called `_printCompressData` is actually `_SendBlankData` (for runs of blank lines only). Real raster goes into a single block with all scanlines concatenated.

4. **Block order: 0x11 metadata BEFORE 0x12 raster**, then 0x13 EOJ at the end. Despite the function being named `_EndPage`, it writes the metadata that the printer needs upfront.

### Function-map correction

The earlier function map was off-by-one because of how my `awk` script counted labels relative to `pushl %ebp`. Correct addresses (from reading `_main:` label position):

| Address | Function |
|---|---|
| 0x221a | `_main` |
| 0x3153 | `_BeginJob` (writes per-page SAG-GDI header + 8-byte magic) |
| 0x31ad | `_StartPage` |
| 0x375e | `_EndPage` (writes 21-byte 0x11 metadata) |
| 0x39d1 | `_EndJob` (writes 6-byte 0x13 EOJ) |
| 0x3ac9 | `_ShiftfromBinding` (margin offset bit-shift) |
| 0x446c | `_CompressLine` (RLE-encodes one scanline) |
| 0x4899 | `_SendBlankData` (multi-line block for blank runs) |
| 0x4b11 | `_printCompressData` (dispatcher for print modes) |
| 0x6945 | `_PrintDocument` (cat temp file to stdout) |

### Final filter

Source: `~/repos/printer/filter/rastertosagem.c`
- Standalone CUPS filter, no `libcupsimage` dependency
- Built-in Floyd–Steinberg dithering (8bpp K → 1bpp packed MSB-first)
- Built-in Sagem GDI_RL RLE encoding
- Installed at `/usr/libexec/cups/filter/rastertosagem`

PPD: `~/repos/printer/filter/Phaser3100MFP-sagem.ppd` (installed at `/etc/cups/ppd/P3100MFP_sagem.ppd`)

Queue: `P3100MFP_sagem` on `usb://XEROX/Phaser%203100MFP?serial=...`

### What was printed (tests that worked)

- All-white test page (~14 KB) → blank A4 (correct)
- All-black test page (~13 KB) → black A4
- Half/half block test → top white, bottom black
- Real `test.pdf` with "SAGEM TEST" text → text rendered
- `aumika_black_square.svg` (via PNG → PDF) → logo rendered ✓

### Total session investment

~3-4 hours of static analysis, 3 cycles of filter revision (multi-block → single-block, raster-first → metadata-first, raw bytes → RLE), and ~15 physical test prints. The closed driver from 2008 is now fully replaced by a 250-line C filter on Apple Silicon.

## Multi-page fix (2026-05-26 session 4)

After the initial single-page success, multi-page PDFs (2+ pages) printed only the first page — printer hung on "печать pc" showing "waiting for data". Investigation revealed:

**My function-name mapping was off-by-one again.** Looking at the disassembly with the corrected map:
- `_BeginJob` (0x3153) writes SAG-GDI signature + 8-byte magic to STDOUT **once per JOB**
- `_StartPage` (0x31ad) sets up dithering AND writes 21-byte 0x11 metadata block **per PAGE**
- `_EndPage` (0x375e) writes the 6-byte 0x13 marker (`13 00 00 00 00 00`) **per PAGE** ← this is what I missed
- `_EndJob` (0x39d0) handles job cleanup (PJL EOJ stage)

So the correct per-page wire structure is:
```
[0x11 metadata (21 bytes)]
[0x12 raster block (variable, with all scanlines)]
[0x13 page-end marker (6 bytes)]
```

The 0x13 is a **per-page** end marker, not a per-job EOJ as the marker bytes suggested. The PJL `@PJL EOJ` UEL handles the actual end-of-job signaling.

Fixed in filter: moved `EOJ_MARKER` write inside the per-page loop, kept only `PJL_EOJ` after the loop.

Verified: 2-page medical form prints both pages cleanly. 327 KB sent via USB, no stall, backend exited cleanly.
