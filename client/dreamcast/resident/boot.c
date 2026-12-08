/* client/dreamcast/resident/boot.c - the GD resident's boot part
 *
 * Runs at GD_RESIDENT_STAGE as a program the loader started. While the
 * loader is intact it can still fail back to it. Then it saves the loader,
 * copies the payload over it, and hands over to gdr_main.
 *
 * It keeps no globals: the payload's bss, where they would go, is cleared
 * here, and the stage has room only for the image.
 */

#include <stddef.h>
#include <kosload/info.h>
#include "resident.h"

/* The payload's places, from resident.ld.S (where each C name carries
 * the leading underscore of SH symbols). */
extern uint32_t gdr_low_start[], gdr_low_end[], gdr_low_load[];
extern uint32_t gdr_high_start[], gdr_high_end[], gdr_high_load[];
extern uint32_t gdr_bss_start[], gdr_bss_end[];
extern uint32_t gdr_image_end[];

/* The loader's entry header: the syscall entry at +0x08 and the info block
 * pointer at +0x0c. Syscall 15 ends the program, as in KOS's dcload. */
#define LOADER_SYSCALL  (*(int (**)(int, int))(GD_RESIDENT_LOADER + 0x08))
#define LOADER_INFO     (*(const kosload_info_t **)(GD_RESIDENT_LOADER + 0x0c))
#define LOADER_EXIT     15

static void copy_words(uint32_t *to, const uint32_t *from, const uint32_t *end) {
    while(from < end)
        *to++ = *from++;
}

/* Report code as the program's exit through the loader, which then takes
 * over again when boot_main returns. */
static int fail(int code) {
    LOADER_SYSCALL(LOADER_EXIT, code);
    return code;
}

int boot_main(void) {
    const gd_resident_params_t *params = &gdr_params;
    const kosload_info_t *info = LOADER_INFO;
    gdr_link_t link;

    if(params->magic != GD_RESIDENT_PARAMS_MAGIC || params->size < sizeof(*params) || !params->entry)
        return fail(GD_RESIDENT_ERR_PARAMS);
    if((uint32_t)info < GD_RESIDENT_LOADER || (uint32_t)info >= GD_RESIDENT_LOADER_END ||
       info->magic != KOSLOAD_INFO_MAGIC || info->size < offsetof(kosload_info_t, baud_rate) ||
       !info->console_ip || !info->host_ip)
        return fail(GD_RESIDENT_ERR_LOADER);

    /* Keep what the payload needs of the loader before it goes. */
    link.console_ip = info->console_ip;
    link.host_ip = info->host_ip;
    link.console_port = info->console_port;
    link.host_port = info->host_port;
    link.flags = params->flags;
    link.entry = params->entry;
    link.boot_bytes = (uint32_t)gdr_low_load - GD_RESIDENT_STAGE;

    if(link.flags & GD_RESIDENT_F_RETURN) {
        copy_words((uint32_t *)GD_RESIDENT_SAVE, (const uint32_t *)GD_RESIDENT_LOADER,
                   (const uint32_t *)GD_RESIDENT_LOADER_END);
        gdr_cache_sync(GD_RESIDENT_SAVE, GD_RESIDENT_SAVE + (GD_RESIDENT_LOADER_END - GD_RESIDENT_LOADER));
    }

    /* From here on the loader is gone: no interrupt may reach its vectors. */
    __asm__ volatile("stc sr, r0\n\tor #0xf0, r0\n\tldc r0, sr" ::: "r0");

    copy_words(gdr_low_start, gdr_low_load, gdr_low_load + (gdr_low_end - gdr_low_start));
    copy_words(gdr_high_start, gdr_high_load, gdr_high_load + (gdr_high_end - gdr_high_start));
    for(uint32_t *p = gdr_bss_start; p < gdr_bss_end; p++)
        *p = 0;
    gdr_cache_sync(GD_RESIDENT_LOW, GD_RESIDENT_HIGH_END);

    gdr_main(&link);
}
