/* examples/gd-resident-test/main.c */
/*
 * gd-resident-test - the Dreamcast GD resident's GD-ROM functions
 *
 * Calls the GD-ROM vector at 0x8c0000bc as Shinobi's gdctl.c does, against
 * the disc make_gdi writes, and checks every byte it reads. It reports
 * through the resident's header and returns the number of failures, so the
 * resident gives the loader back.
 *
 *   kos-tool -t <ip> -x gd-resident-test.elf -i <build>/gd-resident-test/disc.gdi
 *
 * Expected output has "N passed, 0 failed", and the program's exit code is
 * 0.
 *
 * After its checks it ends as a game ends. It writes over the top of
 * memory, where the resident's boot part and the loader's saved image lie,
 * and then reads the disc for some 20 seconds. Left alone it returns, and
 * the resident has to read both back from the host to give the loader
 * back. A SIGINT or SIGTERM to kos-tool during the reads ends it from
 * inside a read instead ("GD resident: ending the program"), as it ends a
 * game. Either way the loader must answer afterwards.
 */

#if defined(__sh__) || defined(__SH4_SINGLE__)

/* ===== The disc, as make_gdi.c writes it ===== */

#define T1_FAD (0 + 150)
#define T1_SECTORS 100
#define T2_FAD (300 + 150)
#define T2_SECTORS 50
#define T3_FAD (45000 + 150)
#define T3_SECTORS 1000

#define SECTOR 2048

static unsigned char expected_byte(unsigned fad, unsigned offset) {
    int data = (fad >= T1_FAD && fad < T1_FAD + T1_SECTORS) || (fad >= T3_FAD && fad < T3_FAD + T3_SECTORS);
    if(!data)
        return 0;
    if(offset < 3)
        return (unsigned char)(fad >> (8 * offset));
    return (unsigned char)(fad * 7 + 1);
}

/* ===== The resident's header (include/kosload/gd_resident.h) ===== */

typedef struct {
    unsigned int magic;
    unsigned int version;
    unsigned int gd_vector;
    int (*write)(int fd, const void *buf, unsigned int count);
    void (*exit)(int code);
} gd_resident_header_t;

#define RESIDENT ((const gd_resident_header_t *)0x8c004000)
#define RESIDENT_MAGIC 0x53524447
#define IP_BIN ((const unsigned char *)0x8c008000)
#define IP_BIN_BYTES 0x400
#define GD_VECTOR (*(volatile unsigned int *)0x8c0000bc)

/* ===== Output ===== */

static int slen(const char *s) {
    int n = 0;
    while(s[n])
        n++;
    return n;
}

static void print(const char *s) {
    RESIDENT->write(1, s, (unsigned)slen(s));
}

static void print_uint(unsigned v) {
    char buf[12], tmp[12];
    int i = 0, j = 0;
    do {
        tmp[i++] = (char)('0' + v % 10);
        v /= 10;
    } while(v);
    while(i)
        buf[j++] = tmp[--i];
    buf[j] = 0;
    print(buf);
}

static void print_hex(unsigned v) {
    static const char hex[] = "0123456789abcdef";
    char buf[11] = "0x";
    for(int i = 0; i < 8; i++)
        buf[2 + i] = hex[(v >> (28 - 4 * i)) & 0xf];
    buf[10] = 0;
    print(buf);
}

static int passed, failed;

static void check(const char *name, int ok) {
    print(ok ? "  ok    " : "  FAIL  ");
    print(name);
    print("\n");
    if(ok)
        passed++;
    else
        failed++;
}

/* ===== The GD-ROM vector, as gdc_lib.src calls it ===== */

#define GD_REQ_CMD 0
#define GD_GET_CMD_STAT 1
#define GD_EXEC_SERVER 2
#define GD_INIT_SYSTEM 3
#define GD_GET_DRV_STAT 4
#define GD_READ_ABORT 8

#define CMD_PIOREAD 16
#define CMD_DMAREAD 17
#define CMD_GETTOC2 19
#define CMD_INIT 24
#define CMD_DMAREAD_STREAM 28
#define CMD_GET_VERS 40

#define STATE_BUSY 1
#define STATE_DONE 2
#define STATE_ABORTED 4

typedef int (*gd_fn_t)(int, int, int, int);

static int gd(int a, int b, int function) {
    return (*(gd_fn_t *)0x8c0000bc)(a, b, 0, function);
}

