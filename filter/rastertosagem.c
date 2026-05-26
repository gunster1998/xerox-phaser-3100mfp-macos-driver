/*
 * rastertosagem - CUPS filter for Xerox Phaser 3100MFP (Sagem GDI_RL protocol)
 *
 * Reverse-engineered from rastertoprinter (Mac OS X PowerPC/Intel) shipped in
 * Phaser3100MFP_Mac_Installer.dmg, 2008. See FINDINGS.md for protocol notes.
 *
 * Wire format per page (output to stdout):
 *   [78-byte ASCII SAG-GDI header + 8-byte binary magic]
 *   [N×raster blocks: 0x12 0x00 LEN_LE32  <line_data repeated N_lines times>]
 *   [21-byte page metadata block:         0x11 0x00 0x0F ... ]
 * Job end:
 *   [6-byte EOJ marker:                   0x13 0x00 0x00 0x00 0x00 0x00]
 *   [PJL UEL]
 *
 * Input: CUPS raster, 600dpi, 8bpp grayscale (cupsColorSpace=3 K).
 */

#include <cups/cups.h>
#include <cups/raster.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const unsigned char SAG_GDI_HEADER[] =
    ") SAG-GDI RL;0;0;Comment Copyright Sagem Communication 2005. Version 1.0.0.0\r\n";
