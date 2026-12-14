/* include/kosload/gd_resident.h */
/*
 * The Dreamcast GD resident: a program kos-tool uploads with a GD-ROM game
 * and runs in place of the loader, so the game's GD-ROM syscalls are served
 * from a disc image on the host. docs/dreamcast-gd-games.md describes it.
 *
 * Shared by the resident (client/dreamcast/resident) and the host, which
 * patches the parameter block before uploading the image. The resident's
 * linker script takes the addresses from here too: it defines
 * GD_RESIDENT_LD, which leaves out the C, and so the numbers carry no
 * suffixes.
 */

#ifndef KOSLOAD_GD_RESIDENT_H
#define KOSLOAD_GD_RESIDENT_H

#ifndef GD_RESIDENT_LD
#include <stdint.h>
#endif

/* Where the host uploads the resident's image (boot part and payload),
 * and runs it. The program must end below it. */
#define GD_RESIDENT_STAGE      0x8cfe0000
#define GD_RESIDENT_STAGE_SIZE 0x00010000

/* Where the boot part saves the loader's image, to give it back when the
 * program returns. */
#define GD_RESIDENT_SAVE       0x8cff0000
#define GD_RESIDENT_LOADER     0x8c004000
#define GD_RESIDENT_LOADER_END 0x8c00f400

/* Room for the boot part: where IP.BIN's first sector is read. */
#define GD_RESIDENT_SCRATCH    0x8cffc000

/* The resident's two windows: the memory a Katana game leaves free below
 * its stack, around IP.BIN's header and the network library's record. */
#define GD_RESIDENT_LOW        0x8c004000
#define GD_RESIDENT_LOW_END    0x8c008000
#define GD_RESIDENT_HIGH       0x8c008400
#define GD_RESIDENT_HIGH_END   0x8c00c000

/* Where the boot ROM puts IP.BIN. The resident copies the first
 * GD_RESIDENT_IP_BYTES of the disc's first high-density sector there. */
#define GD_RESIDENT_IP_BIN     0x8c008000
#define GD_RESIDENT_IP_BYTES   0x400
#define GD_RESIDENT_IP_FAD     45150

/* The stack a program starts with, as the loader and the boot ROM give it. */
#define GD_RESIDENT_STACK      0x8c00f400

/* The stack the resident ends a program on: in the middle of the memory the
 * program had, clear of the resident, the staging area and the save area,
 * which the exit may fill again from the host. */
#define GD_RESIDENT_EXIT_STACK 0x8c800000

/* The host file, in the directory its file syscalls open in, where the
 * resident keeps its boot part and the loader's image while the program
 * runs. A game overwrites both in memory; the exit reads them back. */
#define GD_RESIDENT_SAVE_FILE  "gd-resident.save"

/* What the host answers a disc read with when it wants the run over (kos-tool
 * got SIGINT or SIGTERM): the resident ends the program as if it returned 0. */
#define GD_RESIDENT_QUIT       0x51554954 /* "QUIT" */

/* The parameter block, 4 bytes into the image, after a branch over it. The
 * host fills it in. */
#define GD_RESIDENT_PARAMS_MAGIC  0x50445247 /* "GRDP" */
#define GD_RESIDENT_PARAMS_OFFSET 4

/* The program may return: save the loader and give it back. */
#define GD_RESIDENT_F_RETURN 0x1
/* Report the program's GD calls on the host's console: every request, the
 * end of each read, and the first call of each other function. */
#define GD_RESIDENT_F_TRACE 0x2

/* The header at GD_RESIDENT_LOW, through which a test program reaches the
 * resident. Its second word is not dcload's 0xdeadbeef, so KOS does not
 * take the resident for a loader. */
#define GD_RESIDENT_MAGIC   0x53524447 /* "GDRS" */
#define GD_RESIDENT_VERSION 1

/* Errors of the start, as the program's exit code. Before the takeover the
 * boot part returns them to the loader; after it, the resident sends them
 * and gives the loader back. */
#define GD_RESIDENT_ERR_PARAMS  0x6d01 /* no parameter block */
#define GD_RESIDENT_ERR_LOADER  0x6d02 /* no loader info block */
#define GD_RESIDENT_ERR_ADAPTER 0x6d03 /* the adapter did not start */
#define GD_RESIDENT_ERR_HOST    0x6d04 /* the host's MAC did not resolve */
#define GD_RESIDENT_ERR_IP_BIN  0x6d05 /* IP.BIN could not be read */

#ifndef GD_RESIDENT_LD

typedef struct {
    uint32_t magic; /* GD_RESIDENT_PARAMS_MAGIC */
    uint32_t size;  /* sizeof(gd_resident_params_t) */
    uint32_t entry; /* where the program starts, e.g. 0x8c010000 */
    uint32_t flags; /* GD_RESIDENT_F_* */
} gd_resident_params_t;

typedef struct {
    uint32_t magic;     /* GD_RESIDENT_MAGIC */
    uint32_t version;   /* GD_RESIDENT_VERSION */
    uint32_t gd_vector; /* what 0x8c0000bc holds */
    int (*write)(int fd, const void *buf, unsigned int count); /* to the host's console */
    void (*exit)(int code);                                    /* end the program */
} gd_resident_header_t;

#endif /* GD_RESIDENT_LD */

#endif /* KOSLOAD_GD_RESIDENT_H */
