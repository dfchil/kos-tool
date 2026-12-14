/* host/src/gd_resident.c */
/*
 * Start a Dreamcast program under the GD resident, which serves its GD-ROM
 * syscalls from the -i GDI (docs/dreamcast-gd-games.md).
 *
 * The program is already uploaded. The resident's image goes to
 * GD_RESIDENT_STAGE with its parameter block filled in, and the loader
 * runs it there. The resident saves the loader, takes over the memory a
 * Katana game leaves free below 0x8c010000, and starts the program; when
 * the program returns it gives the loader back. Its syscalls then come to
 * the console loop as the program's would.
 */

#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kosload/gd_resident.h>
#include <kostool/gd_resident.h>
#include <kostool/transport.h>

#ifdef HAS_FIRMWARE_DC_GD_RESIDENT
extern const uint8_t firmware_dc_gd_resident_data[];
extern const uint32_t firmware_dc_gd_resident_size;
#else
static const uint8_t firmware_dc_gd_resident_data[] = {0};
static const uint32_t firmware_dc_gd_resident_size = 0;
#endif

#define PHYSICAL(a) ((a) & 0x1fffffffu)

/* Set by the first SIGINT or SIGTERM once a program runs under the resident:
 * the console loop then answers the program's next disc read with
 * GD_RESIDENT_QUIT, and the resident ends the program and gives the loader
 * back. A second signal ends kos-tool as it always did, for a program that
 * reads nothing more. */
static volatile sig_atomic_t quit_wanted;

static void on_quit_signal(int sig) {
    if(quit_wanted) {
        signal(sig, SIG_DFL);
        raise(sig);
        return;
    }
    quit_wanted = 1;
}

int gd_resident_quit_wanted(void) {
    return quit_wanted != 0;
}

int gd_resident_wanted(const kostool_context_t *ctx) {
    const char *path = ctx->iso_filename;
    size_t n;

    if(!ctx->cdfs_enabled || !path)
        return 0;
    n = strlen(path);
    return n >= 4 && path[n - 4] == '.' && tolower((unsigned char)path[n - 3]) == 'g' &&
           tolower((unsigned char)path[n - 2]) == 'd' && tolower((unsigned char)path[n - 1]) == 'i';
}

static uint8_t *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    uint8_t *data = NULL;
    long len;

    if(!f) {
        perror(path);
        return NULL;
    }
    if(fseek(f, 0, SEEK_END) == 0 && (len = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 &&
       (data = malloc((size_t)len)) != NULL && fread(data, 1, (size_t)len, f) == (size_t)len) {
        *size = (size_t)len;
    } else {
        fprintf(stderr, "%s: cannot read the GD resident\n", path);
        free(data);
        data = NULL;
    }
    fclose(f);
    return data;
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

int gd_resident_start(kostool_context_t *ctx, uint32_t entry) {
    const char *override = getenv("KOSTOOL_GD_RESIDENT");
    uint8_t *image;
    size_t size;
    int ret;

    if(ctx->console_type != CONSOLE_DC) {
        fprintf(stderr, "A .gdi image needs a Dreamcast.\n");
        return -1;
    }
    if(PHYSICAL(ctx->upload_first) < PHYSICAL(GD_RESIDENT_LOADER_END) ||
       PHYSICAL(ctx->upload_end) > PHYSICAL(GD_RESIDENT_STAGE)) {
        fprintf(stderr,
                "The program spans 0x%08x-0x%08x; under the GD resident it must lie within "
                "0x%08x-0x%08x.\n",
                ctx->upload_first, ctx->upload_end, GD_RESIDENT_LOADER_END, GD_RESIDENT_STAGE);
        return -1;
    }

    if(override) {
        image = read_file(override, &size);
        if(!image)
            return -1;
    } else {
        size = firmware_dc_gd_resident_size;
        if(!size) {
            fprintf(stderr, "This kos-tool was built without the GD resident: run make -C "
                            "client/dreamcast resident, then rebuild the host, or set "
                            "KOSTOOL_GD_RESIDENT.\n");
            return -1;
        }
        image = malloc(size);
        if(!image) {
            fprintf(stderr, "Out of memory\n");
            return -1;
        }
        memcpy(image, firmware_dc_gd_resident_data, size);
    }
    if(size < GD_RESIDENT_PARAMS_OFFSET + sizeof(gd_resident_params_t) || size > GD_RESIDENT_STAGE_SIZE) {
        fprintf(stderr, "The GD resident's image is %zu bytes, not a resident.\n", size);
        free(image);
        return -1;
    }

    uint8_t *params = image + GD_RESIDENT_PARAMS_OFFSET;
    put_le32(params + 0, GD_RESIDENT_PARAMS_MAGIC);
    put_le32(params + 4, (uint32_t)sizeof(gd_resident_params_t));
    put_le32(params + 8, entry);
    put_le32(params + 12, GD_RESIDENT_F_RETURN | (getenv("KOSTOOL_GD_TRACE") ? GD_RESIDENT_F_TRACE : 0));

    printf("GD resident: serving %s; the program starts at 0x%08x\n", ctx->iso_filename, entry);
    ret = ctx->transport->send_data(ctx, image, GD_RESIDENT_STAGE, (uint32_t)size);
    free(image);
    if(ret != 0) {
        fprintf(stderr, "Uploading the GD resident failed\n");
        return -1;
    }
    /* The resident serves the GD-ROM vector itself, so the loader's own
     * redirection stays off. */
    if(ctx->transport->execute(ctx, GD_RESIDENT_STAGE, 1, 0) != 0)
        return -1;
    signal(SIGINT, on_quit_signal);
    signal(SIGTERM, on_quit_signal);
    return 0;
}