static const unsigned char SAG_GDI_MAGIC[8] = {0x10, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
static const unsigned char EOJ_MARKER[6] = {0x13, 0x00, 0x00, 0x00, 0x00, 0x00};

static const char PJL_PROLOGUE[] =
    "\x1B%-12345X@PJL\n"
    "@PJL USTATUS DEVICE = OFF\n"
    "@PJL SET DUPLEX=OFF\n"
    "@PJL SET MANUAL_DUPLEX=OFF\n"
    "@PJL ENTER LANGUAGE = GDI_RL\n";

static const char PJL_EOJ[] =
    "\x1B%-12345X@PJL EOJ\n"
    "\x1B%-12345X";

static volatile sig_atomic_t canceled = 0;
static void on_cancel(int sig) { (void)sig; canceled = 1; }

/* ------------------------------------------------------------------ */
/* Floyd–Steinberg dithering: 8bpp grayscale -> 1bpp packed MSB-first  */
/* ------------------------------------------------------------------ */

static void dither_line_fs(const unsigned char *gray_in, unsigned int width,
                           int *err_curr, int *err_next,
                           unsigned char *packed_out) {
    const unsigned int out_bytes = (width + 7) / 8;
    memset(packed_out, 0, out_bytes);
    memset(err_next, 0, (width + 2) * sizeof(int));

    for (unsigned int x = 0; x < width; x++) {
        /* CUPS K channel: 0 = white, 255 = black. Threshold 128. */
        int val = gray_in[x] + err_curr[x + 1];
        if (val < 0) val = 0;
        if (val > 255) val = 255;
        int bit;
        int err;
        if (val >= 128) {
            bit = 1;
            err = val - 255;
        } else {
            bit = 0;
            err = val - 0;
        }
        if (bit) packed_out[x >> 3] |= (unsigned char)(0x80 >> (x & 7));

        /* Floyd–Steinberg diffuse */
        err_curr[x + 2] += (err * 7) >> 4;
        err_next[x + 0] += (err * 3) >> 4;
        err_next[x + 1] += (err * 5) >> 4;
        err_next[x + 2] += (err * 1) >> 4;
    }
}

/* ------------------------------------------------------------------ */
/* Wire-format emitters                                                */
/* ------------------------------------------------------------------ */

static void write_raw(const void *buf, size_t len) {
    fwrite(buf, 1, len, stdout);
}

static void emit_sag_gdi_header(void) {
    write_raw(SAG_GDI_HEADER, sizeof(SAG_GDI_HEADER) - 1); /* 78 bytes, no NUL */
    write_raw(SAG_GDI_MAGIC, sizeof(SAG_GDI_MAGIC));
}

/* Sagem GDI_RL run-length encoding of one 1bpp scanline.
 * For each run of N consecutive same-bit pixels:
 *   N <= 63:  1 byte = (bit << 6) | N
 *   N >  63:  2 bytes = 0x80 | (bit << 6) | (N & 0x3F),  (N >> 6) & 0xFF
 * bit value: 0 = white (no ink), 1 = black (ink).
 */
static unsigned int rle_encode_line(const unsigned char *bits, unsigned int width_px,
                                    unsigned char *out) {
    unsigned int pos = 0;
    if (width_px == 0) return 0;
    int run_bit = (bits[0] >> 7) & 1;
    unsigned int run_count = 1;
    for (unsigned int x = 1; x < width_px; x++) {
        int b = (bits[x >> 3] >> (7 - (x & 7))) & 1;
        if (b == run_bit) {
            run_count++;
        } else {
            if (run_count <= 63) {
                out[pos++] = (unsigned char)((run_bit << 6) | run_count);
            } else {
                out[pos++] = (unsigned char)(0x80 | (run_bit << 6) | (run_count & 0x3F));
                out[pos++] = (unsigned char)((run_count >> 6) & 0xFF);
            }
            run_bit = b;
            run_count = 1;
        }
    }
    if (run_count <= 63) {
        out[pos++] = (unsigned char)((run_bit << 6) | run_count);
    } else {
        out[pos++] = (unsigned char)(0x80 | (run_bit << 6) | (run_count & 0x3F));
        out[pos++] = (unsigned char)((run_count >> 6) & 0xFF);
    }
    return pos;
}

static void emit_raster_block(const unsigned char *line, unsigned int line_bytes,
                              unsigned int run_count) {
    if (run_count == 0 || line_bytes == 0) return;
    unsigned int total = run_count * line_bytes;
    unsigned char hdr[6];
    hdr[0] = 0x12;
    hdr[1] = 0x00;
    hdr[2] = (unsigned char)(total & 0xFF);
    hdr[3] = (unsigned char)((total >> 8) & 0xFF);
    hdr[4] = (unsigned char)((total >> 16) & 0xFF);
    hdr[5] = (unsigned char)((total >> 24) & 0xFF);
    write_raw(hdr, 6);
    for (unsigned int i = 0; i < run_count; i++)
        write_raw(line, line_bytes);
}

static void emit_page_metadata(unsigned int page_index,
                               unsigned int width, unsigned int height,
                               int input_slot, int media_type,
                               int eco_toner, int mirror_print) {
    unsigned char meta[21];
    meta[0]  = 0x11;
    meta[1]  = 0x00;
    meta[2]  = 0x0F;     /* payload length */
    meta[3]  = 0x00;
    meta[4]  = 0x00;
    meta[5]  = 0x00;
    meta[6]  = 0x00;
    meta[7]  = (unsigned char)input_slot;   /* 0=Auto, 1=Tray1, 3=Manual */
    meta[8]  = 0x04;
    meta[9]  = 0x04;
    meta[10] = (unsigned char)(page_index & 0xFF);
    meta[11] = (unsigned char)((page_index >> 8) & 0xFF);
    meta[12] = (unsigned char)(width & 0xFF);
    meta[13] = (unsigned char)((width >> 8) & 0xFF);
    meta[14] = (unsigned char)(height & 0xFF);
    meta[15] = (unsigned char)((height >> 8) & 0xFF);
    meta[16] = 0x00;     /* InterPaper */
    meta[17] = (unsigned char)media_type;   /* 0=plain, 3=Thick */
    meta[18] = 0x01;
    meta[19] = (unsigned char)eco_toner;
    meta[20] = (unsigned char)mirror_print;
    write_raw(meta, 21);
}

/* ------------------------------------------------------------------ */
/* Options                                                             */
/* ------------------------------------------------------------------ */

static int opt_input_slot(int num_opts, cups_option_t *opts) {
    const char *v = cupsGetOption("InputSlot", num_opts, opts);
    if (!v) return 0;
    if (!strcmp(v, "Tray1")) return 1;
    if (!strcmp(v, "Manual")) return 3;
    return 0;
}

static int opt_media_type(int num_opts, cups_option_t *opts) {
    const char *v = cupsGetOption("MediaType", num_opts, opts);
    if (v && !strcmp(v, "Thick")) return 3;
    return 0;
}

static int opt_bool(const char *name, int num_opts, cups_option_t *opts) {
    const char *v = cupsGetOption(name, num_opts, opts);
    return (v && !strcasecmp(v, "On")) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char *argv[]) {
    if (argc < 6 || argc > 7) {
        fputs("ERROR: rastertosagem job-id user title copies options [file]\n", stderr);
        return 1;
    }

    /* Ignore SIGPIPE; handle SIGTERM. */
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_cancel);

    int num_opts = cupsParseOptions(argv[5], 0, &(cups_option_t *){NULL});
    cups_option_t *opts = NULL;
    num_opts = cupsParseOptions(argv[5], 0, &opts);

    int input_slot  = opt_input_slot(num_opts, opts);
    int media_type  = opt_media_type(num_opts, opts);
    int eco_toner   = opt_bool("EcoTonerMode", num_opts, opts);
    int mirror_print = opt_bool("MirrorPrint", num_opts, opts);

    int fd = (argc == 7) ? open(argv[6], O_RDONLY) : 0;
    if (fd < 0) {
        perror("ERROR: cannot open raster file");
        return 1;
    }

    cups_raster_t *ras = cupsRasterOpen(fd, CUPS_RASTER_READ);
    if (!ras) {
        fputs("ERROR: cupsRasterOpen failed\n", stderr);
        if (fd > 0) close(fd);
        return 1;
    }

    /* PJL prologue + SAG-GDI job header (once per job, NOT per page) */
    write_raw(PJL_PROLOGUE, sizeof(PJL_PROLOGUE) - 1);
    emit_sag_gdi_header();

    cups_page_header2_t header;
    unsigned int page = 0;

    while (!canceled && cupsRasterReadHeader2(ras, &header)) {
        page++;
        fprintf(stderr, "PAGE: %u 1\n", page);
        fprintf(stderr, "INFO: Printing page %u\n", page);

        if (header.cupsBitsPerColor != 8 || header.cupsBitsPerPixel != 8 ||
            header.cupsColorSpace != CUPS_CSPACE_K) {
            fprintf(stderr,
                    "ERROR: expected 8bpp K-channel, got bpc=%u bpp=%u cs=%u\n",
                    header.cupsBitsPerColor, header.cupsBitsPerPixel,
                    header.cupsColorSpace);
            cupsRasterClose(ras);
            if (fd > 0) close(fd);
            return 1;
        }

        unsigned int width      = header.cupsWidth;
        unsigned int height     = header.cupsHeight;
        unsigned int in_bytes   = header.cupsBytesPerLine;
        unsigned int pack_bytes = (width + 7) / 8;
        unsigned int line_cap   = width + 8;
        size_t page_cap         = (size_t)line_cap * (size_t)height;

        unsigned char *gray_buf = malloc(in_bytes);
        unsigned char *pack_buf = malloc(pack_bytes);
        unsigned char *line_buf = malloc(line_cap);
        unsigned char *page_buf = malloc(page_cap);
        int *err_a              = calloc(width + 2, sizeof(int));
        int *err_b              = calloc(width + 2, sizeof(int));
        int *err_curr = err_a, *err_next = err_b;

        if (!gray_buf || !pack_buf || !line_buf || !page_buf || !err_a || !err_b) {
            fputs("ERROR: out of memory\n", stderr);
            return 1;
        }

        size_t page_len = 0;
        unsigned int total_lines = 0;

        for (unsigned int y = 0; !canceled && y < height; y++) {
            if (cupsRasterReadPixels(ras, gray_buf, in_bytes) != in_bytes) {
                fprintf(stderr, "WARNING: short read at %u/%u, padding white\n", y, height);
                memset(pack_buf, 0, pack_bytes);
                while (y < height) {
                    unsigned int rle_len = rle_encode_line(pack_buf, width, line_buf);
                    memcpy(page_buf + page_len, line_buf, rle_len);
                    page_len += rle_len;
                    total_lines++;
                    y++;
                }
                break;
            }
            dither_line_fs(gray_buf, width, err_curr, err_next, pack_buf);
            int *tmp = err_curr; err_curr = err_next; err_next = tmp;
            unsigned int rle_len = rle_encode_line(pack_buf, width, line_buf);
            memcpy(page_buf + page_len, line_buf, rle_len);
            page_len += rle_len;
            total_lines++;
        }

        /* Metadata BEFORE raster (printer needs to know page params first). */
        emit_page_metadata(page, width, height,
                           input_slot, media_type, eco_toner, mirror_print);

        /* Printer requires ONE 0x12 block containing the whole page's RLE bytes. */
        if (page_len > 0) {
            unsigned char hdr[6] = {0x12, 0x00, 0, 0, 0, 0};
            hdr[2] = (unsigned char)(page_len & 0xFF);
            hdr[3] = (unsigned char)((page_len >> 8) & 0xFF);
            hdr[4] = (unsigned char)((page_len >> 16) & 0xFF);
            hdr[5] = (unsigned char)((page_len >> 24) & 0xFF);
            write_raw(hdr, 6);
            write_raw(page_buf, page_len);
        }

        /* Per-page end marker (was _EndPage in original) */
        write_raw(EOJ_MARKER, sizeof(EOJ_MARKER));

        fprintf(stderr, "DEBUG: page %u: %u lines, %zu RLE bytes\n", page, total_lines, page_len);

        free(gray_buf); free(pack_buf); free(line_buf); free(page_buf);
        free(err_a); free(err_b);

        fflush(stdout);
    }

    /* End-of-job: only PJL UEL (0x13 marker was already emitted per page) */
    write_raw(PJL_EOJ, sizeof(PJL_EOJ) - 1);
    fflush(stdout);

    cupsRasterClose(ras);
    if (fd > 0) close(fd);
    cupsFreeOptions(num_opts, opts);

    if (page == 0) {
        fputs("ERROR: No pages found\n", stderr);
        return 1;
    }
    fputs("INFO: Ready to print\n", stderr);
    return 0;
}
