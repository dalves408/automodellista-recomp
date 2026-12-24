/* am_import (Linux / POSIX): copies Auto Modellista's game files out of the player's own copy of the disc. The same
 * program as am_import.c (Windows), without its windows: plain C99 + POSIX, no OpenSSL.
 *
 *   am_import <source> <dest_dir>                 (Setup: "PROGRESS done total" lines)
 *   am_import --prepare <source> <dest_dir>       (a launcher's setup step: "progress <0..1> <text>" lines)
 *   am_import --first-run / no arguments          (Windows asks for the disc in windows; here: usage, exit 2)
 *
 * <source> is an Xbox disc image (.iso / .xiso: a plain XISO, or a full Redump image with the game partition further
 * in) or a folder holding the disc's files (the one with default.xbe, or its parent; names are matched without regard
 * to case, as a disc's are). Every file in manifest.h is written to <dest_dir> under the manifest's exact path and
 * checked against its pinned size and SHA-256 as it is copied; nothing else is. Files already in <dest_dir> and right
 * are kept (a repair reads them instead of copying them again).
 *
 * --prepare never asks anything. The files go to a staging folder beside <dest_dir> that is swapped in at the end, so
 * a failed run never leaves a half-written game folder (what a stopped run left there is cleaned up at the next start).
 * A folder that already holds every file is kept with no copy:
 * a stamp (<dest_dir>/.am-prepared, written last) with every file unchanged says "Already built" at once; without
 * one, every file is read and checked.
 *
 * Exit codes: 0 ok, 2 source not found, 3 not an Xbox disc image, 4 not the supported Auto Modellista disc (USA),
 * 5 files missing or damaged, 6 cannot write. The last line printed before a failure says why, in words.
 *
 * Build: cc -O2 -std=gnu11 -I src tools/installer/am_import_posix.c -o am_import */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include "manifest.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#define PMAX PATH_MAX
#define SECTOR 2048ull
#define STAMP ".am-prepared"
static const unsigned long long XDVDFS_OFFSETS[] = { 0, 0x18300000ull, 0x0FD90000ull, 0x02080000ull };

typedef struct { unsigned long long sector, size; int found; } DiscFile;

static unsigned long long g_done, g_total;
static int g_have[MANIFEST_COUNT];
static DiscFile g_disc[MANIFEST_COUNT];
static char g_dest[PMAX];
static int g_img = -1;
static unsigned long long g_base;
static int g_sdk;
static const char *g_text = "Copying game files";
static char g_why[512];             /* the last failure, in words */

static void progress(void)
{
    if (g_sdk)
        printf("progress %.4f %s\n", 0.05 + 0.9 * (double)g_done / (double)(g_total ? g_total : 1), g_text);
    else
        printf("PROGRESS %llu %llu\n", g_done, g_total);
    fflush(stdout);
}

static int manifest_find(const char *rel)
{
    int i;
    for (i = 0; i < MANIFEST_COUNT; i++)
        if (strcasecmp(MANIFEST[i].path, rel) == 0) return i;
    return -1;
}

static int manifest_xbe(void) { return manifest_find("default.xbe"); }

/* <dir>/<manifest path>, exactly as the manifest spells it ('\\' becomes '/'): the game folder's own files. */
static int entry_path(const char *dir, int i, char *out)
{
    char *p;
    if (snprintf(out, PMAX, "%s/%s", dir, MANIFEST[i].path) >= PMAX) return 0;
    for (p = out + strlen(dir); *p; p++) if (*p == '\\') *p = '/';
    return 1;
}

static int is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int mkdir_p(const char *dir)
{
    char t[PMAX], *p;
    if (snprintf(t, sizeof t, "%s", dir) >= (int)sizeof t) return 0;
    for (p = t + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            if (mkdir(t, 0755) && errno != EEXIST) return 0;
            *p = '/';
        }
    if (mkdir(t, 0755) && errno != EEXIST) return 0;
    return is_dir(t);
}

static int make_dirs_for(const char *file)
{
    char dir[PMAX], *sl;
    snprintf(dir, sizeof dir, "%s", file);
    if (!(sl = strrchr(dir, '/')) || sl == dir) return 1;
    *sl = 0;
    return mkdir_p(dir);
}

