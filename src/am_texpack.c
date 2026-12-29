/*
 * am_texpack.c -- hi-res texture packs.
 *
 * A pack is a folder of images (textures\ next to the exe; AM_TEX_PACK_DIR
 * picks another; subfolders are fine), each named after the texture it
 * replaces, as the extractor (tools/textures/extract_textures.py) and the
 * runtime dump (AM_TEX_DUMP) name them:
 *
 *     <hash16>_<W>x<H>[_anything].png|.dds        exact: this texture only
 *     <hash16>_<W>x<H>_i[_anything].png|.dds      image: any palette (below)
 *
 * W x H is the original size; the image may be any whole multiple of it, the
 * same in both directions (256x256 -> 1024x1024). The game's texture
 * coordinates are scaled by the original size, so nothing else changes.
 *
 * Exact names use the full hash: the texel bytes and the palette as the game
 * uploads them (am_texdump_hash). An image name ("_i") uses the texels alone,
 * for textures the game recolours at run time -- a car's body sheet in the
 * paint colour picked. Such a file can be:
 *   - an 8-bit indexed PNG: drawn with the game's palette of the moment, so
 *     every paint colour works (tools/textures/make_indexed.py makes one
 *     from an upscaled image and the original's palette);
 *   - anything else: used as it is, whatever the palette.
 * An exact name wins over an image name for the same texture.
 *
 * Loading: a texture's first upload asks for its replacement; two loader
 * threads read and decode the file (PNG through WIC, DDS: BC1-BC7 or 32-bit,
 * its own mips), make a mip chain for a PNG, and create the GPU texture (the
 * D3D11 device is free-threaded). Until it is ready the game's own texture is
 * drawn, so a burst of new textures never stalls a frame. Loaded textures
 * stay; the same image in the same palette loads once.
 *
 * AM_TEX_PACK=0 (the "hi-res textures" setting) draws the originals; it
 * switches while the game runs.
 */
#define COBJMACROS
#include <windows.h>
#ifdef _WIN32
#include <wincodec.h>
#else
#include "../external/stb/stb_image.h"        /* src/linux/am_stb.c: PNG without WIC */
#endif
#ifdef _WIN32
#define DIRSEP "\\"
#else
#define DIRSEP "/"
#define _strdup strdup
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_texpack.h"

typedef struct {
    char *path;
    uint64_t hash;
    uint32_t w, h;
    int image_key;          /* "_i": keyed by the texels alone */
    int dds;
} PackFile;

typedef struct {
    int file;
    uint64_t pal_hash;      /* 0: the palette does not matter */
    uint8_t pal[1024];
    int has_pal;
    volatile LONG state;    /* 0 queued, 2 decoded (im), 1 ready (srv), -1 unusable */
    void *im;               /* the decoded Image, until the GPU texture is made */
    ID3D11ShaderResourceView *srv;
} Request;

static ID3D11Device *s_dev;
static volatile LONG s_installed;
static volatile LONG s_version;           /* counts up when a pack is taken in while the game runs */
static volatile LONG s_active = 1;
static char s_dir[MAX_PATH];

static PackFile *s_files;
static int s_nfiles, s_capfiles;
#define MAP_BITS 15
static int s_map[1 << MAP_BITS];          /* file index + 1, by key */

static Request **s_reqs;
static int s_nreqs, s_capreqs;
static CRITICAL_SECTION s_lock;           /* s_reqs, the queue */
static int *s_queue, s_qhead, s_qtail, s_qcap;
static HANDLE s_qsem;
static volatile LONG s_loaded, s_failed, s_pending;

/* ---- the index -------------------------------------------------------------- */

static unsigned key_slot(uint64_t hash, uint32_t w, uint32_t h, int image_key)
{
    uint64_t k = hash ^ ((uint64_t)w << 40) ^ ((uint64_t)h << 20) ^ (uint64_t)image_key * 0x9E3779B97F4A7C15ull;
    return (unsigned)((k ^ (k >> 31)) * 0x9E3779B97F4A7C15ull >> (64 - MAP_BITS));
}

