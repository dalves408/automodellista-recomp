/*
 * am_border.c -- see am_border.h.
 *
 * A border is one picture for the whole screen. It is scaled to cover the
 * window and only what shows beside the game's picture is kept: two strips,
 * left and right or above and below, made once at the window's own pixels.
 * On a wide screen shape the game's movies stay 4:3 inside its picture: two
 * more strips go over the black there while one plays.
 * Drawing them is then a plain copy of the strips, nothing under the game's
 * picture, so a border costs a slow phone next to nothing.
 *
 * Reading the file (stb_image) and scaling happen on a thread of their own.
 * Until the new strips are ready the old ones stay, stretched if need be.
 */
#define COBJMACROS
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_border.h"
#include "am_config.h"
#include "../external/stb/stb_image.h"        /* src/linux/am_stb.c */

#ifdef __ANDROID__
#define MAX_SIDE  4096                        /* a picture's width and height */
#else
#define MAX_SIDE  8192
#endif
#define MAX_FILE  (64L * 1024 * 1024)

typedef struct { int x, y, w, h; } Box;

typedef struct {
    char name[AM_BORDER_NAME];
    int W, H, n, outer;                       /* box[outer..n-1]: beside a movie */
    Box box[AM_BORDER_STRIPS];
} Want;

typedef struct {
    Want want;
    unsigned char *px[AM_BORDER_STRIPS];                     /* B8G8R8A8, NULL: failed */
} Job;

static char s_name[AM_BORDER_NAME];           /* under s_lock */
static volatile LONG s_lock;
static volatile LONG s_changed = 1;

static Want s_now;                            /* the render thread's: what was last asked for */
static Box s_shown[AM_BORDER_STRIPS];
static int s_nshown;
static ID3D11ShaderResourceView *s_srv[AM_BORDER_STRIPS];
static Job *s_job;                            /* the thread's while s_state is 1 */
static volatile LONG s_state;                 /* 0 none, 1 working, 2 done */

static void lock(void)   { while (InterlockedExchange(&s_lock, 1)) Sleep(0); }
static void unlock(void) { InterlockedExchange(&s_lock, 0); }

void am_border_set(const char *name)
{
    if (!name || !_stricmp(name, "off")) name = "";
    lock();
    snprintf(s_name, sizeof s_name, "%s", name);
    unlock();
    InterlockedExchange(&s_changed, 1);
}

/* ---- the thread ------------------------------------------------------------- */

static unsigned char *load(const char *path, int *w, int *h)
{
    FILE *f = fopen(path, "rb");
    unsigned char *data, *px = NULL;
    long size;
    int comp = 0;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);
    data = size > 0 && size <= MAX_FILE ? (unsigned char *)malloc((size_t)size) : NULL;
    if (data && fread(data, 1, (size_t)size, f) == (size_t)size &&
        stbi_info_from_memory(data, (int)size, w, h, &comp) && *w > 0 && *h > 0 && *w <= MAX_SIDE && *h <= MAX_SIDE)
        px = stbi_load_from_memory(data, (int)size, w, h, &comp, 4);
    fclose(f);
    free(data);
    return px;
}

/* One line of the scaling, along x or y: for each of the n window pixels from
 * `first`, the source pixels it is made of and their shares (a tent, as wide
 * as the step when the picture shrinks). */
typedef struct { int from, count; float *share; } Tap;