static int req(int cmd, int *param) {
    return gd(cmd, (int)param, GD_REQ_CMD);
}

/* Poll as gdFsWaitCompleteReq does. busy counts the polls that saw the
 * request running, and rising whether its byte count only ever grew. */
static int wait_for(int id, int *stat, int *busy, int *rising) {
    int state, last = -1;
    *busy = 0;
    *rising = 1;
    for(int polls = 0; polls < 100000; polls++) {
        gd(0, 0, GD_EXEC_SERVER);
        state = gd(id, (int)stat, GD_GET_CMD_STAT);
        if(state != STATE_BUSY)
            return state;
        (*busy)++;
        if(stat[2] <= last)
            *rising = 0;
        last = stat[2];
    }
    return -2;
}

/* ===== Memory and cache ===== */

#define P1(a) (((unsigned)(a) & 0x1fffffff) | 0x80000000)
#define P2(a) (((unsigned)(a) & 0x1fffffff) | 0xa0000000)
#define PHYS(a) ((unsigned)(a) & 0x1fffffff)

#define BUF ((unsigned char *)0x8c200000)
#define BUF2 ((unsigned char *)0x8c300000)

/* The loader starts a program with the caches off; KOS and Katana turn
 * them on at their start, copy-back, as here. CCR may only be written from
 * P2, so the call goes through P2. */
static void __attribute__((noinline)) caches_on_from_p2(void) {
    *(volatile unsigned *)0xff00001c = 0x0000090d;
    __asm__ volatile("nop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop");
}

static void caches_on(void) {
    ((void (*)(void))P2(caches_on_from_p2))();
}

static unsigned get_fpscr(void) {
    unsigned v;
    __asm__ volatile("sts fpscr, %0" : "=r"(v));
    return v;
}

static void set_fpscr(unsigned v) {
    __asm__ volatile("lds %0, fpscr" : : "r"(v));
}

static void fill(unsigned char *p, unsigned n, unsigned char v) {
    while(n--)
        *p++ = v;
}

/* What gdc_read does after ReqCmd: drop the buffer's lines, or for a buffer
 * that starts inside a line, write them back first. */
static void drop_lines(void *buf, unsigned n) {
    unsigned a = (unsigned)buf & ~31u, end = (unsigned)buf + n;
    if(((unsigned)buf & 31) == 0)
        for(; a < end; a += 32)
            __asm__ volatile("ocbi @%0" : : "r"(a) : "memory");
    else
        for(; a < end; a += 32)
            __asm__ volatile("ocbp @%0" : : "r"(a) : "memory");
}

/* The index of the first sector of n from fad that differs, or -1. */
static int first_bad(const unsigned char *buf, unsigned fad, unsigned n) {
    for(unsigned s = 0; s < n; s++)
        for(unsigned i = 0; i < SECTOR; i++)
            if(buf[s * SECTOR + i] != expected_byte(fad + s, i))
                return (int)s;
    return -1;
}

static int read_ok(const char *name, const unsigned char *buf, unsigned fad, unsigned n) {
    int bad = first_bad(buf, fad, n);
    if(bad >= 0) {
        print("        sector at FAD ");
        print_uint(fad + (unsigned)bad);
        print(" differs\n");
    }
    check(name, bad < 0);
    return bad < 0;
}

/* ===== Tests ===== */

static void test_takeover(void) {
    int ok = 1;
    check("the vector at 0x8c0000bc is the resident's", GD_VECTOR == RESIDENT->gd_vector);
    for(unsigned i = 0; i < IP_BIN_BYTES; i++)
        if(IP_BIN[i] != expected_byte(T3_FAD, i))
            ok = 0;
    check("IP.BIN's head is at 0x8c008000", ok);
}

static void test_drive(void) {
    int param[4] = {0}, stat[4], info[2] = {0}, busy, rising, id;
    char version[32];

    gd(0, 0, GD_INIT_SYSTEM);
    id = req(CMD_INIT, 0);
    check("INIT is taken", id > 0);
    check("INIT completes", wait_for(id, stat, &busy, &rising) == STATE_DONE);

    check("drive status: GetDrvStat returns 0", gd((int)info, 0, GD_GET_DRV_STAT) == 0);
    check("drive status: a GD-ROM", info[1] == 0x80);

    fill((unsigned char *)version, sizeof(version), 0);
    param[0] = (int)version;
    id = req(CMD_GET_VERS, param);
    check("GET_VERS completes", id > 0 && wait_for(id, stat, &busy, &rising) == STATE_DONE);
    check("the version reads 1.10", version[12] == '1' && version[13] == '.' && version[14] == '1' && version[15] == '0');
}