static void map_add(int fi)
{
    PackFile *f = &s_files[fi];
    unsigned i = key_slot(f->hash, f->w, f->h, f->image_key);
    while (s_map[i]) {
        PackFile *o = &s_files[s_map[i] - 1];
        if (o->hash == f->hash && o->w == f->w && o->h == f->h && o->image_key == f->image_key) {
            /* the same texture twice: a .dds is preferred to a .png */
            if (f->dds && !o->dds) s_map[i] = fi + 1;
            return;
        }
        i = (i + 1) & ((1u << MAP_BITS) - 1);
    }
    s_map[i] = fi + 1;
}

static int map_find(uint64_t hash, uint32_t w, uint32_t h, int image_key)
{
    unsigned i = key_slot(hash, w, h, image_key);
    while (s_map[i]) {
        PackFile *o = &s_files[s_map[i] - 1];
        if (o->hash == hash && o->w == w && o->h == h && o->image_key == image_key) return s_map[i] - 1;
        i = (i + 1) & ((1u << MAP_BITS) - 1);
    }
    return -1;
}

/* "<16 hex>_<W>x<H>[_tok...].ext" */
static int parse_name(const char *name, uint64_t *hash, uint32_t *w, uint32_t *h, int *image_key, int *dds)
{
    const char *dot = strrchr(name, '.'), *p;
    char *end;
    int i;
    uint64_t v = 0;
    if (!dot) return 0;
    if (!_stricmp(dot, ".dds")) *dds = 1;
    else if (!_stricmp(dot, ".png")) *dds = 0;
    else return 0;
    for (i = 0; i < 16; i++) {
        char c = name[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return 0;
        v = v << 4 | (uint64_t)d;
    }
    if (name[16] != '_') return 0;
    *w = (uint32_t)strtoul(name + 17, &end, 10);
    if (*end != 'x' && *end != 'X') return 0;
    *h = (uint32_t)strtoul(end + 1, &end, 10);
    if (!*w || !*h) return 0;
    *hash = v;
    *image_key = 0;
    for (p = end; p < dot; ) {                     /* tokens after the size */
        const char *q = p + 1;
        size_t n;
        if (*p != '_') break;
        n = strcspn(q, "_.");
        if (n == 1 && (q[0] == 'i' || q[0] == 'I')) *image_key = 1;
        p = q + n;
    }
    return 1;
}

static void scan(const char *dir, int depth)
{
    char pat[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE fh;
    snprintf(pat, sizeof pat, "%s" DIRSEP "*", dir);
    fh = FindFirstFileA(pat, &fd);
    if (fh == INVALID_HANDLE_VALUE) return;
    do {
        char path[MAX_PATH];
        if (fd.cFileName[0] == '.') continue;
        snprintf(path, sizeof path, "%s" DIRSEP "%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 8) scan(path, depth + 1);
        } else {
            PackFile f;
            memset(&f, 0, sizeof f);
            if (!parse_name(fd.cFileName, &f.hash, &f.w, &f.h, &f.image_key, &f.dds)) continue;
            if (s_nfiles == s_capfiles) {
                int cap = s_capfiles ? s_capfiles * 2 : 1024;
                PackFile *nf = (PackFile *)realloc(s_files, (size_t)cap * sizeof *nf);
                if (!nf) break;
                s_files = nf; s_capfiles = cap;
            }
            if (s_nfiles >= (1 << MAP_BITS) * 3 / 4) break;
            f.path = _strdup(path);
            s_files[s_nfiles] = f;
            map_add(s_nfiles++);
        }
    } while (FindNextFileA(fh, &fd));
    FindClose(fh);
}

/* ---- decoding --------------------------------------------------------------------- */

typedef struct {
    DXGI_FORMAT fmt;
    uint32_t w, h, levels;
    D3D11_SUBRESOURCE_DATA sub[16];
    void *mem;                       /* what sub[] points into */
} Image;

static int scale_ok(const PackFile *f, uint32_t w, uint32_t h)
{
    return w >= f->w && h >= f->h && w % f->w == 0 && h % f->h == 0 && w / f->w == h / f->h;
}

/* A box-filtered mip chain below level 0 (B8G8R8A8), all in one block. */
static int make_mips(Image *im, uint8_t *level0)
{
    uint32_t w = im->w, h = im->h, n = 1, lw = w, lh = h;
    size_t total = (size_t)w * h * 4, off;
    uint8_t *mem, *prev;
    while ((lw > 1 || lh > 1) && n < 16) {
        lw = lw > 1 ? lw / 2 : 1; lh = lh > 1 ? lh / 2 : 1;
        total += (size_t)lw * lh * 4; n++;
    }
    mem = (uint8_t *)malloc(total);
    if (!mem) return 0;
    memcpy(mem, level0, (size_t)w * h * 4);
    im->sub[0].pSysMem = mem; im->sub[0].SysMemPitch = w * 4;
    prev = mem; off = (size_t)w * h * 4;
    lw = w; lh = h;
    for (uint32_t l = 1; l < n; l++) {
        uint32_t nw = lw > 1 ? lw / 2 : 1, nh = lh > 1 ? lh / 2 : 1, x, y, c;
        uint8_t *dst = mem + off;
        for (y = 0; y < nh; y++)
            for (x = 0; x < nw; x++) {
                uint32_t x0 = x * 2 < lw ? x * 2 : lw - 1, x1 = x * 2 + 1 < lw ? x * 2 + 1 : lw - 1;
                uint32_t y0 = y * 2 < lh ? y * 2 : lh - 1, y1 = y * 2 + 1 < lh ? y * 2 + 1 : lh - 1;
                const uint8_t *a = prev + ((size_t)y0 * lw + x0) * 4, *b = prev + ((size_t)y0 * lw + x1) * 4;
                const uint8_t *cc = prev + ((size_t)y1 * lw + x0) * 4, *d = prev + ((size_t)y1 * lw + x1) * 4;
                /* colour weighted by alpha, so cut-out edges do not darken */
                uint32_t aw = a[3] + b[3] + cc[3] + d[3];
                for (c = 0; c < 3; c++)
                    dst[((size_t)y * nw + x) * 4 + c] = aw
                        ? (uint8_t)((a[c] * a[3] + b[c] * b[3] + cc[c] * cc[3] + d[c] * d[3] + aw / 2) / aw)
                        : (uint8_t)((a[c] + b[c] + cc[c] + d[c] + 2) / 4);
                dst[((size_t)y * nw + x) * 4 + 3] = (uint8_t)((aw + 2) / 4);
            }
        im->sub[l].pSysMem = dst; im->sub[l].SysMemPitch = nw * 4;
        prev = dst; off += (size_t)nw * nh * 4; lw = nw; lh = nh;
    }
    im->levels = n;
    im->mem = mem;
    return 1;
}

#ifdef _WIN32
static int load_png(const PackFile *f, const Request *r, Image *im)
{
    IWICImagingFactory *fac = NULL;
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *fr = NULL;
    IWICFormatConverter *cv = NULL;
    WICPixelFormatGUID pf;
    wchar_t wpath[MAX_PATH];
    UINT w = 0, h = 0;
    uint8_t *px = NULL;
    int ok = 0;
    MultiByteToWideChar(CP_ACP, 0, f->path, -1, wpath, MAX_PATH);
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IWICImagingFactory, (void **)&fac))) return 0;
    if (FAILED(IWICImagingFactory_CreateDecoderFromFilename(fac, wpath, NULL, GENERIC_READ,
                                                            WICDecodeMetadataCacheOnDemand, &dec))
        || FAILED(IWICBitmapDecoder_GetFrame(dec, 0, &fr))
        || FAILED(IWICBitmapFrameDecode_GetSize(fr, &w, &h)) || !scale_ok(f, w, h)
        || FAILED(IWICBitmapFrameDecode_GetPixelFormat(fr, &pf)))
        goto done;
    px = (uint8_t *)malloc((size_t)w * h * 4);
    if (!px) goto done;
    if (r->has_pal && IsEqualGUID(&pf, &GUID_WICPixelFormat8bppIndexed)) {
        /* an indexed image: the game's palette of the moment */
        uint8_t *ix = (uint8_t *)malloc((size_t)w * h);
        size_t i;
        if (!ix || FAILED(IWICBitmapFrameDecode_CopyPixels(fr, NULL, w, w * h, ix))) { free(ix); goto done; }
        for (i = 0; i < (size_t)w * h; i++) memcpy(px + i * 4, r->pal + ix[i] * 4, 4);
        free(ix);
    } else {
        if (FAILED(IWICImagingFactory_CreateFormatConverter(fac, &cv))
            || FAILED(IWICFormatConverter_Initialize(cv, (IWICBitmapSource *)fr, &GUID_WICPixelFormat32bppBGRA,
                                                     WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))
            || FAILED(IWICFormatConverter_CopyPixels(cv, NULL, w * 4, w * h * 4, px)))
            goto done;
    }
    im->fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    im->w = w; im->h = h;
    ok = make_mips(im, px);