static Tap *taps(int first, int n, int window, int source, float scale, float **mem)
{
    float r = scale < 1.0f ? 1.0f / scale : 1.0f;
    int most = (int)(2.0f * r) + 3, i, k;
    Tap *t = (Tap *)malloc((size_t)n * sizeof *t);
    *mem = (float *)malloc((size_t)n * (size_t)most * sizeof(float));
    if (!t || !*mem) { free(t); free(*mem); *mem = NULL; return NULL; }
    for (i = 0; i < n; i++) {
        float c = ((float)(first + i) + 0.5f - window * 0.5f) / scale + source * 0.5f - 0.5f, sum = 0.0f;
        int a = (int)ceilf(c - r), b = (int)floorf(c + r);
        if (a < 0) a = 0;
        if (b > source - 1) b = source - 1;
        if (a > source - 1) a = source - 1;
        if (b < a) b = a;
        if (b - a >= most) b = a + most - 1;
        t[i].from = a; t[i].count = b - a + 1; t[i].share = *mem + (size_t)i * (size_t)most;
        for (k = a; k <= b; k++) {
            float v = 1.0f - fabsf((float)k - c) / r;
            t[i].share[k - a] = v > 0.0f ? v : 0.0f;
            sum += t[i].share[k - a];
        }
        if (sum <= 0.0f) { t[i].share[0] = 1.0f; t[i].count = 1; sum = 1.0f; }
        for (k = 0; k < t[i].count; k++) t[i].share[k] /= sum;
    }
    return t;
}

static unsigned char *strip(const unsigned char *src, int sw, int sh, const Want *q, const Box *b)
{
    float sx = (float)q->W / sw, sy = (float)q->H / sh, scale = sx > sy ? sx : sy;
    float *mx = NULL, *my = NULL;
    Tap *tx = taps(b->x, b->w, q->W, sw, scale, &mx), *ty = taps(b->y, b->h, q->H, sh, scale, &my);
    unsigned char *out = (unsigned char *)malloc((size_t)b->w * b->h * 4);
    int x, y, i, j;
    if (tx && ty && out)
        for (y = 0; y < b->h; y++)
            for (x = 0; x < b->w; x++) {
                float c[3] = { 0, 0, 0 };
                unsigned char *d = out + ((size_t)y * b->w + x) * 4;
                for (j = 0; j < ty[y].count; j++) {
                    const unsigned char *p = src + ((size_t)(ty[y].from + j) * sw + tx[x].from) * 4;
                    for (i = 0; i < tx[x].count; i++, p += 4) {
                        float s = ty[y].share[j] * tx[x].share[i] * (p[3] / 255.0f);   /* see-through: black behind */
                        c[0] += p[0] * s; c[1] += p[1] * s; c[2] += p[2] * s;
                    }
                }
                d[0] = (unsigned char)(c[2] + 0.5f); d[1] = (unsigned char)(c[1] + 0.5f);
                d[2] = (unsigned char)(c[0] + 0.5f); d[3] = 255;
            }
    else { free(out); out = NULL; }
    free(tx); free(ty); free(mx); free(my);
    return out;
}

static DWORD WINAPI worker(LPVOID arg)
{
    Job *j = (Job *)arg;
    char path[MAX_PATH];
    int w = 0, h = 0, i;
    unsigned char *src = NULL;
    DWORD t = GetTickCount();
    if (!am_border_file(j->want.name, (float)j->want.W / (float)j->want.H, path, sizeof path))
        fprintf(stderr, "[BORDER] no picture named \"%s\" in the borders folder\n", j->want.name);
    else if (!(src = load(path, &w, &h)))
        fprintf(stderr, "[BORDER] cannot read %s (a PNG or JPG, at most %dx%d)\n", path, MAX_SIDE, MAX_SIDE);
    else {
        for (i = 0; i < j->want.n; i++) j->px[i] = strip(src, w, h, &j->want, &j->want.box[i]);
        fprintf(stderr, "[BORDER] %s %dx%d for a %dx%d screen, %lu ms\n", j->want.name, w, h, j->want.W, j->want.H,
                (unsigned long)(GetTickCount() - t));
    }
    free(src);                                /* stbi_image_free is free() here */
    InterlockedExchange(&s_state, 2);
    return 0;
}

/* ---- the render thread ------------------------------------------------------- */

static void drop(void)
{
    int i;
    for (i = 0; i < AM_BORDER_STRIPS; i++) if (s_srv[i]) { ID3D11ShaderResourceView_Release(s_srv[i]); s_srv[i] = NULL; }
    s_nshown = 0;
}

