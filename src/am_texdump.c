/*
 * am_texdump.c -- AM_TEX_DUMP: every texture the game shows, saved once as
 * a PNG, as the source material for a hi-res texture pack.
 *
 * AM_TEX_DUMP=1 dumps to textures_dump\ next to the exe; any other value is
 * the folder. Each texture is named
 *     <hash16>_<W>x<H>_<format>.png
 * hash16 is am_texdump_hash(): a 64-bit FNV-1a of the texture's level-0
 * bytes in guest memory, as the game uploaded them (swizzled), and for a
 * palettised one its 256-entry palette. A pack loader computes the same
 * value at upload time and finds the replacement by it (the Halo 2 port's
 * scheme). The game's textures come from its archives as compressed TIM2
 * images, converted at load, so this is the one place both meet.
 *
 * index.csv in the same folder lists every file: hash, size, NV2A format,
 * mip levels, and the first frame it was seen on. Textures the game keeps
 * rewriting (text drawn a glyph at a time, CPU-fed movie frames) are not
 * dumped: their contents never repeat.
 *
 * The PNG encoding (WIC) runs on a thread of its own; the GPU model's
 * thread only copies the pixels into a queue.
 */
#define COBJMACROS
#include <windows.h>
#ifdef _WIN32
#include <wincodec.h>
#define DIRSEP "\\"
#else
#include <sys/stat.h>
#include "../external/stb/stb_image_write.h"  /* src/linux/am_stb.c */
#define DIRSEP "/"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "am_texdump.h"

typedef struct Job {
    struct Job *next;
    uint64_t hash, image_hash;
    uint32_t w, h, fmt, levels, frame;
    uint32_t px[1];                         /* w*h, 0xAARRGGBB */
} Job;

static int s_on = -1;
static char s_dir[MAX_PATH];
static CRITICAL_SECTION s_lock;
static HANDLE s_event;
static Job *s_head, *s_tail;
static volatile LONG s_queued, s_written, s_skipped;

/* dumped hashes (open addressing) */
#define SEEN_BITS 16
static uint64_t s_seen[1u << SEEN_BITS];
static unsigned s_seen_n;

static int seen_add(uint64_t h)
{
    unsigned i = (unsigned)(h ^ (h >> 29)) & ((1u << SEEN_BITS) - 1);
    if (!h) h = 1;
    if (s_seen_n > (1u << SEEN_BITS) * 3 / 4) return 0;   /* full: stop dumping */
    while (s_seen[i]) {
        if (s_seen[i] == h) return 0;
        i = (i + 1) & ((1u << SEEN_BITS) - 1);
    }
    s_seen[i] = h;
    s_seen_n++;
    return 1;
}

uint64_t am_texdump_hash(const uint8_t *texels, uint32_t len, const uint8_t *palette)
{
    uint64_t h = 1469598103934665603ull;
    uint32_t i;
    for (i = 0; i < len; i++) { h ^= texels[i]; h *= 1099511628211ull; }
    if (palette)
        for (i = 0; i < 1024; i++) { h ^= palette[i]; h *= 1099511628211ull; }
    return h;
}

#ifdef _WIN32
static int write_png(const wchar_t *path, const uint32_t *px, uint32_t w, uint32_t h)
{
    IWICImagingFactory *fac = NULL;
    IWICStream *st = NULL;
    IWICBitmapEncoder *enc = NULL;
    IWICBitmapFrameEncode *fr = NULL;
    IPropertyBag2 *props = NULL;
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    int ok = 0;
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IWICImagingFactory, (void **)&fac))) return 0;
    if (SUCCEEDED(IWICImagingFactory_CreateStream(fac, &st))
        && SUCCEEDED(IWICStream_InitializeFromFilename(st, path, GENERIC_WRITE))
        && SUCCEEDED(IWICImagingFactory_CreateEncoder(fac, &GUID_ContainerFormatPng, NULL, &enc))
        && SUCCEEDED(IWICBitmapEncoder_Initialize(enc, (IStream *)st, WICBitmapEncoderNoCache))
        && SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &fr, &props))
        && SUCCEEDED(IWICBitmapFrameEncode_Initialize(fr, props))
        && SUCCEEDED(IWICBitmapFrameEncode_SetSize(fr, w, h))
        && SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(fr, &pf))
        && IsEqualGUID(&pf, &GUID_WICPixelFormat32bppBGRA)
        && SUCCEEDED(IWICBitmapFrameEncode_WritePixels(fr, h, w * 4, w * h * 4, (BYTE *)px))
        && SUCCEEDED(IWICBitmapFrameEncode_Commit(fr))
        && SUCCEEDED(IWICBitmapEncoder_Commit(enc)))
        ok = 1;
    if (props) IPropertyBag2_Release(props);
    if (fr) IWICBitmapFrameEncode_Release(fr);
    if (enc) IWICBitmapEncoder_Release(enc);
    if (st) IWICStream_Release(st);
    IWICImagingFactory_Release(fac);
    return ok;
}
#else
static int write_png(const char *path, const uint32_t *px, uint32_t w, uint32_t h)
{
    uint8_t *rgba = (uint8_t *)malloc((size_t)w * h * 4);
    size_t i;
    int ok;
    if (!rgba) return 0;
    for (i = 0; i < (size_t)w * h; i++) {             /* 0xAARRGGBB to R, G, B, A */
        uint32_t c = px[i];
        rgba[i * 4] = (uint8_t)(c >> 16); rgba[i * 4 + 1] = (uint8_t)(c >> 8);
        rgba[i * 4 + 2] = (uint8_t)c; rgba[i * 4 + 3] = (uint8_t)(c >> 24);
    }
    ok = stbi_write_png(path, (int)w, (int)h, 4, rgba, (int)w * 4) != 0;
    free(rgba);
    return ok;
}
#endif