done:
    free(px);
    if (cv) IWICFormatConverter_Release(cv);
    if (fr) IWICBitmapFrameDecode_Release(fr);
    if (dec) IWICBitmapDecoder_Release(dec);
    IWICImagingFactory_Release(fac);
    return ok;
}
#else
static uint32_t png_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* An indexed PNG's palette indices, one byte per pixel (stb_image gives only
 * colours, and an "_i" texture takes the game's palette of the moment). */
static uint8_t *png_indices(const uint8_t *d, size_t n, uint32_t *ow, uint32_t *oh)
{
    size_t at = 8, zn = 0;
    uint8_t *z = NULL, *raw = NULL, *ix = NULL;
    uint32_t w = 0, h = 0, y, x;
    int depth = 0, type = -1, lace = 0, rawn = 0;
    if (n < 8 || memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return NULL;
    while (at + 12 <= n) {
        uint32_t len = png_be32(d + at);
        const uint8_t *t = d + at + 4, *c = d + at + 8;
        if (at + 12 + len > n) break;
        if (!memcmp(t, "IHDR", 4) && len >= 13) {
            w = png_be32(c); h = png_be32(c + 4); depth = c[8]; type = c[9]; lace = c[12];
            if (type != 3 || lace || (depth != 8 && depth != 4 && depth != 2 && depth != 1)) return NULL;
        } else if (!memcmp(t, "IDAT", 4)) {
            uint8_t *nz = (uint8_t *)realloc(z, zn + len);
            if (!nz) { free(z); return NULL; }
            z = nz; memcpy(z + zn, c, len); zn += len;
        } else if (!memcmp(t, "IEND", 4)) break;
        at += 12 + len;
    }
    if (!z || !w || !h || type != 3) { free(z); return NULL; }
    raw = (uint8_t *)stbi_zlib_decode_malloc_guesssize_headerflag((const char *)z, (int)zn, (int)(h * (w + 1)), &rawn, 1);
    free(z);
    if (!raw) return NULL;
    {
        size_t stride = ((size_t)w * depth + 7) / 8;
        uint8_t *prev = (uint8_t *)calloc(stride, 1), *cur;
        if ((size_t)rawn < (stride + 1) * h || !prev || !(ix = (uint8_t *)malloc((size_t)w * h))) {
            free(prev); free(raw); free(ix); return NULL;
        }
        for (y = 0; y < h; y++) {
            uint8_t ft = raw[y * (stride + 1)];
            size_t i;
            cur = raw + y * (stride + 1) + 1;
            for (i = 0; i < stride; i++) {          /* the filters, 1 byte per pixel step */
                int a = i ? cur[i - 1] : 0, b = prev[i], cc = i ? prev[i - 1] : 0, v = cur[i];
                if (ft == 1) v += a;
                else if (ft == 2) v += b;
                else if (ft == 3) v += (a + b) / 2;
                else if (ft == 4) {
                    int p = a + b - cc, pa = abs(p - a), pb = abs(p - b), pc = abs(p - cc);
                    v += (pa <= pb && pa <= pc) ? a : pb <= pc ? b : cc;
                }
                cur[i] = (uint8_t)v;
            }
            for (x = 0; x < w; x++) {
                int bit = (int)(x * depth), byte = cur[bit / 8];
                ix[(size_t)y * w + x] = depth == 8 ? (uint8_t)byte
                    : (uint8_t)((byte >> (8 - depth - bit % 8)) & ((1 << depth) - 1));
            }
            memcpy(prev, cur, stride);
        }
        free(prev);
    }
    free(raw);
    *ow = w; *oh = h;
    return ix;
}

static int load_png(const PackFile *f, const Request *r, Image *im)
{
    FILE *fp = fopen(f->path, "rb");
    uint8_t *data = NULL, *px = NULL;
    long size;
    uint32_t w = 0, h = 0;
    int ok = 0;
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END); size = ftell(fp); fseek(fp, 0, SEEK_SET);
    if (size <= 0 || !(data = (uint8_t *)malloc((size_t)size)) || fread(data, 1, (size_t)size, fp) != (size_t)size) {
        fclose(fp); free(data); return 0;
    }
    fclose(fp);
    if (r->has_pal) {                         /* an indexed image: the game's palette of the moment */
        uint8_t *ix = png_indices(data, (size_t)size, &w, &h);
        if (ix) {
            size_t i;
            if (scale_ok(f, w, h) && (px = (uint8_t *)malloc((size_t)w * h * 4)) != NULL)
                for (i = 0; i < (size_t)w * h; i++) memcpy(px + i * 4, r->pal + ix[i] * 4, 4);
            free(ix);
            if (!px) { free(data); return 0; }
        }
    }
    if (!px) {
        int iw = 0, ih = 0, comp = 0;
        size_t i;
        px = stbi_load_from_memory(data, (int)size, &iw, &ih, &comp, 4);
        if (!px) { free(data); return 0; }
        w = (uint32_t)iw; h = (uint32_t)ih;
        if (!scale_ok(f, w, h)) { stbi_image_free(px); free(data); return 0; }
        for (i = 0; i < (size_t)w * h; i++) { uint8_t t = px[i * 4]; px[i * 4] = px[i * 4 + 2]; px[i * 4 + 2] = t; }  /* RGBA to BGRA */
    }
    free(data);
    im->fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    im->w = w; im->h = h;
    ok = make_mips(im, px);
    free(px);                                 /* stbi_image_free is free() here */
    return ok;
}
#endif

