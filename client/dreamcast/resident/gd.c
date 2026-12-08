/* client/dreamcast/resident/gd.c - the GD-ROM BIOS functions
 *
 * The functions a Katana or KOS program calls through 0x8c0000bc, served
 * from the disc image on the host. The drive takes one request at a time,
 * as Shinobi's gdctl.c drives it.
 *
 * A read moves no data in ReqCmd. Shinobi drops the buffer's cache lines
 * after ReqCmd returns (and writes back those of an unaligned buffer),
 * expecting the drive's DMA to come later; data written before that could
 * be overwritten by a stale line. So ReqCmd only takes the request, and
 * each later ExecServer or GetCmdStat moves one chunk, reporting the
 * request busy, with the bytes moved so far, until the last chunk lands.
 * A DMA read's data goes to memory through P2, as the DMA would put it.
 *
 * Shinobi runs the server from its vertical blank interrupt too. A call
 * that comes while another one is moving data only reports.
 */

#include <string.h>
#include "resident.h"

#define CMD_PIOREAD     16
#define CMD_DMAREAD     17
#define CMD_GETTOC2     19
#define CMD_PLAY        20
#define CMD_PLAY2       21
#define CMD_PAUSE       22
#define CMD_RELEASE     23
#define CMD_INIT        24
#define CMD_SEEK        27
#define CMD_GETSCD      34
#define CMD_GET_POS     36
#define CMD_GET_VERS    40

/* GetCmdStat's request states */
#define REQUEST_FAILED  (-1)
#define REQUEST_NONE    0
#define REQUEST_RUNNING 1
#define REQUEST_DONE    2
#define REQUEST_ABORTED 4

/* A failed request's error: a sector the host could not give, or a
 * table of contents the image does not have. */
#define DRIVE_MEDIA           3
#define DRIVE_ILLEGAL_REQUEST 5

/* GetDrvStat: the drive paused, with a GD-ROM in it. */
#define DRIVE_PAUSED 1
#define DISC_GDROM   0x80

#define SECTOR_BYTES  2048
#define CHUNK_SECTORS 64 /* 128 KB: one host read per call */
#define SCD_MAX_BYTES 100

static const char version[] = "GDC Version 1.10 1999-03-31";

static struct {
    int id;
    int state;
    int err;
    uint32_t fad;   /* the next sector to read */
    uint32_t left;  /* sectors still to read */
    uint8_t *dest;  /* where they go */
    uint32_t moved; /* bytes read so far */
} req;

static int last_id;

/* Set while a call uses the network, so that a call from an interrupt
 * neither moves data nor sends a line meanwhile. */
static volatile int serving;

/* A trace line uses the network as a read does. One from a call that
 * interrupts another's network use (the vertical blank's server, say) is
 * left out, and one being sent keeps such a call out. */
static void trace(const char *what, uint32_t a, uint32_t b, uint32_t c) {
    if(serving || !gdr_tracing)
        return;
    serving = 1;
    gdr_trace(what, a, b, c);
    serving = 0;
}

/* The functions trace has reported a first call of, by R7. */
static uint32_t seen;

static void first_call(int function, uint32_t a) {
    if(seen & (1u << function))
        return;
    seen |= 1u << function;
    trace("first", (uint32_t)function, a, 0);
}

static int new_request(int state) {
    if(++last_id <= 0)
        last_id = 1;
    req.id = last_id;
    req.state = state;
    req.err = 0;
    req.moved = 0;
    return req.id;
}

/* Move the running read's next chunk. */
static void advance(void) {
    uint32_t n;

    if(req.state != REQUEST_RUNNING || serving)
        return;
    serving = 1;
    n = req.left < CHUNK_SECTORS ? req.left : CHUNK_SECTORS;
    if(gdr_host_read(req.fad, req.dest, n * SECTOR_BYTES) != 0) {
        req.state = REQUEST_FAILED;
        req.err = DRIVE_MEDIA;
    } else {
        req.fad += n;
        req.left -= n;
        req.dest += n * SECTOR_BYTES;
        req.moved += n * SECTOR_BYTES;
        if(!req.left) {
            req.state = REQUEST_DONE;
            gdr_trace("done", (uint32_t)req.id, req.fad, req.moved);
        }
    }
    serving = 0;
}