static DWORD WINAPI writer(LPVOID unused)
{
    char csv[MAX_PATH];
    (void)unused;
#ifdef _WIN32
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
#endif
    snprintf(csv, sizeof csv, "%s" DIRSEP "index.csv", s_dir);
    if (GetFileAttributesA(csv) == INVALID_FILE_ATTRIBUTES) {
        FILE *f = fopen(csv, "w");
        if (f) { fputs("file,hash,image_hash,width,height,nv2a_format,mip_levels,first_frame\n", f); fclose(f); }
    }
    for (;;) {
        Job *j;
        WaitForSingleObject(s_event, 500);
        for (;;) {
            char name[96], path[MAX_PATH];
            wchar_t wpath[MAX_PATH];
            EnterCriticalSection(&s_lock);
            j = s_head;
            if (j) { s_head = j->next; if (!s_head) s_tail = NULL; }
            LeaveCriticalSection(&s_lock);
            if (!j) break;
            InterlockedDecrement(&s_queued);
            snprintf(name, sizeof name, "%016llx_%ux%u_f%02X.png", (unsigned long long)j->hash, j->w, j->h, j->fmt);
            snprintf(path, sizeof path, "%s" DIRSEP "%s", s_dir, name);
            if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
                InterlockedIncrement(&s_skipped);              /* from an earlier session */
            } else {
#ifdef _WIN32
                MultiByteToWideChar(CP_ACP, 0, path, -1, wpath, MAX_PATH);
                if (write_png(wpath, j->px, j->w, j->h)) {
#else
                (void)wpath;
                if (write_png(path, j->px, j->w, j->h)) {
#endif
                    FILE *f = fopen(csv, "a");
                    if (f) {
                        char ih[20] = "";
                        if (j->image_hash) snprintf(ih, sizeof ih, "%016llx", (unsigned long long)j->image_hash);
                        fprintf(f, "%s,%016llx,%s,%u,%u,0x%02X,%u,%u\n", name, (unsigned long long)j->hash, ih,
                                j->w, j->h, j->fmt, j->levels, j->frame);
                        fclose(f);
                    }
                    InterlockedIncrement(&s_written);
                }
            }
            free(j);
        }
    }
    return 0;
}

int am_texdump_on(void)
{
    if (s_on < 0) {
        const char *e = getenv("AM_TEX_DUMP");
        s_on = 0;
        if (e && *e && strcmp(e, "0")) {
            if (!strcmp(e, "1")) {
                char *slash;
                GetModuleFileNameA(NULL, s_dir, sizeof s_dir);
                slash = strrchr(s_dir, '\\');
                if (slash) strcpy(slash + 1, "textures_dump"); else strcpy(s_dir, "textures_dump");
#ifndef _WIN32
                { char *c; for (c = s_dir; *c; c++) if (*c == '\\') *c = '/'; }   /* stb opens it as given */
#endif
            } else
                snprintf(s_dir, sizeof s_dir, "%s", e);
            CreateDirectoryA(s_dir, NULL);
            InitializeCriticalSection(&s_lock);
            s_event = CreateEventA(NULL, FALSE, FALSE, NULL);
            CloseHandle(CreateThread(NULL, 0, writer, NULL, 0, NULL));
            s_on = 1;
            fprintf(stderr, "[TEXDUMP] saving every new texture to %s\n", s_dir);
        }
    }
    return s_on;
}

void am_texdump_add(uint64_t hash, uint64_t image_hash, const uint32_t *argb, uint32_t w, uint32_t h,
                    uint32_t fmt, uint32_t levels, uint32_t frame)
{
    Job *j;
    if (!am_texdump_on() || !seen_add(hash)) return;
    j = (Job *)malloc(sizeof *j + (size_t)w * h * 4);
    if (!j) return;
    j->next = NULL; j->hash = hash; j->image_hash = image_hash; j->w = w; j->h = h; j->fmt = fmt; j->levels = levels; j->frame = frame;
    memcpy(j->px, argb, (size_t)w * h * 4);
    EnterCriticalSection(&s_lock);
    if (s_tail) s_tail->next = j; else s_head = j;
    s_tail = j;
    LeaveCriticalSection(&s_lock);
    InterlockedIncrement(&s_queued);
    SetEvent(s_event);
}

void am_texdump_report(void)
{
    if (s_on == 1)
        fprintf(stderr, "[TEXDUMP] %ld textures saved, %ld already there, %ld waiting; %u seen this session\n",
                (long)s_written, (long)s_skipped, (long)s_queued, s_seen_n);
}