static uint32_t fourcc(const char *s) { return (uint32_t)s[0] | (uint32_t)s[1] << 8 | (uint32_t)s[2] << 16 | (uint32_t)s[3] << 24; }

static int load_dds(const PackFile *f, Image *im)
{
    FILE *fp = fopen(f->path, "rb");
    uint8_t *data = NULL, *p;
    long size;
    uint32_t hdr[31], flags, pf_flags, cc, w, h, mips, block = 0, side = 4, bpp = 0, l;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    size_t off, need;
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END); size = ftell(fp); fseek(fp, 0, SEEK_SET);
    if (size < 128 || !(data = (uint8_t *)malloc((size_t)size)) || fread(data, 1, (size_t)size, fp) != (size_t)size) {
        fclose(fp); free(data); return 0;
    }
    fclose(fp);
    if (memcmp(data, "DDS ", 4)) { free(data); return 0; }
    memcpy(hdr, data + 4, sizeof hdr);
    flags = hdr[1]; h = hdr[2]; w = hdr[3]; mips = (flags & 0x20000) && hdr[6] ? hdr[6] : 1;
    pf_flags = hdr[19]; cc = hdr[20];
    off = 128;
    if ((pf_flags & 4) && cc == fourcc("DX10")) {
        uint32_t dxgi;
        if (size < 148) { free(data); return 0; }
        memcpy(&dxgi, data + 128, 4);
        fmt = (DXGI_FORMAT)dxgi;
        off = 148;
    } else if (pf_flags & 4) {
        fmt = cc == fourcc("DXT1") ? DXGI_FORMAT_BC1_UNORM : cc == fourcc("DXT2") || cc == fourcc("DXT3") ? DXGI_FORMAT_BC2_UNORM
            : cc == fourcc("DXT4") || cc == fourcc("DXT5") ? DXGI_FORMAT_BC3_UNORM
            : cc == fourcc("ATI1") || cc == fourcc("BC4U") ? DXGI_FORMAT_BC4_UNORM
            : cc == fourcc("ATI2") || cc == fourcc("BC5U") ? DXGI_FORMAT_BC5_UNORM : DXGI_FORMAT_UNKNOWN;
    } else if ((pf_flags & 0x40) && hdr[21] == 32) {       /* 32-bit uncompressed */
        fmt = hdr[22] == 0x00FF0000 ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    }
    /* sRGB variants load as their UNORM twins: the game's colours are not linearised */
    switch (fmt) {
    case DXGI_FORMAT_BC1_UNORM_SRGB: fmt = DXGI_FORMAT_BC1_UNORM; break;
    case DXGI_FORMAT_BC2_UNORM_SRGB: fmt = DXGI_FORMAT_BC2_UNORM; break;
    case DXGI_FORMAT_BC3_UNORM_SRGB: fmt = DXGI_FORMAT_BC3_UNORM; break;
    case DXGI_FORMAT_BC7_UNORM_SRGB: fmt = DXGI_FORMAT_BC7_UNORM; break;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: fmt = DXGI_FORMAT_B8G8R8A8_UNORM; break;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: fmt = DXGI_FORMAT_R8G8B8A8_UNORM; break;
    default: break;
    }
    switch (fmt) {
    case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC4_UNORM: block = 8; break;
    case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC5_UNORM:
    case DXGI_FORMAT_BC6H_UF16: case DXGI_FORMAT_BC7_UNORM: block = 16; break;
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM: bpp = 4; break;
#ifndef _WIN32
    case DXGI_FORMAT_ASTC_4X4_UNORM: block = 16; side = 4; break;   /* tools/textures/make_android_pack.py */
    case DXGI_FORMAT_ASTC_5X5_UNORM: block = 16; side = 5; break;
    case DXGI_FORMAT_ASTC_6X6_UNORM: block = 16; side = 6; break;
    case DXGI_FORMAT_ASTC_8X8_UNORM: block = 16; side = 8; break;
#endif
    default: free(data); return 0;
    }
    if (!scale_ok(f, w, h) || mips > 16) { free(data); return 0; }
    p = data + off;
    for (l = 0; l < mips; l++) {
        uint32_t lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
        uint32_t pitch = block ? ((lw + side - 1) / side) * block : lw * bpp;
        uint32_t rows = block ? (lh + side - 1) / side : lh;
        need = (size_t)pitch * rows;
        if ((size_t)(p - data) + need > (size_t)size) { mips = l; break; }
        im->sub[l].pSysMem = p; im->sub[l].SysMemPitch = pitch;
        p += need;
    }
    if (!mips) { free(data); return 0; }
    im->fmt = fmt; im->w = w; im->h = h; im->levels = mips; im->mem = data;
    return 1;
}

