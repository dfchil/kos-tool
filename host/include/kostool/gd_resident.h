/* host/include/kostool/gd_resident.h */
#ifndef KOSTOOL_GD_RESIDENT_H
#define KOSTOOL_GD_RESIDENT_H

#include <stdint.h>
#include "context.h"

/* The Dreamcast GD resident (docs/dreamcast-gd-games.md): with a .gdi as
 * the -i image, kos-tool uploads it with the program and starts it in
 * place of the program, so the program's GD-ROM syscalls are served from
 * the image. Set KOSTOOL_GD_RESIDENT to a dc-gd-resident.bin to use that
 * one rather than the one built into kos-tool, and KOSTOOL_GD_TRACE to have
 * the resident report the program's GD calls. */

/* True when the -i image is a .gdi, so the program needs the resident. */
int gd_resident_wanted(const kostool_context_t *ctx);

/* Upload the resident and start it, which then starts the program at
 * entry. The program's upload must have spanned [ctx->upload_first,
 * ctx->upload_end), clear of the memory the resident uses. Returns 0, or
 * -1 after printing why. */
int gd_resident_start(kostool_context_t *ctx, uint32_t entry);

/* True once kos-tool got SIGINT or SIGTERM while a program runs under the
 * resident: the program's next disc read is then answered with
 * GD_RESIDENT_QUIT, which ends it and gives the loader back. */
int gd_resident_quit_wanted(void);

#endif /* KOSTOOL_GD_RESIDENT_H */
