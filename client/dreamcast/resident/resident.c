/* client/dreamcast/resident/resident.c - the GD resident's takeover and exit
 *
 * gdr_main takes over from the boot part: it starts the adapter the loader
 * used, with the loader's addresses, finds the host's MAC, puts IP.BIN's
 * header where the boot ROM would, points the GD-ROM vector at the
 * resident, and starts the program. gdr_exit ends it: it quiets the
 * hardware the program used, tells the host, and gives the loader back
 * where the boot part saved it. A game overwrites that copy and the boot
 * part, so the resident also keeps both in a file with the host, and reads
 * them back when they no longer checksum.
 *
 * The rest stands in for the loader's display, DHCP and target services,
 * which the shared network code calls.
 */

#include <string.h>
#include <kosload/protocol.h>
#include <kosload/version.h>
#include <kosload/net_adapter.h>
#include <kosload/net_stack.h>
#include <kosload/commands.h>
#include <kosload/display.h>
#include <kosload/target.h>
#include "packet.h"
#include "resident.h"

#define P2(a) ((a) + 0x20000000)
#define REG(a) (*(volatile uint32_t *)(a))
#define GD_VECTOR (*(volatile uint32_t *)0x8c0000bc)
#define LOADER_BYTES (GD_RESIDENT_LOADER_END - GD_RESIDENT_LOADER)
#define SAVE_CHUNK 512 /* what a write carries in its own packet */
#define ARP_TRIES 8
#define MIN_FRAME 60

/* network_syscalls.c and net.c */
extern unsigned short kosload_syscall_port;
extern unsigned int syscall_retval;
extern const unsigned char broadcast[6];
void build_send_packet(int command_len);
extern adapter_t adapter_bba;
int rtl_bb_revive(void);
void kos_syscall_wait_resident(void);
int write(int fd, const void *buf, unsigned int count);
int read(int fd, void *buf, unsigned int count);
int open(const char *pathname, int flags, int mode);
int close(int fd);
int unlink(const char *pathname);
void progexit(int ret_code);

int gdr_tracing;
static uint32_t flags;
static uint32_t boot_bytes;
static uint32_t boot_sum;
static uint32_t save_sum;
static int net_up;
static int started;    /* the program ran: its hardware needs quieting */
static int host_saved; /* the host holds the boot part and the loader */

static uint32_t checksum_words(uint32_t start, uint32_t bytes) {
    const volatile uint32_t *p = (const volatile uint32_t *)P2(start);
    uint32_t sum = 0;
    for(uint32_t i = 0; i < bytes / 4; i++)
        sum = ((sum << 5) | (sum >> 27)) ^ p[i];
    return sum;
}

/* A Katana game turns the BBA's bridge off as it starts (rtl_bb_revive).
 * Each use of the network, and each resend, first sets the adapter up
 * again if so. It sends nothing itself: a resend's request is waiting in
 * the packet buffer. gdr_trace reports the count. */
static uint32_t revivals, revivals_told;

void gdr_net_check(void) {
    if(bb == &adapter_bba && rtl_bb_revive() > 0)
        revivals++;
}

static int host_call(const char *id, uint32_t v0, uint32_t v1, uint32_t v2) {
    net_command_3int_t *command = (net_command_3int_t *)(pkt_buf + ETHER_H_LEN + IP_H_LEN + UDP_H_LEN);
    gdr_net_check();
    memcpy(command->id, id, 4);
    command->value0 = htonl(v0);
    command->value1 = htonl(v1);
    command->value2 = htonl(v2);
    build_send_packet(sizeof(*command));
    kos_syscall_wait_resident();
    return (int)syscall_retval;
}

int gdr_host_read(uint32_t fad, void *dest, uint32_t bytes) {
    int ret = host_call(NET_SYSCALL_CDFSREAD, fad, (uint32_t)dest, bytes);

    /* The host wants the run over: the program ends inside this read. */
    if(ret == GD_RESIDENT_QUIT)
        gdr_exit(0);
    return ret;
}