static void unusable(Request *r)
{
    static volatile LONG told;
    const PackFile *f = &s_files[r->file];
    if (InterlockedIncrement(&told) <= 10)
        fprintf(stderr, "[TEXPACK] cannot use %s (not a PNG/DDS it can read, or not a whole multiple of %ux%u)\n",
                f->path, f->w, f->h);
    InterlockedIncrement(&s_failed);
    InterlockedDecrement(&s_pending);
    InterlockedExchange(&r->state, -1);
}

/* A loader thread: read and decode only. Making the GPU texture from it is
 * left to the GPU model's thread (make_texture), a little at a time: done
 * here, the driver's upload of a big texture stalled the frames being drawn
 * (65-190 ms hitches in a race with 4,000 files in the pack). */
static void load(Request *r)
{
    const PackFile *f = &s_files[r->file];
    Image *im = (Image *)calloc(1, sizeof *im);
    if (im && (f->dds ? load_dds(f, im) : load_png(f, r, im))) {
        r->im = im;
        InterlockedExchange(&r->state, 2);
        return;
    }
    if (im) free(im->mem);
    free(im);
    unusable(r);
}

static void make_texture(Request *r)
{
    const PackFile *f = &s_files[r->file];
    Image *im = (Image *)r->im;
    D3D11_TEXTURE2D_DESC td;
    ID3D11Texture2D *tex = NULL;
    ID3D11ShaderResourceView *srv = NULL;
    static int log = -1;
    memset(&td, 0, sizeof td);
    td.Width = im->w; td.Height = im->h; td.MipLevels = im->levels; td.ArraySize = 1;
    td.Format = im->fmt; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, im->sub, &tex)))
        ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)tex, NULL, &srv);
    if (tex) ID3D11Texture2D_Release(tex);
    if (log < 0) { const char *e = getenv("AM_TEX_PACK_LOG"); log = e && e[0] == '1'; }
    if (srv && log)                                  /* AM_TEX_PACK_LOG=1: every replacement as it loads */
        fprintf(stderr, "[TEXPACK] loaded %s (%ux%u, %u mips%s)\n", f->path, im->w, im->h, im->levels,
                r->has_pal ? ", the game's palette" : "");
    free(im->mem);
    free(im);
    r->im = NULL;
    if (!srv) { unusable(r); return; }
    r->srv = srv;
    InterlockedIncrement(&s_loaded);
    InterlockedDecrement(&s_pending);
    InterlockedExchange(&r->state, 1);
}