static void take(ID3D11Device *dev, Job *j)
{
    int i;
    drop();
    for (i = 0; i < j->want.n; i++) {
        D3D11_TEXTURE2D_DESC td;
        D3D11_SUBRESOURCE_DATA sd;
        ID3D11Texture2D *t = NULL;
        if (!j->px[i]) continue;
        memset(&td, 0, sizeof td); memset(&sd, 0, sizeof sd);
        td.Width = (UINT)j->want.box[i].w; td.Height = (UINT)j->want.box[i].h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        sd.pSysMem = j->px[i]; sd.SysMemPitch = td.Width * 4;
        if (SUCCEEDED(ID3D11Device_CreateTexture2D(dev, &td, &sd, &t))) {
            ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)t, NULL, &s_srv[i]);
            ID3D11Texture2D_Release(t);
        }
    }
    s_nshown = j->want.n;
    memcpy(s_shown, j->want.box, sizeof s_shown);
}

int am_border_strips(ID3D11Device *dev, int W, int H, float x, float y, float w, float h, float mid, int movie,
                     AmBorderStrip out[AM_BORDER_STRIPS])
{
    Want q;
    int i, n = 0;
    int l = (int)ceilf(x), r = (int)floorf(x + w), t = (int)ceilf(y), b = (int)floorf(y + h);

    memset(&q, 0, sizeof q);
    q.W = W; q.H = H;
    if (l >= 2) {
        q.n = 2;
        q.box[0].w = l; q.box[0].h = H;
        q.box[1].x = r; q.box[1].w = W - r; q.box[1].h = H;
    } else if (t >= 2) {
        q.n = 2;
        q.box[0].w = W; q.box[0].h = t;
        q.box[1].y = b; q.box[1].w = W; q.box[1].h = H - b;
    }
    q.outer = q.n;
    if (mid > 0.0f && mid < w - 4.0f) {
        int x0 = (int)floorf(x), x1 = (int)ceilf(x + w), y0 = (int)floorf(y), y1 = (int)ceilf(y + h);
        Box *m = &q.box[q.n];
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > W) x1 = W;
        if (y1 > H) y1 = H;
        m[0].x = x0; m[0].w = (int)ceilf(x + (w - mid) * 0.5f) - x0;
        m[1].x = (int)floorf(x + (w + mid) * 0.5f); m[1].w = x1 - m[1].x;
        m[0].y = m[1].y = y0; m[0].h = m[1].h = y1 - y0;
        q.n += 2;
    }
    if (s_state == 2) {
        take(dev, s_job);
        for (i = 0; i < AM_BORDER_STRIPS; i++) free(s_job->px[i]);
        free(s_job);
        s_job = NULL;
        InterlockedExchange(&s_state, 0);
    }
    if (InterlockedExchange(&s_changed, 0)) {
        lock(); memcpy(q.name, s_name, sizeof q.name); unlock();
    } else
        memcpy(q.name, s_now.name, sizeof q.name);
    if (!q.name[0] || !q.n) {                 /* black, or no space beside the picture */
        if (s_nshown && !s_state) drop();
        s_now = q;
        return 0;
    }
    if (s_state) {                            /* one at a time; what has changed since is asked for next */
        if (strcmp(q.name, s_now.name)) InterlockedExchange(&s_changed, 1);
    } else if (memcmp(&q, &s_now, sizeof q)) {
        Job *j = (Job *)calloc(1, sizeof *j);
        HANDLE th;
        s_now = q;
        if (j) {
            j->want = q; s_job = j;
            InterlockedExchange(&s_state, 1);
            th = CreateThread(NULL, 0, worker, j, 0, NULL);
            if (th) CloseHandle(th);
            else { free(j); s_job = NULL; InterlockedExchange(&s_state, 0); }
        }
    }
    if (s_nshown != q.n || (s_shown[0].y == s_shown[1].y) != (q.box[0].y == q.box[1].y)) return 0;   /* sides, or above and below */
    for (i = 0; i < q.n; i++) {
        if (!s_srv[i] || (i >= q.outer && !movie)) continue;
        out[n].over = i >= q.outer;
        out[n].srv = s_srv[i];
        out[n].x = (float)q.box[i].x; out[n].y = (float)q.box[i].y;
        out[n].w = (float)q.box[i].w; out[n].h = (float)q.box[i].h;
        n++;
    }
    return n;
}