/* Whole buffer read / write, retried on EINTR and short counts. */
static long rd(int fd, unsigned char *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    return (long)got;
}

static int wr(int fd, const unsigned char *buf, size_t n)
{
    while (n) {
        ssize_t w = write(fd, buf, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return 0;
        buf += w;
        n -= (size_t)w;
    }
    return 1;
}

/* ---- SHA-256 and SHA-1 (compact, after the public-domain reference code) ---------------------------------------- */
typedef struct { uint32_t h[8]; uint64_t len; unsigned char b[64]; unsigned n; } Sha;
static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,
    0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,
    0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,
    0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,
    0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
    0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void sha256_block(uint32_t *h, const unsigned char *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, k, t1, t2;
    int i;
    for (i = 0; i < 16; i++) w[i] = be32(p + 4 * i);
    for (; i < 64; i++)
        w[i] = (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10)) + w[i - 7] +
               (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 16];
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; k = h[7];
    for (i = 0; i < 64; i++) {
        t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

static void sha1_block(uint32_t *h, const unsigned char *p)
{
    uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f, k, t;
    int i;
    for (i = 0; i < 16; i++) w[i] = be32(p + 4 * i);
    for (; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (i = 0; i < 80; i++) {
        if (i < 20)      { f = (b & c) | (~b & d);            k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d;                     k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d);   k = 0x8F1BBCDC; }
        else             { f = b ^ c ^ d;                     k = 0xCA62C1D6; }
        t = ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = ROL(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

typedef void (*BlockFn)(uint32_t *, const unsigned char *);

static void sha_init(Sha *s, int sha1)
{
    static const uint32_t i256[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    static const uint32_t i1[5] = { 0x67452301,0xEFCDAB89,0x98BADCFE,0x10325476,0xC3D2E1F0 };
    memset(s, 0, sizeof *s);
    memcpy(s->h, sha1 ? i1 : i256, sha1 ? sizeof i1 : sizeof i256);
}

static void sha_feed(Sha *s, BlockFn fn, const void *data, size_t n)
{
    const unsigned char *p = (const unsigned char *)data;
    s->len += n;
    if (s->n) {
        while (n && s->n < 64) { s->b[s->n++] = *p++; n--; }
        if (s->n < 64) return;
        fn(s->h, s->b);
        s->n = 0;
    }
    for (; n >= 64; p += 64, n -= 64) fn(s->h, p);
    memcpy(s->b, p, n);
    s->n = (unsigned)n;
}

static void sha_done(Sha *s, BlockFn fn, unsigned char *out, int words)
{
    uint64_t bits = s->len * 8;
    int i;
    s->b[s->n++] = 0x80;
    if (s->n > 56) { memset(s->b + s->n, 0, 64 - s->n); fn(s->h, s->b); s->n = 0; }
    memset(s->b + s->n, 0, 56 - s->n);
    for (i = 0; i < 8; i++) s->b[56 + i] = (unsigned char)(bits >> (56 - 8 * i));
    fn(s->h, s->b);
    for (i = 0; i < words; i++) {
        out[4 * i] = (unsigned char)(s->h[i] >> 24); out[4 * i + 1] = (unsigned char)(s->h[i] >> 16);
        out[4 * i + 2] = (unsigned char)(s->h[i] >> 8); out[4 * i + 3] = (unsigned char)s->h[i];
    }
}

/* The disc's three XBEs as manifest.h has them carry extract-xiso's "media patch": one byte, a jge (0x7D) after a
 * media check turned into a jmp (0xEB). The manifest was made from such a copy, and the game was recompiled and
 * tested from it, so a clean dump of the disc (Redump d5b510ed, default.xbe SHA-1 4094e271...) gets that byte set
 * as it is copied, only where the 8 bytes around it are the disc's: the files end up the same as the manifest's,
 * and an image that already has the patch is left as it is. */
static const struct { const char *path; unsigned long long at; } k_media[] = {
    { "default.xbe", 0x16B91A }, { "update.xbe", 0x8E8C }, { "dashupdate.xbe", 0xC64E },
};
static const unsigned char k_media_clean[8] = { 0xE8, 0xCA, 0xFD, 0xFF, 0xFF, 0x85, 0xC0, 0x7D };
static int g_media_fixed;           /* the last copy_checked set the media patch's byte */

static void media_patch(int i, unsigned long long pos, unsigned char *buf, unsigned long n)
{
    int k;
    for (k = 0; k < (int)(sizeof k_media / sizeof k_media[0]); k++) {
        unsigned long long at = k_media[k].at;
        if (strcasecmp(MANIFEST[i].path, k_media[k].path) || at < pos || at + 8 > pos + n) continue;
        if (!memcmp(buf + (at - pos), k_media_clean, 8)) { buf[at - pos + 7] = 0xEB; g_media_fixed = 1; }
    }
}

/* len bytes from `in` (positioned) to entry i in g_dest, or only hashed (write 0). 1 ok and the hash matches, 0 the
 * hash or size is wrong, -1 cannot write. A clean XBE gets the media patch's byte (above). */
static int copy_checked(int in, unsigned long long len, int i, int write_it, int count)
{
    static unsigned char buf[1 << 20];
    unsigned char got[32];
    char dst[PMAX];
    int out = -1;
    unsigned long long left = len;
    Sha s;
    g_media_fixed = 0;
    sha_init(&s, 0);
    if (write_it) {
        if (!entry_path(g_dest, i, dst) || !make_dirs_for(dst)) return -1;
        out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0) return -1;
    }
    while (left) {
        size_t want = left > sizeof buf ? sizeof buf : (size_t)left;
        long n = rd(in, buf, want);
        if (n <= 0) break;
        media_patch(i, len - left, buf, (unsigned long)n);
        sha_feed(&s, sha256_block, buf, (size_t)n);
        if (out >= 0 && !wr(out, buf, (size_t)n)) { close(out); unlink(dst); return -1; }
        left -= (unsigned long long)n;
        if (count) { g_done += (unsigned long long)n; if ((g_done >> 20) != ((g_done - (unsigned long long)n) >> 20)) progress(); }
    }
    sha_done(&s, sha256_block, got, 8);
    if (out >= 0 && close(out)) { unlink(dst); return -1; }
    if (left || memcmp(got, MANIFEST[i].sha256, 32)) { if (write_it) unlink(dst); return 0; }
    return 1;
}

/* Why the disc's default.xbe is not the supported one, for the error line: its size and SHA-1 beside the retail
 * disc's, so a report says what the player has. */
#define RETAIL_DISC "Auto Modellista (USA, Japan), Redump CRC d5b510ed"
#define RETAIL_XBE_SHA1 "4094e271290350248b06af87826896ffa84f2554"   /* as on the disc; with extract-xiso's media patch c462d414... */
static char g_xbe_why[512];

static void xbe_differs(int in, unsigned long long size)
{
    static unsigned char buf[1 << 16];
    unsigned char d[20];
    char hex[41] = "unknown";
    unsigned long long left = size;
    long n;
    int k;
    Sha s;
    sha_init(&s, 1);
    while (left && (n = rd(in, buf, left > sizeof buf ? sizeof buf : (size_t)left)) > 0) {
        sha_feed(&s, sha1_block, buf, (size_t)n);
        left -= (unsigned long long)n;
    }
    sha_done(&s, sha1_block, d, 5);
    if (!left) for (k = 0; k < 20; k++) snprintf(hex + 2 * k, 3, "%02x", d[k]);
    snprintf(g_xbe_why, sizeof g_xbe_why,
             "This disc's default.xbe is not the retail one: it is %llu bytes, SHA-1 %s (the supported disc, "
             RETAIL_DISC ", has %llu bytes, SHA-1 " RETAIL_XBE_SHA1 "; extract-xiso's media patch is fine). "
             "A copy with any other patch, or with a title update, will not install: use a clean dump of the disc.",
             size, hex, MANIFEST[manifest_xbe()].size);
}

static void xbe_missing(void)
{
    snprintf(g_xbe_why, sizeof g_xbe_why,
             "No default.xbe was found: this is not the Auto Modellista game disc (the supported one is "
             RETAIL_DISC ").");
}

static int file_size(int fd, unsigned long long *size)
{
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) return 0;
    *size = (unsigned long long)st.st_size;
    return 1;
}

/* strict: the file must be right as it is (a game folder kept without copying); else a clean XBE is right too (a
 * source folder: it gets the media patch as it is copied). */
/* The disc image by name; Android's setup screen has it as an open descriptor (src/android/am_import_jni.c). */
#ifndef AM_SOURCE_OPEN
#define AM_SOURCE_OPEN(p)       open(p, O_RDONLY)
#define AM_SOURCE_STAT(p, st)   stat(p, st)
#endif

static int file_ok(const char *path, int i, int count, int strict)
{
    int f = open(path, O_RDONLY), ok = 0;
    unsigned long long sz;
    if (f < 0) return 0;
    if (file_size(f, &sz) && sz == MANIFEST[i].size)
        ok = copy_checked(f, MANIFEST[i].size, i, 0, count) == 1 && !(strict && g_media_fixed);
    close(f);
    return ok;
}

static int copy_plain(const char *from, const char *to)
{
    static unsigned char buf[1 << 20];
    int in = open(from, O_RDONLY), out;
    long n;
    if (in < 0) return 0;
    if ((out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) { close(in); return 0; }
    while ((n = rd(in, buf, sizeof buf)) > 0)
        if (!wr(out, buf, (size_t)n)) { n = -1; break; }
    close(in);
    if (close(out) || n < 0) { unlink(to); return 0; }
    return 1;
}

/* Files already in `dir` and right: kept, not copied again (a repair, or a staging run beside an old folder). */
static void reuse_existing(const char *dir)
{
    int i;
    char p[PMAX], q[PMAX];
    for (i = 0; i < MANIFEST_COUNT; i++) {
        if (!entry_path(dir, i, p) || access(p, F_OK) || !file_ok(p, i, 1, 1)) continue;
        if (strcmp(dir, g_dest)) {                   /* from the old folder into the staging one */
            if (!entry_path(g_dest, i, q) || !make_dirs_for(q) || !copy_plain(p, q)) continue;
        }
        g_have[i] = 1;
    }
}

/* ---- disc image (XDVDFS) ----------------------------------------------------------------------------------------- */
static int img_read(unsigned long long off, void *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = pread(g_img, (char *)buf + got, n - got, (off_t)(off + got));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return 0;
        got += (size_t)r;
    }
    return 1;
}

static int walk(unsigned long long dir_sector, unsigned dir_size, const char *prefix, int depth)
{
    unsigned char *d;
    unsigned stack[1024], sp = 1;
    if (!dir_size || depth > 16) return 1;
    if (!(d = (unsigned char *)malloc(dir_size)) || !img_read(g_base + dir_sector * SECTOR, d, dir_size)) {
        free(d);
        return 0;
    }
    stack[0] = 0;
    while (sp) {
        unsigned pos = stack[--sp], left, right, sector, size, nl;
        unsigned char *e = d + pos;
        char name[256], rel[600];
        if (pos + 14 > dir_size) continue;
        left = e[0] | (e[1] << 8);
        right = e[2] | (e[3] << 8);
        if (left == 0xFFFF) continue;
        if (left && sp < 1024) stack[sp++] = left * 4;
        if (right && sp < 1024) stack[sp++] = right * 4;
        sector = e[4] | (e[5] << 8) | (e[6] << 16) | ((unsigned)e[7] << 24);
        size = e[8] | (e[9] << 8) | (e[10] << 16) | ((unsigned)e[11] << 24);
        nl = e[13];
        if (pos + 14 + nl > dir_size) continue;
        memcpy(name, e + 14, nl);
        name[nl] = 0;
        snprintf(rel, sizeof rel, "%s%s", prefix, name);
        if (e[12] & 0x10) {
            char sub[602];
            snprintf(sub, sizeof sub, "%s/", rel);
            if (!walk(sector, size, sub, depth + 1)) { free(d); return 0; }
        } else {
            int mi = manifest_find(rel);
            if (mi >= 0) { g_disc[mi].sector = sector; g_disc[mi].size = size; g_disc[mi].found = 1; }
        }
    }
    free(d);
    return 1;
}

static int find_xdvdfs(unsigned long long *root_sector, unsigned *root_size)
{
    unsigned char v[28];
    size_t i;
    for (i = 0; i < sizeof XDVDFS_OFFSETS / sizeof *XDVDFS_OFFSETS; i++)
        if (img_read(XDVDFS_OFFSETS[i] + 32 * SECTOR, v, 28) && memcmp(v, "MICROSOFT*XBOX*MEDIA", 20) == 0) {
            g_base = XDVDFS_OFFSETS[i];
            *root_sector = v[20] | (v[21] << 8) | (v[22] << 16) | ((unsigned)v[23] << 24);
            *root_size = v[24] | (v[25] << 8) | (v[26] << 16) | ((unsigned)v[27] << 24);
            return 1;
        }
    return 0;
}

static int seek_disc(int i)
{
    return lseek(g_img, (off_t)(g_base + g_disc[i].sector * SECTOR), SEEK_SET) != (off_t)-1;
}

static int import_image(const char *source)
{
    unsigned long long rs;
    unsigned rsz;
    int i, missing = 0, x = manifest_xbe();
    g_img = AM_SOURCE_OPEN(source);
    if (g_img < 0) { printf("ERROR The disc image could not be opened.\n"); return 2; }
#ifdef POSIX_FADV_SEQUENTIAL
    posix_fadvise(g_img, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
    if (!find_xdvdfs(&rs, &rsz)) { printf("ERROR This is not an Xbox disc image.\n"); return 3; }
    if (!walk(rs, rsz, "", 0)) { printf("ERROR The disc image is damaged or incomplete.\n"); return 5; }
    if (x < 0 || !g_disc[x].found) {
        xbe_missing();
        printf("ERROR %s\n", g_xbe_why);
        return 4;
    }
    if (g_disc[x].size != MANIFEST[x].size || !seek_disc(x) || copy_checked(g_img, MANIFEST[x].size, x, 0, 0) != 1) {
        seek_disc(x);
        xbe_differs(g_img, g_disc[x].size);
        printf("ERROR %s\n", g_xbe_why);
        return 4;
    }
    for (i = 0; i < MANIFEST_COUNT; i++) {
        int r;
        if (g_have[i]) continue;
        if (!g_disc[i].found || g_disc[i].size != MANIFEST[i].size) {
            if (missing++ < 5) printf("MISSING %s\n", MANIFEST[i].path);
            continue;
        }
        seek_disc(i);
        r = copy_checked(g_img, MANIFEST[i].size, i, 1, 1);
        if (r < 0) { printf("ERROR Could not write to the install folder.\n"); return 6; }
        if (!r) { if (missing++ < 5) printf("DAMAGED %s\n", MANIFEST[i].path); continue; }
        g_have[i] = 1;
    }
    close(g_img);
    g_img = -1;
    if (missing) { printf("ERROR %d game files are missing or damaged (a bad or incomplete dump).\n", missing); return 5; }
    return 0;
}

/* ---- folders ------------------------------------------------------------------------------------------------------
 * A disc's files copied by hand may have any case ("MEDIA", "Default.XBE"): each part of a path is looked up as
 * spelled first, then without regard to case. */
static int find_ci(const char *dir, const char *name, char *out)
{
    DIR *d;
    struct dirent *e;
    if (snprintf(out, PMAX, "%s/%s", dir, name) >= PMAX) return 0;
    if (access(out, F_OK) == 0) return 1;
    if (!(d = opendir(dir))) return 0;
    while ((e = readdir(d)) != NULL)
        if (strcasecmp(e->d_name, name) == 0) {
            snprintf(out, PMAX, "%s/%s", dir, e->d_name);
            closedir(d);
            return 1;
        }
    closedir(d);
    return 0;
}

static int source_path(const char *root, const char *rel, char *out)
{
    char cur[PMAX], part[256];
    const char *p = rel;
    snprintf(cur, sizeof cur, "%s", root);
    while (*p) {
        size_t n = strcspn(p, "/\\");
        if (n >= sizeof part) return 0;
        memcpy(part, p, n);
        part[n] = 0;
        p += n;
        if (*p) p++;
        if (!n) continue;
        if (!find_ci(cur, part, out)) return 0;
        snprintf(cur, sizeof cur, "%s", out);
    }
    snprintf(out, PMAX, "%s", cur);
    return 1;
}

static int find_root(const char *dir, char *root)
{
    char t[PMAX], sub[PMAX];
    DIR *d;
    struct dirent *e;
    if (find_ci(dir, "default.xbe", t)) { snprintf(root, PMAX, "%s", dir); return 1; }
    if (!(d = opendir(dir))) return 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (snprintf(sub, sizeof sub, "%s/%s", dir, e->d_name) >= (int)sizeof sub || !is_dir(sub)) continue;
        if (find_ci(sub, "default.xbe", t)) {
            snprintf(root, PMAX, "%s", sub);
            closedir(d);
            return 1;
        }
    }
    closedir(d);
    return 0;
}

static int import_folder(const char *source)
{
    char root[PMAX], t[PMAX];
    int i, missing = 0, x = manifest_xbe();
    if (!find_root(source, root)) { xbe_missing(); printf("ERROR %s\n", g_xbe_why); return 4; }
    if (!source_path(root, MANIFEST[x].path, t) || !file_ok(t, x, 0, 0)) {
        int f = open(t, O_RDONLY);
        unsigned long long sz;
        if (f >= 0 && file_size(f, &sz)) xbe_differs(f, sz);
        else xbe_missing();
        if (f >= 0) close(f);
        printf("ERROR %s\n", g_xbe_why);
        return 4;
    }
    for (i = 0; i < MANIFEST_COUNT; i++) {
        int in, r = 0;
        unsigned long long sz;
        if (g_have[i]) continue;
        if (source_path(root, MANIFEST[i].path, t) && (in = open(t, O_RDONLY)) >= 0) {
            if (file_size(in, &sz) && sz == MANIFEST[i].size)
                r = copy_checked(in, MANIFEST[i].size, i, 1, 1);
            close(in);
        }
        if (r < 0) { printf("ERROR Could not write to the install folder.\n"); return 6; }
        if (r) { g_have[i] = 1; continue; }
        if (missing++ < 5) printf("MISSING %s\n", MANIFEST[i].path);
    }
    if (missing) { printf("ERROR %d game files are missing or damaged (a bad or incomplete dump).\n", missing); return 5; }
    return 0;
}

/* An absolute path with no trailing '/' (the folder need not exist yet). */
static int full_path(const char *in, char *out)
{
    size_t n;
    if (in[0] == '/') snprintf(out, PMAX, "%s", in);
    else {
        char cwd[PMAX];
        if (!getcwd(cwd, sizeof cwd) || snprintf(out, PMAX, "%s/%s", cwd, in) >= PMAX) return 0;
    }
    n = strlen(out);
    while (n > 1 && out[n - 1] == '/') out[--n] = 0;
    return n > 0 && n < PMAX - 64;
}

static int run_import(const char *source, const char *dest, const char *reuse)
{
    struct stat st;
    int i;
    snprintf(g_dest, sizeof g_dest, "%s", dest);
    if (!mkdir_p(g_dest)) {
        printf("ERROR Could not create the game folder.\n");
        return 6;
    }
    g_done = 0;
    g_total = 0;
    for (i = 0; i < MANIFEST_COUNT; i++) g_total += MANIFEST[i].size;
    progress();
    if (reuse) reuse_existing(reuse);
    if (AM_SOURCE_STAT(source, &st)) { printf("ERROR The disc image or folder was not found.\n"); return 2; }
    i = S_ISDIR(st.st_mode) ? import_folder(source) : import_image(source);
    if (!i) { g_done = g_total; progress(); }
    return i;
}

/* ---- the stamp: a complete folder ---------------------------------------------------------------------------------
 * "AMPREP1 <manifest id>", then each file's size and last-write time (nanoseconds) once the folder was complete. A
 * later check is one lookup per file; a file missing, of another size or written since fails it, and every file is
 * read again. */
static void manifest_id(char out[65])
{
    unsigned char h[32];
    Sha s;
    int i;
    sha_init(&s, 0);
    for (i = 0; i < MANIFEST_COUNT; i++) {
        sha_feed(&s, sha256_block, MANIFEST[i].path, strlen(MANIFEST[i].path) + 1);
        sha_feed(&s, sha256_block, &MANIFEST[i].size, sizeof MANIFEST[i].size);
        sha_feed(&s, sha256_block, MANIFEST[i].sha256, 32);
    }
    sha_done(&s, sha256_block, h, 8);
    for (i = 0; i < 32; i++) snprintf(out + i * 2, 3, "%02x", h[i]);
}

static int file_stat(const char *path, unsigned long long *size, unsigned long long *mtime)
{
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode)) return 0;
    *size = (unsigned long long)st.st_size;
    *mtime = (unsigned long long)st.st_mtim.tv_sec * 1000000000ull + (unsigned long long)st.st_mtim.tv_nsec;
    return 1;
}

static int stamp_matches(const char *dir, const char *id)
{
    char path[PMAX], line[160];
    FILE *f;
    int i, ok = 1;
    if (snprintf(path, sizeof path, "%s/%s", dir, STAMP) >= (int)sizeof path || !(f = fopen(path, "rb"))) return 0;
    if (!fgets(line, sizeof line, f) || strncmp(line, "AMPREP1 ", 8) || strncmp(line + 8, id, 64)) ok = 0;
    for (i = 0; ok && i < MANIFEST_COUNT; i++) {
        unsigned long long ws, wt, sz, t;
        if (!entry_path(dir, i, path) || !fgets(line, sizeof line, f) || sscanf(line, "%llu %llu", &ws, &wt) != 2 ||
            !file_stat(path, &sz, &t) || sz != ws || sz != MANIFEST[i].size || t != wt)
            ok = 0;
    }
    fclose(f);
    return ok;
}

static void stamp_write(const char *dir, const char *id)
{
    char path[PMAX], tmp[PMAX + 8];
    FILE *f;
    int i, ok = 1;
    if (snprintf(path, sizeof path, "%s/%s", dir, STAMP) >= (int)sizeof path ||
        snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp || !(f = fopen(tmp, "wb"))) return;
    fprintf(f, "AMPREP1 %.64s\n", id);
    for (i = 0; i < MANIFEST_COUNT; i++) {
        unsigned long long size, t;
        char file[PMAX];
        if (!entry_path(dir, i, file) || !file_stat(file, &size, &t)) { ok = 0; break; }
        fprintf(f, "%llu %llu\n", size, t);
    }
    if (fclose(f)) ok = 0;
    if (!ok || rename(tmp, path)) unlink(tmp);
}

/* Deletes a folder and all in it; symbolic links are removed, never followed. */
static void remove_tree(const char *dir)
{
    struct stat st;
    DIR *d;
    struct dirent *e;
    char p[PMAX];
    if (lstat(dir, &st)) return;
    if (!S_ISDIR(st.st_mode)) { unlink(dir); return; }
    if ((d = opendir(dir)) != NULL) {
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p) continue;
            remove_tree(p);
        }
        closedir(d);
    }
    rmdir(dir);
}

