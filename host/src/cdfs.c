/* host/src/cdfs.c */
/*
 * CDFS redirection for kostool: the disc image the console reads sectors
 * from through the cdfs_read syscall, and whose table of contents it asks
 * for through the cdfs_toc syscall.
 *
 * An ISO is served as one data track of 2048-byte sectors at FAD 150, as
 * dcload always has. A GDI is served track by track, so a GD-ROM game
 * finds its high-density area at FAD 45150 as on a real disc.
 */

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <kosload/file_compat.h>
#include <kostool/cdfs.h>

#define RAW_SECTOR_SIZE 2352
#define TRACK_MAX       99
#define PREGAP          150     /* FAD of LBA 0 */
#define READ_RUN        32      /* sectors read from a file at a time */
#define GDI_MAX_BYTES   65536

typedef struct {
    int number;
    int fd;
    int data;              /* a data track; audio sectors read as zeros */
    uint32_t lba;          /* LBA of the file's first sector */
    uint32_t sectors;      /* whole sectors in the file */
    uint32_t sector_size;  /* 2048, or 2352 for raw sectors */
} cdfs_track_t;

struct cdfs_image {
    int count;
    cdfs_track_t track[TRACK_MAX];
};

static int ends_with_gdi(const char *path) {
    size_t n = strlen(path);
    return n >= 4 && path[n - 4] == '.' && tolower((unsigned char)path[n - 3]) == 'g' &&
           tolower((unsigned char)path[n - 2]) == 'd' && tolower((unsigned char)path[n - 1]) == 'i';
}

/* Read up to len bytes at offset; returns the bytes read (short at the end
 * of the file) or -1. */