static DWORD WINAPI loader(LPVOID unused)
{
    (void)unused;
#ifdef _WIN32
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
#endif
#ifdef __ANDROID__
    { extern void am_android_fast(void); am_android_fast(); }   /* not on the small cores */
#endif
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        Request *r = NULL;
        WaitForSingleObject(s_qsem, INFINITE);
        EnterCriticalSection(&s_lock);          /* s_reqs may move as it grows */
        if (s_qhead != s_qtail) { r = s_reqs[s_queue[s_qhead]]; s_qhead = (s_qhead + 1) % s_qcap; }
        LeaveCriticalSection(&s_lock);
        if (r) load(r);
    }
}

/* ---- the back end's side ---------------------------------------------------------- */

/* List the folder's files and start loading from it. s_installed last: the renderer looks at nothing before that. */
static void take_in(void)
{
    int i;
    scan(s_dir, 0);
    if (!s_nfiles) return;
    InitializeCriticalSection(&s_lock);
    s_qcap = 1 << 14;
    s_queue = (int *)malloc(sizeof(int) * (size_t)s_qcap);
    s_qsem = CreateSemaphoreA(NULL, 0, 1 << 30, NULL);
    InterlockedExchange(&s_installed, 1);
    for (i = 0; i < 2; i++) CloseHandle(CreateThread(NULL, 0, loader, NULL, 0, NULL));
    fprintf(stderr, "[TEXPACK] %d hi-res textures in %s (%s)\n", s_nfiles, s_dir,
            s_active ? "on" : "off: AM_TEX_PACK=0");
}