/* A run that was stopped (the launcher's Cancel ends the whole process tree) leaves its staging folder, or the old
 * game folder it had just set aside: that one goes back when the game folder is gone; the rest is removed. */
static void clean_leftovers(const char *dest)
{
    char dir[PMAX], p[PMAX], *sl;
    const char *base;
    size_t n;
    DIR *d;
    struct dirent *e;
    struct stat st;
    snprintf(dir, sizeof dir, "%s", dest);
    if (!(sl = strrchr(dir, '/'))) return;
    base = dest + (sl - dir) + 1;
    if (sl == dir) sl++;
    *sl = 0;
    n = strlen(base);
    if (!n || !(d = opendir(dir))) return;
    while ((e = readdir(d)) != NULL) {
        int old;
        if (strncmp(e->d_name, base, n)) continue;
        if (!strncmp(e->d_name + n, ".stage-", 7)) old = 0;
        else if (!strncmp(e->d_name + n, ".old-", 5)) old = 1;
        else continue;
        if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p) continue;
        if (old && lstat(dest, &st) && errno == ENOENT && !rename(p, dest)) continue;
        remove_tree(p);
    }
    closedir(d);
}

/* ---- a launcher's setup step ------------------------------------------------------------------------------------- */
static int sdk_prepare(const char *source, const char *destination)
{
    char dest[PMAX], stage[PMAX], backup[PMAX], parent[PMAX], *sl;
    char id[65];
    struct stat st;
    int r, had_old = 0, i, exists;

    g_sdk = 1;
    if (!full_path(destination, dest)) { printf("The game folder's path is too long. Use a shorter library folder.\n"); return 6; }
    if (snprintf(stage, sizeof stage, "%s.stage-%lu", dest, (unsigned long)getpid()) >= (int)sizeof stage ||
        snprintf(backup, sizeof backup, "%s.old-%lu", dest, (unsigned long)getpid()) >= (int)sizeof backup) {
        printf("The game folder's path is too long. Use a shorter library folder.\n");
        return 6;
    }
    snprintf(parent, sizeof parent, "%s", dest);
    if ((sl = strrchr(parent, '/')) != NULL && sl != parent) { *sl = 0; mkdir_p(parent); }
    clean_leftovers(dest);
    exists = lstat(dest, &st) == 0;
    manifest_id(id);
    if (exists && S_ISDIR(st.st_mode)) {
        int all = 1;
        if (stamp_matches(dest, id)) { printf("progress 1 Already built\n"); fflush(stdout); return 0; }
        g_text = "Checking the game files you already have";
        g_done = 0;
        g_total = MANIFEST_BYTES;
        for (i = 0; i < MANIFEST_COUNT && all; i++) {
            char p[PMAX];
            all = entry_path(dest, i, p) && file_ok(p, i, 1, 1);
        }
        g_text = "Copying game files";
        if (all) {
            stamp_write(dest, id);
            printf("progress 1 Game files are ready (already in place)\n");
            fflush(stdout);
            return 0;
        }
    }
    puts("progress 0.02 Checking your Auto Modellista disc");
    fflush(stdout);
    remove_tree(stage);
    memset(g_have, 0, sizeof g_have);
    r = run_import(source, stage, exists && S_ISDIR(st.st_mode) ? dest : NULL);
    if (r) {
        remove_tree(stage);
        switch (r) {   /* the reason, last, in words a player can act on */
        case 2: snprintf(g_why, sizeof g_why, "Your disc image or folder could not be found. Pick it again."); break;
        case 3: snprintf(g_why, sizeof g_why, "That file is not an Xbox disc image. Pick your Auto Modellista disc image (.iso)."); break;
        case 4: snprintf(g_why, sizeof g_why, "%s", g_xbe_why[0] ? g_xbe_why : "That is not the supported Auto Modellista disc: "
                                              "this recomp needs the retail " RETAIL_DISC " disc."); break;
        case 5: snprintf(g_why, sizeof g_why, "Your disc image is damaged or incomplete. Dump the disc again."); break;
        default: snprintf(g_why, sizeof g_why, "The game files could not be written. Check the drive has 2 GB free."); break;
        }
        puts(g_why);
        fflush(stdout);
        return r;
    }
    if (exists) {
        if (!S_ISDIR(st.st_mode)) {
            puts("The game folder is not a plain folder."); remove_tree(stage); return 6;
        }
        if (rename(dest, backup)) { puts("Could not replace the old game files: close the game first."); remove_tree(stage); return 6; }
        had_old = 1;
    }
    if (rename(stage, dest)) {
        puts("Could not put the game files in place.");
        if (had_old) rename(backup, dest);
        remove_tree(stage);
        return 6;
    }
    if (had_old) remove_tree(backup);
    stamp_write(dest, id);
    puts("progress 1 Game files are ready");
    fflush(stdout);
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: am_import <disc image or folder> <game folder>\n"
                    "       am_import --prepare <disc image or folder> <game folder>   (launcher setup step)\n");
    return 2;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--prepare")) return sdk_prepare(argv[2], argv[3]);
    if (argc == 3 && strcmp(argv[1], "--prepare") && strcmp(argv[1], "--first-run")) {
        char dest[PMAX], id[65];
        int r;
        if (!full_path(argv[2], dest)) { printf("ERROR The game folder's path is too long.\n"); return 6; }
        r = run_import(argv[1], dest, dest);
        if (!r) { manifest_id(id); stamp_write(g_dest, id); }
        return r;
    }
    return usage();
}
