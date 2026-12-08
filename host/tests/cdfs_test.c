/* host/tests/cdfs_test.c */
/*
 * Tests of the CDFS image layer (src/cdfs.c) against images it writes into
 * a scratch directory. Run by `make test`.
 *
 *   cdfs_test <scratch-dir> [real.gdi]
 *
 * With a second argument, also checks a GD-ROM dump: its IP.BIN at FAD 45150,
 * the ISO 9660 descriptor 16 sectors on, and the high-density TOC.
 */

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <kostool/cdfs.h>

static int failures;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if(!(cond)) {                                                              \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            failures++;                                                            \
        }                                                                          \
    } while(0)

static const char *dir;

static char *in_dir(const char *name) {
    static char path[4096];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    return path;
}

/* The user data of the sector at fad: its FAD, then a byte from it. */
static void pattern(uint32_t fad, uint8_t *user) {
    memset(user, (int)(fad * 7 + 1), CDFS_SECTOR_SIZE);
    user[0] = (uint8_t)fad;
    user[1] = (uint8_t)(fad >> 8);
    user[2] = (uint8_t)(fad >> 16);
}

/* A track file of sectors at fad onwards: 2048-byte user data, raw mode 1,
 * raw mode 2 form 1, or raw audio; extra bytes are appended after them. */
enum kind { COOKED, MODE1, MODE2, AUDIO };
static void write_track(const char *name, enum kind kind, uint32_t fad, uint32_t sectors, size_t extra) {
    FILE *f = fopen(in_dir(name), "wb");
    uint8_t raw[2352], user[CDFS_SECTOR_SIZE];
    if(!f) {
        perror(name);
        exit(2);
    }
    for(uint32_t i = 0; i < sectors; i++) {
        pattern(fad + i, user);
        if(kind == COOKED) {
            fwrite(user, 1, sizeof(user), f);
            continue;
        }
        memset(raw, kind == AUDIO ? 0x55 : 0xee, sizeof(raw));
        if(kind != AUDIO) {
            raw[15] = kind == MODE1 ? 1 : 2;
            memcpy(raw + (kind == MODE1 ? 16 : 24), user, sizeof(user));
        }
        fwrite(raw, 1, sizeof(raw), f);
    }
    for(size_t i = 0; i < extra; i++)
        fputc(0xaa, f);
    fclose(f);
}