int gdr_host_toc(uint32_t area, void *dest) {
    return host_call(NET_SYSCALL_CDFSTOC, area, (uint32_t)dest, 0);
}

/* Ask for the host's MAC; net.c takes the reply. Each try waits a second
 * or two, by the AICA's clock. */
static int resolve_host(void) {
    __attribute__((aligned(4))) unsigned int ip;

    memset(tool_mac, 0, sizeof(tool_mac));
    for(int i = 0; i < ARP_TRIES; i++) {
        ether_header_t *ether = (ether_header_t *)pkt_buf;
        arp_header_t *arp = (arp_header_t *)(pkt_buf + ETHER_H_LEN);

        memset(pkt_buf, 0, MIN_FRAME);
        make_ether((unsigned char *)broadcast, bb->mac, ether);
        ether->type[1] = 0x06;
        arp->hw_addr_space = htons(1);
        arp->proto_addr_space = htons(0x0800);
        arp->hw_addr_len = 6;
        arp->proto_addr_len = 4;
        arp->opcode = htons(1);
        memcpy(arp->hw_sender, bb->mac, 6);
        ip = htonl(our_ip);
        memcpy(arp->proto_sender, &ip, 4);
        ip = htonl(tool_ip);
        memcpy(arp->proto_target, &ip, 4);

        bb->start();
        bb->tx(pkt_buf, MIN_FRAME);
        timeout_loop = 1;
        bb->loop(false);
        timeout_loop = 0;
        for(int b = 0; b < 6; b++)
            if(tool_mac[b])
                return 0;
    }
    return -1;
}

static char *put_hex(char *p, uint32_t v) {
    *p++ = ' ';
    for(int shift = 28; shift >= 0; shift -= 4)
        *p++ = "0123456789abcdef"[(v >> shift) & 0xf];
    return p;
}

void gdr_trace(const char *what, uint32_t a, uint32_t b, uint32_t c) {
    char line[64], *p = line;

    if(!gdr_tracing || !net_up)
        return;
    gdr_net_check();
    if(revivals != revivals_told) {
        revivals_told = revivals;
        gdr_trace("revived", revivals, 0, 0);
    }
    memcpy(p, "gdr ", 4);
    p += 4;
    while(*what && p < line + 24)
        *p++ = *what++;
    p = put_hex(p, a);
    p = put_hex(p, b);
    p = put_hex(p, c);
    *p++ = '\n';
    write(1, line, (unsigned int)(p - line));
}

/* The header's write, through vector.S's wrapper. */
int gdr_write_c(int fd, const void *buf, unsigned int count) {
    gdr_net_check();
    return write(fd, buf, count);
}

/* ===== The loader's image and the boot part, kept with the host ===== */

static int host_put(int fd, uint32_t from, uint32_t bytes) {
    while(bytes) {
        uint32_t n = bytes < SAVE_CHUNK ? bytes : SAVE_CHUNK;

        gdr_net_check();
        if(write(fd, (const void *)P2(from), n) != (int)n)
            return -1;
        from += n;
        bytes -= n;
    }
    return 0;
}

/* Write both to GD_RESIDENT_SAVE_FILE, in pieces a write carries in its own
 * packet. Without the file the exit still works for a program that leaves
 * the top of memory alone. */
static void save_to_host(void) {
    int fd;

    gdr_net_check();
    fd = open(GD_RESIDENT_SAVE_FILE, KOS_O_WRONLY | KOS_O_CREAT | KOS_O_TRUNC, 0644);
    if(fd < 0)
        return;
    host_saved = host_put(fd, GD_RESIDENT_STAGE, boot_bytes) == 0 &&
                 host_put(fd, GD_RESIDENT_SAVE, LOADER_BYTES) == 0;
    gdr_net_check();
    close(fd);
}

/* Read both back through P2. The program may have left dirty cache lines
 * for these addresses, which must not be written over the data later: drop
 * them first. */