static void test_toc(void) {
    static unsigned toc[102] __attribute__((aligned(32)));
    int param[2], stat[4], busy, rising, id, ok;

    fill((unsigned char *)toc, sizeof(toc), 0);
    param[0] = 1;
    param[1] = (int)toc;
    id = req(CMD_GETTOC2, param);
    check("high-density TOC completes", id > 0 && wait_for(id, stat, &busy, &rising) == STATE_DONE);
    ok = toc[0] == 0xffffffff && toc[1] == 0xffffffff && toc[2] == (0x41000000u | T3_FAD) && toc[3] == 0xffffffff &&
         toc[99] == 0x41030000 && toc[100] == 0x41030000 && toc[101] == (0x41000000u | (T3_FAD + T3_SECTORS));
    check("high-density TOC: track 3 at FAD 45150", ok);
    if(!ok) {
        print("        ");
        print_hex(toc[2]);
        print(" ");
        print_hex(toc[99]);
        print(" ");
        print_hex(toc[101]);
        print("\n");
    }

    fill((unsigned char *)toc, sizeof(toc), 0);
    param[0] = 0;
    id = req(CMD_GETTOC2, param);
    check("single-density TOC completes", id > 0 && wait_for(id, stat, &busy, &rising) == STATE_DONE);
    check("single-density TOC: a data and an audio track",
          toc[0] == (0x41000000u | T1_FAD) && toc[1] == (0x01000000u | T2_FAD) && toc[2] == 0xffffffff &&
              toc[99] == 0x41010000 && toc[100] == 0x01020000 && toc[101] == (0x01000000u | (T2_FAD + T2_SECTORS)));
}

static void test_reads(void) {
    int param[4], stat[4], busy, rising, id, state;

    /* PIO: Shinobi passes the buffer through P2. */
    param[0] = T3_FAD;
    param[1] = 1;
    param[2] = (int)P2(BUF);
    param[3] = 0;
    id = req(CMD_PIOREAD, param);
    state = id > 0 ? wait_for(id, stat, &busy, &rising) : -3;
    check("PIO read of one sector completes", state == STATE_DONE && stat[2] == SECTOR);
    read_ok("PIO read: the sector's bytes", (const unsigned char *)P2(BUF), T3_FAD, 1);

    /* DMA over dirty cache lines: the lines must not land after the data. */
    fill(BUF, 300 * SECTOR, 0xaa);
    param[0] = T3_FAD + 50;
    param[1] = 300;
    param[2] = (int)PHYS(BUF);
    id = req(CMD_DMAREAD, param);
    if(id > 0)
        drop_lines(BUF, 300 * SECTOR);
    state = id > 0 ? wait_for(id, stat, &busy, &rising) : -3;
    check("DMA read of 300 sectors completes", state == STATE_DONE && stat[2] == 300 * SECTOR);
    check("DMA read: reported busy, with a growing byte count", busy > 0 && rising);
    read_ok("DMA read: 300 sectors' bytes, through the cache", BUF, T3_FAD + 50, 300);

    /* DMA to a buffer that starts inside a line: Shinobi writes the lines
     * back, then drops them. The bytes around the buffer stay. */
    fill(BUF2, 5 * SECTOR + 64, 0xaa);
    param[0] = T3_FAD + 10;
    param[1] = 5;
    param[2] = (int)PHYS(BUF2 + 8);
    id = req(CMD_DMAREAD, param);
    if(id > 0)
        drop_lines(BUF2 + 8, 5 * SECTOR);
    state = id > 0 ? wait_for(id, stat, &busy, &rising) : -3;
    check("DMA read to an unaligned buffer completes", state == STATE_DONE);
    read_ok("DMA read to an unaligned buffer: its bytes", BUF2 + 8, T3_FAD + 10, 5);
    check("DMA read to an unaligned buffer: its neighbours kept",
          BUF2[0] == 0xaa && BUF2[7] == 0xaa && BUF2[8 + 5 * SECTOR] == 0xaa && BUF2[8 + 5 * SECTOR + 23] == 0xaa);

    /* Past the end of track 3, in the gap after track 1, in the audio. */
    param[0] = T3_FAD + T3_SECTORS - 10;
    param[1] = 20;
    param[2] = (int)P2(BUF);
    id = req(CMD_PIOREAD, param);
    state = id > 0 ? wait_for(id, stat, &busy, &rising) : -3;
    check("a read past the disc's end completes", state == STATE_DONE);
    read_ok("a read past the disc's end: data, then zeros", (const unsigned char *)P2(BUF), T3_FAD + T3_SECTORS - 10, 20);

    param[0] = T1_FAD + T1_SECTORS - 2;
    param[1] = 4;
    id = req(CMD_PIOREAD, param);
    state = id > 0 ? wait_for(id, stat, &busy, &rising) : -3;
    read_ok("a read into the gap after track 1: zeros", (const unsigned char *)P2(BUF), T1_FAD + T1_SECTORS - 2, 4);

    param[0] = T2_FAD;
    param[1] = 2;
    id = req(CMD_PIOREAD, param);
    state = id > 0 ? wait_for(id, stat, &busy, &rising) : -3;
    read_ok("a read of the audio track: zeros", (const unsigned char *)P2(BUF), T2_FAD, 2);
}

