/* client/dreamcast/resident/resident.h - the GD resident's internals */
#ifndef GD_RESIDENT_INTERNAL_H
#define GD_RESIDENT_INTERNAL_H

#include <stdint.h>
#include <kosload/gd_resident.h>

/* What the boot part reads of the loader's info block before the payload
 * overwrites it. Addresses and ports in network byte order. */
typedef struct {
    uint32_t console_ip;
    uint32_t host_ip;
    uint16_t console_port;
    uint16_t host_port;
    uint32_t flags; /* the parameter block's */
    uint32_t entry; /* the parameter block's */
    uint32_t boot_bytes; /* the boot part's size, for its checksum */
} gdr_link_t;

/* boot_entry.S */
extern gd_resident_params_t gdr_params;
void gdr_go(uint32_t entry, void (*on_return)(void)) __attribute__((noreturn));
void gdr_cache_sync(uint32_t start, uint32_t end);
void gdr_restore(void) __attribute__((noreturn));

/* resident.c: take over from the boot part and start the program. */
void gdr_main(const gdr_link_t *link) __attribute__((noreturn));
/* End the program: tell the host, and give the loader back if it can.
 * vector.S masks interrupts and moves to the exit stack, then runs
 * gdr_exit_c there. */
void gdr_exit(int code) __attribute__((noreturn));
void gdr_exit_c(int code) __attribute__((noreturn));
/* Ask the host for bytes at FAD fad, or for an area's TOC (DC19, DC24).
 * Both return the host's result: 0, or -1. */
int gdr_host_read(uint32_t fad, void *dest, uint32_t bytes);
int gdr_host_toc(uint32_t area, void *dest);

/* Set when the host asked for GD_RESIDENT_F_TRACE. gdr_trace then sends
 * the host a line: what, then a, b and c in hex. */
extern int gdr_tracing;
void gdr_trace(const char *what, uint32_t a, uint32_t b, uint32_t c);

/* vector.S */
int gdr_gd_vector(void);
void gdr_returned(void);
/* Drop the operand cache lines of [start, end) without writing them back. */
void gdr_cache_drop(uint32_t start, uint32_t end);

/* gd.c: the GD-ROM BIOS functions, by R7. */
int gd_req_cmd(int cmd, int *param);
int gd_get_cmd_stat(int id, int *stat);
void gd_exec_server(void);
void gd_init_system(void);
int gd_get_drv_stat(int *info);
void gd_g1_dma_end(void (*func)(void *), void *arg);
int gd_req_dma_trans(int id, int *param);
int gd_check_dma_trans(int id, int *size);
void gd_read_abort(int id);
void gd_reset(void);
int gd_change_data_type(int *param);

#endif /* GD_RESIDENT_INTERNAL_H */