static void read_from_host(void) {
    int fd;

    gdr_cache_drop(GD_RESIDENT_STAGE, GD_RESIDENT_STAGE + boot_bytes);
    gdr_cache_drop(GD_RESIDENT_SAVE, GD_RESIDENT_SAVE + LOADER_BYTES);
    gdr_net_check();
    fd = open(GD_RESIDENT_SAVE_FILE, 0, 0);
    if(fd < 0)
        return;
    gdr_net_check();
    read(fd, (void *)P2(GD_RESIDENT_STAGE), boot_bytes);
    gdr_net_check();
    read(fd, (void *)P2(GD_RESIDENT_SAVE), LOADER_BYTES);
    gdr_net_check();
    close(fd);
}

static int saved_whole(void) {
    return checksum_words(GD_RESIDENT_SAVE, LOADER_BYTES) == save_sum &&
           checksum_words(GD_RESIDENT_STAGE, boot_bytes) == boot_sum;
}

/* ===== The hardware a program leaves running ===== */

/* Wait for room in the G2 bus's FIFO, as KOS does before a write to the
 * AICA. */
static void g2_fifo_wait(void) {
    for(int i = 0; i < 0x1800; i++)
        if(!(REG(0xa05f688c) & 0x11))
            break;
}

/* A program that returns has shut its hardware down. One the resident ends
 * from inside a disc read has not: the loader would start with the game's
 * interrupts and DMA armed, and its sound playing on. So mask every Holly
 * interrupt, stop the DMA channels, hold the AICA's CPU in reset with every
 * channel keyed off, and reset the PVR, as KOS does when it shuts down. */
static void quiet_hardware(void) {
    for(uint32_t a = 0xa05f6910; a <= 0xa05f6930; a += 0x10) {
        REG(a) = 0;
        REG(a + 4) = 0;
        REG(a + 8) = 0;
    }
    for(uint32_t n = 0; n < 4; n++) {
        REG(0xa05f7814 + n * 0x20) = 0; /* G2 DMA n: off */
        REG(0xa05f7818 + n * 0x20) = 0;
    }
    REG(0xa05f6c14) = 0;  /* Maple DMA: off */
    REG(0xffa0002c) &= ~1u; /* the SH-4's channel 2, the PVR's: off */

    g2_fifo_wait();
    REG(0xa0702c00) |= 1; /* the AICA's CPU: in reset */
    for(uint32_t ch = 0; ch < 64; ch++) {
        g2_fifo_wait();
        REG(0xa0700000 + ch * 0x80) = 0x8000;        /* key off */
        g2_fifo_wait();
        REG(0xa0700000 + ch * 0x80 + 0x14) = 0x1f;   /* released at once */
    }

    REG(0xa05f8008) = 0xffffffff; /* the PVR: reset, then released */
    REG(0xa05f8008) = 0;
}

void gdr_main(const gdr_link_t *link) {
    uint32_t entry = link->entry;

    flags = link->flags;
    gdr_tracing = (flags & GD_RESIDENT_F_TRACE) != 0;
    boot_bytes = link->boot_bytes;
    our_ip = ntohl(link->console_ip);
    tool_ip = ntohl(link->host_ip);
    tool_port = ntohs(link->host_port);
    if(link->console_port)
        kosload_syscall_port = ntohs(link->console_port);
    tool_version = (KOSLOAD_VERSION_MAJOR << 16) | (KOSLOAD_VERSION_MINOR << 8) | KOSLOAD_VERSION_PATCH;
    if(flags & GD_RESIDENT_F_RETURN) {
        save_sum = checksum_words(GD_RESIDENT_SAVE, GD_RESIDENT_LOADER_END - GD_RESIDENT_LOADER);
        boot_sum = checksum_words(GD_RESIDENT_STAGE, boot_bytes);
    }

    if(adapter_detect() < 0)
        gdr_exit(GD_RESIDENT_ERR_ADAPTER);
    if(resolve_host() < 0)
        gdr_exit(GD_RESIDENT_ERR_HOST);
    net_up = 1;
    if(flags & GD_RESIDENT_F_RETURN)
        save_to_host();

    /* IP.BIN's first sector, through P2, then its head where the boot ROM
     * puts it: the header with the app-root record, and the network
     * library's record after it. */
    if(gdr_host_read(GD_RESIDENT_IP_FAD, (void *)P2(GD_RESIDENT_SCRATCH), 2048) != 0)
        gdr_exit(GD_RESIDENT_ERR_IP_BIN);
    memcpy((void *)GD_RESIDENT_IP_BIN, (void *)P2(GD_RESIDENT_SCRATCH), GD_RESIDENT_IP_BYTES);
    GD_VECTOR = (uint32_t)gdr_gd_vector;
    gdr_cache_sync(GD_RESIDENT_IP_BIN, GD_RESIDENT_IP_BIN + GD_RESIDENT_IP_BYTES);
    gdr_cache_sync((uint32_t)&GD_VECTOR, (uint32_t)&GD_VECTOR + 4);

    gdr_trace("start", entry, GD_VECTOR, 0);
    started = 1;
    gdr_go(entry, gdr_returned);
}