/* A Katana game's syExtChkInit turns the BBA's GAPS bridge off and masks
 * its interrupt as it starts. The resident must set the adapter up again
 * before its next request, or the read below never ends. */
static void test_bridge_off(void) {
    int param[4], stat[4], busy, rising, id;

    *(volatile unsigned *)0xa1001414 = 0;
    *(volatile unsigned *)0xa1001418 = 0x5a14a500;
    param[0] = T3_FAD + 5;
    param[1] = 2;
    param[2] = (int)P2(BUF);
    param[3] = 0;
    id = req(CMD_PIOREAD, param);
    check("the BBA's bridge turned off: a read is taken", id > 0);
    check("the BBA's bridge turned off: the read completes",
          id > 0 && wait_for(id, stat, &busy, &rising) == 2);
    read_ok("the BBA's bridge turned off: its bytes", (unsigned char *)P2(BUF), T3_FAD + 5, 2);
}

/* A GD call runs the resident with its own FPSCR, and gives the caller's
 * back: round to zero here, where the resident rounds to nearest. */
static void test_fpscr(void) {
    int param[4], stat[4], busy, rising, id;
    unsigned before = get_fpscr(), after;

    set_fpscr(before | 1);
    param[0] = T3_FAD;
    param[1] = 70;
    param[2] = (int)P2(BUF);
    param[3] = 0;
    id = req(CMD_PIOREAD, param);
    if(id > 0)
        wait_for(id, stat, &busy, &rising);
    after = get_fpscr();
    set_fpscr(before);
    check("a GD call keeps the caller's FPSCR", id > 0 && after == (before | 1));
}

/* FR0-FR15 from w, then the other bank's from w + 16, and back the same
 * way. An FMOV.S under FPSCR.SZ 0 moves a word's bits as they are. The
 * program holds no float, so GCC keeps nothing in these registers, and the
 * asms name no clobber: one would have GCC put FR12-FR15 back. */
#define FPU_IN(n) "fmov.s @%0+, fr" #n "\n\t"
#define FPU_OUT(n) "fmov.s fr" #n ", @%0\n\tadd #4, %0\n\t"
#define FPU_BANK(op) \
    op(0) op(1) op(2) op(3) op(4) op(5) op(6) op(7) op(8) op(9) op(10) op(11) op(12) op(13) op(14) op(15)

static void __attribute__((noinline)) fpu_load(const unsigned *w) {
    __asm__ volatile(FPU_BANK(FPU_IN) "frchg\n\t" FPU_BANK(FPU_IN) "frchg" : "+r"(w) : : "memory");
}

static void __attribute__((noinline)) fpu_store(unsigned *w) {
    __asm__ volatile(FPU_BANK(FPU_OUT) "frchg\n\t" FPU_BANK(FPU_OUT) "frchg" : "+r"(w) : : "memory");
}

#define FPSCR_FR 0x200000

/* The boot ROM's GD functions use no FPU register, so a game counts on all
 * of them across a call: Ninja keeps its current matrix in the back bank,
 * and a port may call with FPSCR.FR set, where the back bank is bank 0. The
 * resident's copies move data through bank 0's FR0-FR7. */