void am_texpack_init(ID3D11Device *dev)
{
    const char *e = getenv("AM_TEX_PACK"), *d = getenv("AM_TEX_PACK_DIR");
    if (s_dev) return;
    s_dev = dev;
    if (d && *d) snprintf(s_dir, sizeof s_dir, "%s", d);
    else {
        char *slash;
        GetModuleFileNameA(NULL, s_dir, sizeof s_dir);
        slash = strrchr(s_dir, '\\');
        if (slash) strcpy(slash + 1, "textures"); else strcpy(s_dir, "textures");
#ifndef _WIN32
        { char *c; for (c = s_dir; *c; c++) if (*c == '\\') *c = '/'; }   /* stb opens it as given */
#endif
    }
    s_active = !(e && e[0] == '0');
    take_in();
}

/* The settings menu has just installed a pack: used at once when the game had none. 0: it had one, whose files are
 * listed already (and partly loaded); the new one is for the next start. */
int am_texpack_reload(void)
{
    if (!s_dev || s_installed) return 0;
    take_in();
    if (s_installed) InterlockedIncrement(&s_version);
    return s_installed != 0;
}

int am_texpack_version(void) { return (int)s_version; }

int  am_texpack_installed(void) { return s_installed != 0; }
int  am_texpack_active(void) { return s_installed && s_active; }
void am_texpack_set_active(int on) { InterlockedExchange(&s_active, on ? 1 : 0); }