/* gdr_exit (vector.S) comes here with interrupts masked, on the exit stack.
 * The loader comes back where its copy and the boot part, which holds
 * gdr_restore, checksum as at the start: as the program left them, or as
 * read back from the host. gdr_restore is entered through P2, so no
 * instruction cache line of the staging area takes part. */
void gdr_exit_c(int code) {
    int back = 0;

    if(started)
        quiet_hardware();
    if(flags & GD_RESIDENT_F_RETURN) {
        if(host_saved && !saved_whole())
            read_from_host();
        back = saved_whole();
    }
    if(host_saved) {
        gdr_net_check();
        unlink(GD_RESIDENT_SAVE_FILE);
    }
    if(net_up)
        progexit(code);
    if(back)
        ((void (*)(void))P2((uint32_t)gdr_restore))();
    for(;;)
        ;
}

/* ===== What the shared network code expects of the loader ===== */

volatile bool booted = true;
volatile bool running = true;
volatile bool receiving = false;
unsigned int dhcp_attempts = 0;
unsigned int global_bg_color = 0;
volatile unsigned int installed_adapter = 0;

/* Holly's system mode: the hardware type in bits 4-7, as the loader's
 * target.c reads it. */
int dc_hardware_type(void) {
    return (int)((*(volatile uint32_t *)0xa05f74b0 >> 4) & 0x0f);
}

void clear_lines(int y, int height, unsigned int color) {
    (void)y;
    (void)height;
    (void)color;
}

void disp_info(void) {
}

void disp_status(const char *status) {
    (void)status;
}

void disp_dhcp_attempts_count(void) {
}

void disp_dhcp_next_attempt(unsigned int time_left) {
    (void)time_left;
}

void draw_string(int x, int y, const char *str, unsigned int color) {
    (void)x;
    (void)y;
    (void)str;
    (void)color;
}

bool screensaver_wake(void) {
    return false;
}

void screensaver_poll(void) {
}

void dhcp_tick(void) {
}

void dhcp_poll(void) {
}

/* The AICA's clock, in seconds: the only timer the resident uses, and only
 * before the program starts. */
static uint64_t rtc_seconds(void) {
    volatile uint32_t *const high = (volatile uint32_t *)0xa0710000;
    volatile uint32_t *const low = (volatile uint32_t *)0xa0710004;
    uint32_t h1, l, h2;
    do {
        h1 = *high & 0xffff;
        l = *low & 0xffff;
        h2 = *high & 0xffff;
    } while(h1 != h2);
    return ((uint64_t)h1 << 16) | l;
}

static uint32_t ram_size(void) {
    return 16u << 20;
}

static const target_ops_t resident_target = {
    .name = "GD resident",
    .get_ticks = rtc_seconds,
    .ticks_per_second = 1,
    .detect_ram_size = ram_size,
};

const target_ops_t *target_get_ops(void) {
    return &resident_target;
}
