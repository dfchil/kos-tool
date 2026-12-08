/* examples/gd-resident-test/make_gdi.c */
/*
 * Writes the disc gd-resident-test reads: a GDI of three tracks in raw
 * 2352-byte sectors, laid out as a GD-ROM's are.
 *
 *   make_gdi <dir>
 *
 * writes <dir>/disc.gdi and its track files. Each data sector's 2048 bytes
 * of user data come from its FAD (see pattern() here and in main.c), so the
 * test can check every byte it reads.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAW 2352
#define USER 2048

/* Track 1 (data) and track 2 (audio) in the single-density area, track 3
 * (data) where a GD-ROM's high-density area starts. Keep in step with
 * main.c. */
#define T1_LBA 0
#define T1_SECTORS 100
#define T2_LBA 300
#define T2_SECTORS 50
#define T3_LBA 45000
#define T3_SECTORS 1000

static void pattern(unsigned fad, unsigned char *user) {
    memset(user, (int)((fad * 7 + 1) & 0xff), USER);
    user[0] = (unsigned char)fad;
    user[1] = (unsigned char)(fad >> 8);
    user[2] = (unsigned char)(fad >> 16);
}

static int write_track(const char *dir, const char *name, unsigned lba, unsigned sectors, int data) {
    char path[4096];
    unsigned char raw[RAW];
    FILE *f;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "wb");
    if(!f) {
        perror(path);
        return -1;
    }
    for(unsigned i = 0; i < sectors; i++) {
        memset(raw, data ? 0 : 0x5a, RAW);
        if(data) {
            static const unsigned char sync[12] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
            memcpy(raw, sync, sizeof(sync));
            raw[15] = 1; /* mode 1 */
            pattern(lba + i + 150, raw + 16);
        }
        if(fwrite(raw, 1, RAW, f) != RAW) {
            perror(path);
            fclose(f);
            return -1;
        }
    }
    return fclose(f);
}

int main(int argc, char **argv) {
    char path[4096];
    FILE *f;

    if(argc != 2) {
        fprintf(stderr, "usage: %s <dir>\n", argv[0]);
        return 2;
    }
    if(write_track(argv[1], "track01.bin", T1_LBA, T1_SECTORS, 1) ||
       write_track(argv[1], "track02.raw", T2_LBA, T2_SECTORS, 0) ||
       write_track(argv[1], "track03.bin", T3_LBA, T3_SECTORS, 1))
        return 1;
    snprintf(path, sizeof(path), "%s/disc.gdi", argv[1]);
    f = fopen(path, "w");
    if(!f) {
        perror(path);
        return 1;
    }
    fprintf(f, "3\n1 %u 4 2352 track01.bin 0\n2 %u 0 2352 track02.raw 0\n3 %u 4 2352 track03.bin 0\n", T1_LBA,
            T2_LBA, T3_LBA);
    return fclose(f) != 0;
}