static void test_fpu_registers(void) {
    static const char *const names[2] = {
        "reads keep both banks' FPU registers, FPSCR.FR clear",
        "reads keep both banks' FPU registers, FPSCR.FR set",
    };
    unsigned before[32], after[32];
    int param[4], stat[4], busy, rising, id, state;
    unsigned fpscr = get_fpscr();

    for(int fr = 0; fr < 2; fr++) {
        int bad = -1, done = 1;

        /* quiet and signalling NaNs, infinities and plain values */
        for(unsigned i = 0; i < 32; i++)
            before[i] = (i & 1 ? 0xffa00000u : 0x7f800000u) + i * 0x00010203u + (unsigned)fr;
        set_fpscr(fr ? fpscr | FPSCR_FR : fpscr & ~FPSCR_FR);
        fpu_load(before);

        param[0] = T3_FAD;
        param[1] = 70;
        param[2] = (int)P2(BUF);
        param[3] = 0;
        id = req(CMD_PIOREAD, param);
        state = id > 0 ? wait_for(id, stat, &busy, &rising) : -3;
        done = done && state == STATE_DONE;
        param[2] = (int)PHYS(BUF2);
        id = req(CMD_DMAREAD, param);
        if(id > 0)
            drop_lines(BUF2, 70 * SECTOR);
        state = id > 0 ? wait_for(id, stat, &busy, &rising) : -3;
        done = done && state == STATE_DONE;

        fpu_store(after);
        set_fpscr(fpscr);
        for(int i = 31; i >= 0; i--)
            if(after[i] != before[i])
                bad = i;
        if(bad >= 0) {
            print("        word ");
            print_uint((unsigned)bad);
            print(" of 32 (the front bank's 16, then the back bank's): ");
            print_hex(before[bad]);
            print(" came back ");
            print_hex(after[bad]);
            print("\n");
        }
        check(names[fr], done && bad < 0);
    }
}

static void test_refusals(void) {
    int param[4], stat[4], busy, rising, id, other;

    param[0] = T3_FAD;
    param[1] = 10;
    check("a stream read is refused", req(CMD_DMAREAD_STREAM, param) == 0);

    param[0] = T3_FAD;
    param[1] = 200;
    param[2] = (int)PHYS(BUF);
    param[3] = 0;
    id = req(CMD_DMAREAD, param);
    other = req(CMD_INIT, 0);
    check("a second request while a read runs is refused", id > 0 && other == 0);
    gd(id, 0, GD_READ_ABORT);
    check("an aborted read reports aborted", gd(id, (int)stat, GD_GET_CMD_STAT) == STATE_ABORTED);
    id = req(CMD_INIT, 0);
    check("after the abort a request is taken", id > 0 && wait_for(id, stat, &busy, &rising) == STATE_DONE);
}

/* ===== Ending as a game does ===== */

#define TOP_OF_MEMORY ((unsigned char *)0x8cfe0000) /* GD_RESIDENT_STAGE */
#define TOP_BYTES 0x1b400 /* through the save area's end */
#define END_READS 600

/* A game takes the top of memory for itself. Write over it through the
 * cache, which leaves dirty lines the exit must not let land on what it
 * reads back. Then keep the drive busy: each read is a chance for the host
 * to end the program. */
static void end_as_a_game(void) {
    int param[4], stat[4], busy, rising;

    fill(TOP_OF_MEMORY, TOP_BYTES, 0x5a);
    print("the top of memory is overwritten; reading until the host ends the run\n");
    for(int i = 0; i < END_READS; i++) {
        param[0] = T3_FAD + (i % 8) * 64;
        param[1] = 64;
        param[2] = (int)PHYS(BUF);
        param[3] = 0;
        int id = req(CMD_DMAREAD, param);
        if(id <= 0 || wait_for(id, stat, &busy, &rising) != STATE_DONE) {
            print("a read failed while waiting for the end\n");
            failed++;
            return;
        }
    }
    print("the host did not end the run: returning\n");
}

int start(void) __attribute__((section(".text.start")));
int start(void) {
    if(RESIDENT->magic != RESIDENT_MAGIC)
        return 0x7e01; /* not under the resident: no way to print */

    /* The upload carries no bss, and nothing clears it: the counters start
     * at whatever the RAM held. */
    passed = 0;
    failed = 0;
    caches_on();
    print("\n=== GD resident test ===\n");
    test_takeover();
    test_drive();
    test_toc();
    test_reads();
    test_fpscr();
    test_fpu_registers();
    test_bridge_off();
    test_refusals();
    print_uint((unsigned)passed);
    print(" passed, ");
    print_uint((unsigned)failed);
    print(" failed\n");
    end_as_a_game();
    return failed;
}

#endif