static ssize_t read_at(int fd, off_t offset, uint8_t *buf, size_t len) {
    size_t done = 0;
    if(lseek(fd, offset, SEEK_SET) == (off_t)-1)
        return -1;
    while(done < len) {
        ssize_t n = read(fd, buf + done, len - done);
        if(n < 0) {
            if(errno == EINTR)
                continue;
            return -1;
        }
        if(n == 0)
            break;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

static int open_track(cdfs_track_t *t, const char *path) {
    struct stat st;
    t->fd = open(path, O_RDONLY | O_BINARY);
    if(t->fd < 0) {
        perror(path);
        return -1;
    }
    if(fstat(t->fd, &st) < 0) {
        perror(path);
        return -1;
    }
    t->sectors = (uint32_t)((uint64_t)st.st_size / t->sector_size);
    return 0;
}

static void free_image(struct cdfs_image *img) {
    if(!img)
        return;
    for(int i = 0; i < img->count; i++)
        if(img->track[i].fd >= 0)
            close(img->track[i].fd);
    free(img);
}

/* Next whitespace-separated token of a GDI line; a file name may be quoted
 * to hold spaces. Returns NULL at the end of the line. */
static char *next_token(char **cursor) {
    char *p = *cursor, *start;
    while(*p == ' ' || *p == '\t')
        p++;
    if(!*p)
        return NULL;
    if(*p == '"') {
        start = ++p;
        while(*p && *p != '"')
            p++;
        if(!*p)
            return NULL;
    } else {
        start = p;
        while(*p && *p != ' ' && *p != '\t')
            p++;
    }
    if(*p)
        *p++ = '\0';
    *cursor = p;
    return start;
}

static int parse_uint(const char *s, uint32_t *out) {
    char *end;
    unsigned long v;
    if(!s || !isdigit((unsigned char)*s))
        return -1;
    errno = 0;
    v = strtoul(s, &end, 10);
    if(*end || errno || v > UINT32_MAX)
        return -1;
    *out = (uint32_t)v;
    return 0;
}

/* A GDI: a line with the track count, then one line per track:
 *   number  start-LBA  type (4 data, 0 audio)  sector-size  file  offset
 * File names are relative to the GDI's directory. */
static struct cdfs_image *open_gdi(const char *path) {
    struct cdfs_image *img = NULL;
    char *text = NULL, *line, *cursor, *dir_end;
    size_t dir_len;
    uint32_t count = 0;
    int fd = -1, lineno = 0;
    ssize_t len;

    fd = open(path, O_RDONLY | O_BINARY);
    if(fd < 0) {
        perror(path);
        return NULL;
    }
    text = malloc(GDI_MAX_BYTES + 1);
    img = calloc(1, sizeof(*img));
    if(!text || !img) {
        fprintf(stderr, "%s: out of memory\n", path);
        goto fail;
    }
    len = read_at(fd, 0, (uint8_t *)text, GDI_MAX_BYTES + 1);
    if(len < 0 || len > GDI_MAX_BYTES) {
        fprintf(stderr, "%s: %s\n", path, len < 0 ? strerror(errno) : "too large for a GDI");
        goto fail;
    }
    text[len] = '\0';

    dir_end = strrchr(path, '/');
#ifdef _WIN32
    {
        char *back = strrchr(path, '\\');
        if(back && (!dir_end || back > dir_end))
            dir_end = back;
    }
#endif
    dir_len = dir_end ? (size_t)(dir_end - path) + 1 : 0;

    for(cursor = text; cursor;) {
        char *p, *tok[6], *nl;
        size_t n;
        int ntok = 0;
        line = p = cursor;
        nl = strchr(cursor, '\n');
        if(nl) {
            *nl = '\0';
            cursor = nl + 1;
        } else
            cursor = NULL;
        n = strlen(line);
        lineno++;
        if(n && line[n - 1] == '\r')
            line[n - 1] = '\0';
        while(ntok < 6 && (tok[ntok] = next_token(&p)) != NULL)
            ntok++;
        if(ntok == 0)
            continue;
        if(!count) {
            if(ntok != 1 || parse_uint(tok[0], &count) || !count || count > TRACK_MAX) {
                fprintf(stderr, "%s:%d: expected the number of tracks\n", path, lineno);
                goto fail;
            }
            continue;
        }
        if(img->count == (int)count) {
            fprintf(stderr, "%s:%d: more tracks than the %u announced\n", path, lineno, count);
            goto fail;
        }

        cdfs_track_t *t = &img->track[img->count];
        uint32_t number, type, offset;
        t->fd = -1;
        if(ntok != 6 || parse_uint(tok[0], &number) || parse_uint(tok[1], &t->lba) ||
           parse_uint(tok[2], &type) || parse_uint(tok[3], &t->sector_size) ||
           parse_uint(tok[5], &offset)) {
            fprintf(stderr, "%s:%d: expected: number LBA type sector-size file offset\n", path, lineno);
            goto fail;
        }
        if(number != (uint32_t)img->count + 1 || (img->count && t->lba <= t[-1].lba) ||
           (type != 0 && type != 4) || (t->sector_size != CDFS_SECTOR_SIZE && t->sector_size != RAW_SECTOR_SIZE)) {
            fprintf(stderr, "%s:%d: track %u: unsupported number, LBA, type or sector size\n", path, lineno,
                    number);
            goto fail;
        }
        if(offset) {
            fprintf(stderr, "%s:%d: track %u: a nonzero offset is not supported\n", path, lineno, number);
            goto fail;
        }
        t->number = (int)number;
        t->data = type == 4;
        img->count++;

        char *file = tok[4];
        char *full = malloc(dir_len + strlen(file) + 1);
        if(!full) {
            fprintf(stderr, "%s: out of memory\n", path);
            goto fail;
        }
        if(file[0] == '/')
            strcpy(full, file);
        else {
            memcpy(full, path, dir_len);
            strcpy(full + dir_len, file);
        }
        int bad = open_track(t, full);
        free(full);
        if(bad)
            goto fail;
    }
    if(!count || img->count != (int)count) {
        fprintf(stderr, "%s: %d of %u tracks listed\n", path, img->count, count);
        goto fail;
    }
    close(fd);
    free(text);
    return img;

fail:
    if(fd >= 0)
        close(fd);
    free(text);
    free_image(img);
    return NULL;
}

static struct cdfs_image *open_iso(const char *path) {
    struct cdfs_image *img = calloc(1, sizeof(*img));
    if(!img) {
        fprintf(stderr, "%s: out of memory\n", path);
        return NULL;
    }
    img->count = 1;
    img->track[0] = (cdfs_track_t){.number = 1, .fd = -1, .data = 1, .sector_size = CDFS_SECTOR_SIZE};
    if(open_track(&img->track[0], path)) {
        free_image(img);
        return NULL;
    }
    return img;
}

int cdfs_open(kostool_context_t *ctx, const char *path) {
    struct cdfs_image *img = ends_with_gdi(path) ? open_gdi(path) : open_iso(path);
    if(!img)
        return -1;
    cdfs_close(ctx);
    ctx->cdfs_image = img;
    ctx->iso_filename = path;
    if(ends_with_gdi(path)) {
        const cdfs_track_t *last = &img->track[img->count - 1];
        printf("Opened GDI image %s for CDFS redirection: %d tracks", path, img->count);
        if(last->lba >= CDFS_HD_LBA)
            printf(", high-density area at FAD %u", (unsigned)(CDFS_HD_LBA + PREGAP));
        printf("\n");
    } else
        printf("Opened ISO image %s for CDFS redirection\n", path);
    return 0;
}

void cdfs_close(kostool_context_t *ctx) {
    free_image(ctx->cdfs_image);
    ctx->cdfs_image = NULL;
}

/* The track holding LBA lba: the one with the largest start at or before it. */
static const cdfs_track_t *track_at(const struct cdfs_image *img, uint32_t lba) {
    for(int i = img->count - 1; i >= 0; i--)
        if(img->track[i].lba <= lba)
            return &img->track[i];
    return NULL;
}

int cdfs_read(kostool_context_t *ctx, uint32_t fad, uint8_t *buffer, size_t bytes) {
    const struct cdfs_image *img = ctx->cdfs_image;
    uint8_t *raw = NULL;
    int result = 0;

    memset(buffer, 0, bytes);
    if(!img)
        return -1;
    while(bytes) {
        uint32_t lba = fad - PREGAP;
        const cdfs_track_t *t = fad >= PREGAP ? track_at(img, lba) : NULL;
        uint32_t index = t ? lba - t->lba : 0;
        size_t want = (bytes + CDFS_SECTOR_SIZE - 1) / CDFS_SECTOR_SIZE;
        uint32_t run = 1;

        if(t && t->data && index < t->sectors) {
            run = t->sectors - index;
            if(run > want)
                run = (uint32_t)want;
            if(run > READ_RUN)
                run = READ_RUN;
            size_t len = (size_t)run * CDFS_SECTOR_SIZE;
            if(len > bytes)
                len = bytes;
            if(t->sector_size == CDFS_SECTOR_SIZE) {
                if(read_at(t->fd, (off_t)index * CDFS_SECTOR_SIZE, buffer, len) < 0)
                    result = -1;
            } else {
                if(!raw && !(raw = malloc((size_t)READ_RUN * RAW_SECTOR_SIZE)))
                    return -1;
                ssize_t got = read_at(t->fd, (off_t)index * RAW_SECTOR_SIZE, raw, (size_t)run * RAW_SECTOR_SIZE);
                if(got < 0)
                    result = -1;
                for(uint32_t i = 0; got > 0 && i < run && (size_t)(i + 1) * RAW_SECTOR_SIZE <= (size_t)got; i++) {
                    const uint8_t *s = raw + (size_t)i * RAW_SECTOR_SIZE;
                    /* The header's mode byte: mode 2 form 1 data follows an
                     * 8-byte subheader, mode 1 data the header itself. */
                    const uint8_t *user = s + (s[15] == 2 ? 24 : 16);
                    size_t at = (size_t)i * CDFS_SECTOR_SIZE;
                    size_t n = len - at < CDFS_SECTOR_SIZE ? len - at : CDFS_SECTOR_SIZE;
                    memcpy(buffer + at, user, n);
                }
            }
        }
        size_t step = (size_t)run * CDFS_SECTOR_SIZE;
        if(step > bytes)
            step = bytes;
        buffer += step;
        bytes -= step;
        fad += run;
    }
    free(raw);
    return result;
}

int cdfs_toc(kostool_context_t *ctx, int area, uint32_t toc[CDFS_TOC_WORDS]) {
    const struct cdfs_image *img = ctx->cdfs_image;
    const cdfs_track_t *first = NULL, *last = NULL;

    for(int i = 0; i < CDFS_TOC_WORDS; i++)
        toc[i] = 0xffffffffu;
    if(!img || (area != 0 && area != 1))
        return -1;
    for(int i = 0; i < img->count; i++) {
        const cdfs_track_t *t = &img->track[i];
        if((t->lba >= CDFS_HD_LBA) != (area == 1))
            continue;
        /* control 4 for data, 0 for audio; ADR 1 */
        toc[t->number - 1] = (uint32_t)(t->data ? 0x41 : 0x01) << 24 | (t->lba + PREGAP);
        if(!first)
            first = t;
        last = t;
    }
    if(!first)
        return -1;
    toc[99] = (toc[first->number - 1] & 0xff000000u) | (uint32_t)first->number << 16;
    toc[100] = (toc[last->number - 1] & 0xff000000u) | (uint32_t)last->number << 16;
    toc[101] = (toc[last->number - 1] & 0xff000000u) | (last->lba + last->sectors + PREGAP);
    return 0;
}
