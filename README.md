# Xerox Phaser 3100MFP — CUPS driver for modern macOS (Apple Silicon)

A clean-room CUPS filter that makes the **Xerox Phaser 3100MFP** (a 2007 Sagem-built monochrome laser MFP) printable from **macOS Sequoia 15.x on Apple Silicon (arm64)** and any other modern macOS.

## Why this exists

Xerox / Sagem's last official driver shipped in **2008**, was 32-bit Mach-O (PowerPC + Intel), and stopped working when Apple removed 32-bit support in Catalina (10.15, 2019). The proprietary wire protocol (`SAG-GDI RL`) was never publicly documented. There is no vendor support for any 64-bit macOS.

This repository reverse-engineers that protocol and provides a small native arm64 CUPS filter implementing it from scratch.

## Status

✅ Single-page printing of text, vector graphics, raster images, PDFs
✅ Multi-page jobs
✅ Floyd–Steinberg dithering (8 bpp grayscale → 1 bpp)
✅ Page metadata: paper size, input slot, media type, eco mode, mirror
✅ Appears in *System Settings → Printers & Scanners*, works from any Print dialog
✅ Pure C, no dependency on the deprecated `libcupsimage`

Built and tested on macOS Sequoia 15.7.3 on Apple Silicon. Should work on Intel macs too — the filter is plain C against `libcups`.

## Installation

Requires Xcode command-line tools (`clang`, `make`) and Homebrew is **not** required.

```sh
# Build
cd filter
make

# Install filter (system path, root-owned for CUPS to accept it)
sudo install -m 555 -o root -g wheel rastertosagem /usr/libexec/cups/filter/rastertosagem

# Connect the printer via USB, then add it to CUPS using the included PPD
sudo lpadmin -p PhaserSagem -E \
    -v "usb://XEROX/Phaser%203100MFP?serial=<YOUR_PRINTER_SERIAL>" \
    -P Phaser3100MFP-sagem.ppd
```

To find your printer's USB serial: `lpinfo -v | grep -i xerox`.

The printer will then appear in *System Settings → Printers & Scanners* and in every Mac app's Print dialog.

## Files

| File | Purpose |
|---|---|
| `filter/rastertosagem.c` | The CUPS filter, ~250 lines of C |
| `filter/Makefile` | Build / install / uninstall |
| `filter/Phaser3100MFP-sagem.ppd` | PostScript Printer Description |
| `xerox-driver/FINDINGS.md` | Full reverse-engineering write-up |

## How the wire format works (short version)

For a full byte-level reference see `xerox-driver/FINDINGS.md`. In brief:

```
[PJL prologue: UEL + USTATUS=OFF + DUPLEX=OFF + ENTER LANGUAGE=GDI_RL]
[SAG-GDI signature (78 ASCII bytes) + 8-byte magic 10 00 02 00 00 00 00 00]

for each page:
  [0x11 block: 21-byte page metadata (size, slot, media, …)]
  [0x12 block: 6-byte header + RLE-encoded scanlines for the whole page]
  [0x13 block: 6-byte end-of-page marker 13 00 00 00 00 00]

[PJL EOJ + UEL]
```

The RLE on each scanline of 1bpp data uses a positional code:
* `0bbcccccc` (1 byte) — run of 0/1 pixels of length `cccccc` (1–63)
* `10bcccccc nnnnnnnn` (2 bytes) — extended run of length `cccccc + (nnnnnnnn << 6)` (up to ~16 384 px)

The single most critical PJL command — without which the printer USB-stalls beyond ~50 KB — is:

```
@PJL ENTER LANGUAGE = GDI_RL
```

## License

This filter and the documentation are released under the **MIT License** — see `LICENSE`.

The reverse-engineering was done from publicly available driver binaries shipped by Xerox / Sagem under their own license; this repository contains **no** proprietary binaries, disassembly, or extracted code from those drivers. All code here is original work, written from observation of the wire format.

## Acknowledgements

Reverse-engineered in a single Claude Code session. Special thanks to whoever wrote the Apache-licensed CUPS sample driver in cups-1.1, which let us short-circuit the dithering analysis.

Bug reports & pull requests welcome.