static uint64_t fnv(const uint8_t *p, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    size_t i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

int am_texpack_request(uint64_t full_hash, uint64_t image_hash, uint32_t w, uint32_t h,
                       const uint8_t *palette_bgra)
{
    int fi, image_key = 0, i, id;
    uint64_t ph = 0;
    Request *r;
    if (!s_installed) return -1;
    fi = map_find(full_hash, w, h, 0);
    if (fi < 0 && image_hash) { fi = map_find(image_hash, w, h, 1); image_key = fi >= 0; }
    if (fi < 0) return -1;
    if (image_key && palette_bgra && !s_files[fi].dds) ph = fnv(palette_bgra, 1024) | 1;
    EnterCriticalSection(&s_lock);
    for (i = 0; i < s_nreqs; i++)                    /* loaded already, or on its way */
        if (s_reqs[i]->file == fi && s_reqs[i]->pal_hash == ph) { LeaveCriticalSection(&s_lock); return i; }
    if (s_nreqs == s_capreqs) {
        int cap = s_capreqs ? s_capreqs * 2 : 256;
        Request **nr = (Request **)realloc(s_reqs, (size_t)cap * sizeof *nr);
        if (!nr) { LeaveCriticalSection(&s_lock); return -1; }
        s_reqs = nr; s_capreqs = cap;
    }
    r = (Request *)calloc(1, sizeof *r);
    if (!r || (s_qtail + 1) % s_qcap == s_qhead) { free(r); LeaveCriticalSection(&s_lock); return -1; }
    r->file = fi;
    r->pal_hash = ph;
    if (ph) { memcpy(r->pal, palette_bgra, 1024); r->has_pal = 1; }
    id = s_nreqs;
    s_reqs[s_nreqs++] = r;
    s_queue[s_qtail] = id;
    s_qtail = (s_qtail + 1) % s_qcap;
    InterlockedIncrement(&s_pending);
    LeaveCriticalSection(&s_lock);
    ReleaseSemaphore(s_qsem, 1, NULL);
    return id;
}

/* The GPU model's thread makes decoded replacements into GPU textures here,
 * at most ~3 ms of that per frame (am_texpack_frame starts a frame's
 * budget); the rest wait for the next frame and the original is drawn. */
static LONGLONG s_spent, s_budget;

void am_texpack_frame(void)
{
    s_spent = 0;
}

ID3D11ShaderResourceView *am_texpack_srv(int request)
{
    Request *r;
    if (request < 0 || request >= s_nreqs) return NULL;
    r = s_reqs[request];
    if (r->state == 2) {
        LARGE_INTEGER a, z;
        if (!s_budget) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); s_budget = f.QuadPart * 3 / 1000; }
        if (s_spent >= s_budget) return NULL;
        QueryPerformanceCounter(&a);
        make_texture(r);
        QueryPerformanceCounter(&z);
        s_spent += z.QuadPart - a.QuadPart;
    }
    if (r->state != 1) return NULL;
    ID3D11ShaderResourceView_AddRef(r->srv);
    return r->srv;
}

void am_texpack_report(void)
{
    if (s_installed)
        fprintf(stderr, "[TEXPACK] %ld loaded, %ld loading, %ld unusable (%d files, %s)\n",
                (long)s_loaded, (long)s_pending, (long)s_failed, s_nfiles, s_active ? "on" : "off");
}