static void write_text(const char *name, const char *text) {
    FILE *f = fopen(in_dir(name), "w");
    if(!f) {
        perror(name);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

/* bytes read from fad hold the pattern for the sectors in [lo, hi) and zeros
 * elsewhere. */
static int matches(const uint8_t *buf, uint32_t fad, size_t bytes, uint32_t lo, uint32_t hi) {
    uint8_t want[CDFS_SECTOR_SIZE];
    for(size_t at = 0; at < bytes; at += CDFS_SECTOR_SIZE, fad++) {
        size_t n = bytes - at < CDFS_SECTOR_SIZE ? bytes - at : CDFS_SECTOR_SIZE;
        if(fad >= lo && fad < hi)
            pattern(fad, want);
        else
            memset(want, 0, sizeof(want));
        if(memcmp(buf + at, want, n)) {
            fprintf(stderr, "  sector at FAD %u differs\n", fad);
            return 0;
        }
    }
    return 1;
}

static int read_matches(kostool_context_t *ctx, uint32_t fad, size_t bytes, uint32_t lo, uint32_t hi) {
    uint8_t *buf = malloc(bytes);
    memset(buf, 0x99, bytes);
    int ok = cdfs_read(ctx, fad, buf, bytes) == 0 && matches(buf, fad, bytes, lo, hi);
    free(buf);
    return ok;
}

static void test_gdi(void) {
    kostool_context_t ctx;
    uint32_t toc[CDFS_TOC_WORDS];
    memset(&ctx, 0, sizeof(ctx));

    /* Area 0: a raw data track and, after a gap, an audio track. Area 1: a
     * raw mode 2 track and a cooked one with a stray partial sector. */
    write_track("track01.bin", MODE1, 150, 10, 0);
    write_track("track02.raw", AUDIO, 170, 5, 0);
    write_track("track03.bin", MODE2, 45150, 6, 0);
    write_track("track 04.iso", COOKED, 45156, 8, 100);
    write_text("disc.gdi", "4\r\n"
                           "1 0 4 2352 track01.bin 0\r\n"
                           "2 20 0 2352 track02.raw 0\r\n"
                           "3 45000 4 2352 track03.bin 0\r\n"
                           "4 45006 4 2048 \"track 04.iso\" 0\r\n");
    CHECK(cdfs_open(&ctx, in_dir("disc.gdi")) == 0);

    CHECK(read_matches(&ctx, 150, 13 * 2048, 150, 160));      /* the end of track 1 reads zeros */
    CHECK(read_matches(&ctx, 155, 2048 * 3 + 100, 150, 160));  /* a partial last sector */
    CHECK(read_matches(&ctx, 165, 8 * 2048, 0, 0));            /* the gap and the audio track */
    CHECK(read_matches(&ctx, 100, 2048, 0, 0));                /* before FAD 150 */
    CHECK(read_matches(&ctx, 45150, 15 * 2048, 45150, 45164)); /* across tracks 3 and 4, past the end */
    CHECK(read_matches(&ctx, 45140, 64 * 2048, 45150, 45164)); /* more than one run */

    CHECK(cdfs_toc(&ctx, 0, toc) == 0);
    CHECK(toc[0] == 0x41000096u);  /* data, FAD 150 */
    CHECK(toc[1] == 0x010000aau);  /* audio, FAD 170 */
    CHECK(toc[2] == 0xffffffffu && toc[98] == 0xffffffffu);
    CHECK(toc[99] == 0x41010000u);  /* first: track 1 */
    CHECK(toc[100] == 0x01020000u); /* last: track 2 */
    CHECK(toc[101] == 0x010000afu); /* leadout: FAD 175 */

    CHECK(cdfs_toc(&ctx, 1, toc) == 0);
    CHECK(toc[0] == 0xffffffffu && toc[1] == 0xffffffffu);
    CHECK(toc[2] == 0x4100b05eu); /* FAD 45150 */
    CHECK(toc[3] == 0x4100b064u); /* FAD 45156 */
    CHECK(toc[4] == 0xffffffffu);
    CHECK(toc[99] == 0x41030000u);
    CHECK(toc[100] == 0x41040000u);
    CHECK(toc[101] == 0x4100b06cu); /* leadout: FAD 45164 */

    CHECK(cdfs_toc(&ctx, 2, toc) == -1);
    cdfs_close(&ctx);
    CHECK(ctx.cdfs_image == NULL);
    CHECK(cdfs_read(&ctx, 150, (uint8_t[16]){0}, 16) == -1);
}

static void test_iso(void) {
    kostool_context_t ctx;
    uint32_t toc[CDFS_TOC_WORDS];
    memset(&ctx, 0, sizeof(ctx));

    write_track("data.iso", COOKED, 150, 3, 0);
    CHECK(cdfs_open(&ctx, in_dir("data.iso")) == 0);
    CHECK(read_matches(&ctx, 150, 5 * 2048, 150, 153));
    CHECK(cdfs_toc(&ctx, 0, toc) == 0);
    CHECK(toc[0] == 0x41000096u && toc[1] == 0xffffffffu);
    CHECK(toc[99] == 0x41010000u && toc[100] == 0x41010000u && toc[101] == 0x41000099u);
    CHECK(cdfs_toc(&ctx, 1, toc) == -1);
    cdfs_close(&ctx);
}

static void test_bad_gdis(void) {
    static const char *const bad[] = {
        "",                                                         /* no track count */
        "2\n1 0 4 2352 track01.bin 0\n",                             /* a track short */
        "1\n1 0 4 2352 track01.bin 0\n2 20 0 2352 track02.raw 0\n", /* a track too many */
        "1\n1 0 4 2352 track01.bin 150\n",                           /* an offset */
        "1\n1 0 4 2336 track01.bin 0\n",                             /* a sector size */
        "1\n1 0 3 2352 track01.bin 0\n",                             /* a type */
        "1\n2 0 4 2352 track01.bin 0\n",                             /* a number */
        "2\n1 20 4 2352 track01.bin 0\n2 20 0 2352 track02.raw 0\n", /* an LBA out of order */
        "1\n1 0 4 2352 missing.bin 0\n",                             /* a missing file */
        "1\n1 0 4 2352 \"track01.bin 0\n",                           /* an open quote */
    };
    for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        kostool_context_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        write_text("bad.gdi", bad[i]);
        if(cdfs_open(&ctx, in_dir("bad.gdi")) != -1 || ctx.cdfs_image) {
            fprintf(stderr, "  accepted bad GDI %zu\n", i);
            failures++;
            cdfs_close(&ctx);
        }
    }
}

static void test_dump(const char *gdi) {
    kostool_context_t ctx;
    uint32_t toc[CDFS_TOC_WORDS];
    uint8_t sector[CDFS_SECTOR_SIZE];
    memset(&ctx, 0, sizeof(ctx));

    CHECK(cdfs_open(&ctx, gdi) == 0);
    CHECK(cdfs_read(&ctx, 45150, sector, sizeof(sector)) == 0);
    CHECK(!memcmp(sector, "SEGA SEGAKATANA", 15));
    CHECK(cdfs_read(&ctx, 45150 + 16, sector, sizeof(sector)) == 0);
    CHECK(sector[0] == 1 && !memcmp(sector + 1, "CD001", 5));
    CHECK(cdfs_toc(&ctx, 1, toc) == 0);
    CHECK(toc[2] == 0x4100b05eu);
    CHECK(toc[99] >> 16 == 0x4103);
    printf("  %s: HD leadout FAD %u\n", gdi, toc[101] & 0xffffffu);
    cdfs_close(&ctx);
}

int main(int argc, char **argv) {
    if(argc < 2 || argc > 3) {
        fprintf(stderr, "usage: %s <scratch-dir> [real.gdi]\n", argv[0]);
        return 2;
    }
    dir = argv[1];
    test_gdi();
    test_iso();
    test_bad_gdis();
    if(argc == 3)
        test_dump(argv[2]);
    printf("cdfs_test: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
