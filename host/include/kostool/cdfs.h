/* host/include/kostool/cdfs.h */
#ifndef KOSTOOL_CDFS_H
#define KOSTOOL_CDFS_H

#include <stddef.h>
#include <stdint.h>
#include "context.h"

/* The disc image served to the console for CDFS redirection (-i).
 *
 * An .iso is one data track of 2048-byte sectors starting at FAD 150.
 * A .gdi lists its tracks, each in its own file of 2048- or 2352-byte
 * sectors; tracks starting at LBA 45000 or later form the high-density
 * area of a GD-ROM. */

#define CDFS_SECTOR_SIZE 2048
#define CDFS_HD_LBA      45000 /* first LBA of a GD-ROM's high-density area */
#define CDFS_TOC_WORDS   102   /* 99 tracks, first, last, leadout */

/* Open path as the image served for CDFS reads: a .gdi by its extension,
 * any other file as an ISO. Returns 0, or -1 after printing why. */
int cdfs_open(kostool_context_t *ctx, const char *path);

/* Close the image; safe when none is open. */
void cdfs_close(kostool_context_t *ctx);

/* Read bytes of user data starting at the sector at FAD fad into buffer.
 * Sectors outside the image, or past the end of a track's file, read as
 * zeros. Returns 0, or -1 when no image is open or a file cannot be read;
 * the buffer is filled either way. */
int cdfs_read(kostool_context_t *ctx, uint32_t fad, uint8_t *buffer, size_t bytes);

/* Fill toc with the table of contents of an area in the BIOS's layout:
 * toc[n - 1] for track n, then first, last and leadout; unused entries are
 * 0xffffffff. Area 0 is the single-density area (an ISO's one track), area 1
 * the high-density area. Returns 0, or -1 when the image has no such area. */
int cdfs_toc(kostool_context_t *ctx, int area, uint32_t toc[CDFS_TOC_WORDS]);

#endif /* KOSTOOL_CDFS_H */