int gd_req_cmd(int cmd, int *param) {
    int id;

    trace("req", (uint32_t)cmd, param ? (uint32_t)param[0] : 0, param ? (uint32_t)param[1] : 0);
    if(req.state == REQUEST_RUNNING || serving) {
        trace("busy", (uint32_t)cmd, (uint32_t)req.id, (uint32_t)req.state);
        return 0;
    }

    switch(cmd) {
    case CMD_PIOREAD:
    case CMD_DMAREAD: {
        uint32_t buf = (uint32_t)param[2];
        if(cmd == CMD_DMAREAD)
            buf = (buf & 0x1fffffff) | 0xa0000000;
        id = new_request(param[1] > 0 ? REQUEST_RUNNING : REQUEST_DONE);
        req.fad = (uint32_t)param[0];
        req.left = param[1] > 0 ? (uint32_t)param[1] : 0;
        req.dest = (uint8_t *)buf;
        return id;
    }

    case CMD_GETTOC2:
        id = new_request(REQUEST_DONE);
        serving = 1;
        if(gdr_host_toc((uint32_t)param[0], (void *)param[1]) != 0) {
            req.state = REQUEST_FAILED;
            req.err = DRIVE_ILLEGAL_REQUEST;
        }
        serving = 0;
        return id;

    case CMD_GET_VERS:
        memcpy((void *)param[0], version, sizeof(version));
        return new_request(REQUEST_DONE);

    case CMD_GETSCD:
        /* No audio track plays: a subcode of zeros. */
        if(param[1] > 0)
            memset((void *)param[2], 0, param[1] < SCD_MAX_BYTES ? param[1] : SCD_MAX_BYTES);
        return new_request(REQUEST_DONE);

    case CMD_GET_POS:
        for(int i = 0; i < 4; i++)
            if(param[i])
                *(int *)param[i] = 0;
        return new_request(REQUEST_DONE);

    case CMD_INIT:
    case CMD_SEEK:
    case CMD_PLAY:
    case CMD_PLAY2:
    case CMD_PAUSE:
    case CMD_RELEASE:
        return new_request(REQUEST_DONE);

    default:
        /* Stream reads (28) and the rest: refused, as a busy drive would. */
        trace("refused", (uint32_t)cmd, 0, 0);
        return 0;
    }
}

/* stat: the error, an extended error, the bytes moved, and a wait count. */
int gd_get_cmd_stat(int id, int *stat) {
    first_call(1, (uint32_t)id);
    stat[0] = stat[1] = stat[2] = stat[3] = 0;
    if(!id || id != req.id)
        return REQUEST_NONE;
    advance();
    stat[0] = req.err;
    stat[2] = (int)req.moved;
    return req.state;
}

void gd_exec_server(void) {
    first_call(2, 0);
    advance();
}

void gd_init_system(void) {
    first_call(3, 0);
    if(!serving)
        req.state = REQUEST_NONE;
}

int gd_get_drv_stat(int *info) {
    first_call(4, 0);
    info[0] = DRIVE_PAUSED;
    info[1] = DISC_GDROM;
    return 0;
}

/* The DMA end interrupt's acknowledgement. No DMA runs here, so the
 * interrupt never comes; a call still runs the callback it names. */
void gd_g1_dma_end(void (*func)(void *), void *arg) {
    first_call(5, (uint32_t)func);
    if(func)
        func(arg);
}

/* Stream transfers are not served. */
int gd_req_dma_trans(int id, int *param) {
    first_call(6, (uint32_t)id);
    (void)id;
    (void)param;
    return -1;
}

int gd_check_dma_trans(int id, int *size) {
    first_call(7, (uint32_t)id);
    (void)id;
    if(size)
        *size = 0;
    return -1;
}

void gd_read_abort(int id) {
    first_call(8, (uint32_t)id);
    if(id == req.id && req.state == REQUEST_RUNNING && !serving)
        req.state = REQUEST_ABORTED;
}

void gd_reset(void) {
    first_call(9, 0);
    gd_init_system();
}

int gd_change_data_type(int *param) {
    first_call(10, param ? (uint32_t)param[0] : 0);
    (void)param;
    return 0;
}
