/* Custom music.
 *
 * The game's music is CRI ADX tracks in game\src\afs\afs00.afs (stereo, 48 kHz; the race tracks loop). A player puts
 * .ogg, .mp3, .wav or .adx files in the music folder beside the exe, named after the song each one replaces
 * (music\README.md has the names). At start each one is decoded, resampled to 48 kHz stereo and encoded to ADX like
 * the game's own tracks, and kept in SaveData\music_cache, so only the first start after a song is added or changed
 * takes longer. The game is then shown an afs00.afs with those tracks in place (xbox_FileRemap, toolkit patch
 * xboxrecomp-zzzzzzzz-file-remap): put together from the original file and the cache as the game reads it, so the
 * file on the drive is not changed and nothing large is held in memory.
 *
 * The game's CRI library finds an entry by adding up the sizes of the entries before it (not by the offsets in the
 * archive's table), so a longer or shorter song moves every entry after it; the table is rewritten to match.
 *
 * Each race song (Track 01 to 16 of the remix room) is in the archive twice: the race's looped edit, and the remix
 * room's full version, which plays once. A player's song replaces both. It loops in races from its start, or from
 * loop_start in music\music.ini, or from the LOOPSTART tag that game rips in .ogg often carry. music.ini, one section
 * per song name:
 *     [take_it]
 *     loop_start = 12.5   ; seconds; the loop runs from here to the end (or to loop_end)
 *     loop_end = 95       ; seconds; the song is cut here
 *     loop = off          ; on or off; default: as the game's track
 *     volume = 80         ; percent, default 100: on top of the level below
 *     level = off         ; on (default): as loud as the game's track it replaces (below)
 *
 * Level: each song is made as loud as the game's track it replaces. Both are measured as EBU R128 / ITU-R BS.1770
 * loudness (K-weighted, gated: a quiet intro or ending does not count), the song is turned up or down to match
 * (-20 to +15 dB), and a look-ahead peak limiter keeps a song turned up from clipping.
 *
 * Which entry is which: the race BGM picker sub_00013760 (its jump table at 0x13894), the remix room's table at
 * 0x3A2348, and the entry each screen passes to sub_000136D0 (the BGM channel's current entry is kept at 0x32A480).
 * The other_NN entries are played by Garage Life screens not pinned down yet. 35, 50, 51 and 243 are never played.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <wchar.h>
#include <stddef.h>
#ifndef _WIN32
#include "am_wide.h"            /* Linux: these W functions on wchar_t (src/linux) */
#endif

#include "../external/dr_libs/dr_wav.h"
#include "../external/dr_libs/dr_mp3.h"
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "../external/stb/stb_vorbis.c"

/* The toolkit's file remap (kernel.h): voff..voff+len of the file is read from sources[src] at soff; zeros if src < 0. */
typedef struct { unsigned long long voff, len, soff; int src; } am_seg;
extern int xbox_FileRemap(const char *path, unsigned long long size, const am_seg *segs, int nsegs,
                          const char *const *sources, int nsources);

#define RATE        48000
#define ADX_HDR     0x800               /* header size, as the game's looped tracks */
#define SECTOR      0x800               /* the archive's entries start on 2 KB sectors */
#define CACHE_FMT   "adx4L"             /* part of the cache key: change it when the encoder changes */
#define BGM_FID     0x0032A480u         /* the BGM channel's current entry (sub_000136D0) */

/* The songs a player can replace. fid: the entry the game plays; alt: the same song's other entry (the remix room's
 * full version of a race song), or -1; mute: entries that play along with fid and go quiet with a player's song. */
typedef struct { const char *name, *title; short fid, alt, mute[2]; } am_track;
static const am_track k_tracks[] = {
    { "full_scaled",     "Full Scaled",      3,  36, {-1,-1} },
    { "no_fazin",        "No fazin'",        4,  37, {-1,-1} },
    { "feasible",        "Feasible...",      5,  38, {-1,-1} },
    { "outer_limit",     "Outer limit",      6,  39, {-1,-1} },
    { "sit",             "S.I.T",            7,  40, {-1,-1} },
    { "take_it",         "Take it !",        8,  41, {-1,-1} },
    { "cruisin",         "Cruisin'",         9,  42, {-1,-1} },
    { "in_the_light",    "In the light",     10, 43, {-1,-1} },
    { "opaque_air",      "Opaque air",       11, 44, {-1,-1} },
    { "xfer",            "XFER",             12, 45, {-1,-1} },
    { "master_stroke",   "Master Stroke",    13, 46, {-1,-1} },
    { "stout_heart",     "Stout Heart",      14, 47, {-1,-1} },
    { "cant_miss_it",    "Can't Miss it",    15, 48, {-1,-1} },
    { "quartet_star",    "Quartet Star",     16, 49, {-1,-1} },
    { "springfield_ave", "Springfield Ave.", 220, 221, {-1,-1} },
    { "upper",           "Upper",            1,  -1, {-1,-1} },
    { "white_heat",      "White Heat",       240, -1, {-1,-1} },
    { "on_the_hands",    "On The Hands",     242, -1, {-1,-1} },
    { "capcom_logo",     "Capcom logo",      0,  -1, {-1,-1} },
    { "main_menu",       "Main menu",        17, -1, {18, 19} },
    { "garage_entry",    "Garage Life entry", 20, -1, {-1,-1} },
    { "theater_menu",    "VJ & theater",     21, -1, {-1,-1} },
    { "garage",          "Garage",           28, -1, {-1,-1} },
    { "course_intro",    "Course intro",     34, -1, {-1,-1} },
    { "other_02",        "02",               2,  -1, {-1,-1} },
    { "other_22",        "22",               22, -1, {-1,-1} },
    { "other_23",        "23",               23, -1, {-1,-1} },
    { "other_24",        "24",               24, -1, {-1,-1} },
    { "other_25",        "25",               25, -1, {-1,-1} },
    { "other_26",        "26",               26, -1, {-1,-1} },
    { "other_27",        "27",               27, -1, {-1,-1} },
    { "other_29",        "29",               29, -1, {-1,-1} },
    { "other_30",        "30",               30, -1, {-1,-1} },
    { "other_31",        "31",               31, -1, {-1,-1} },
    { "other_32",        "32",               32, -1, {-1,-1} },
    { "other_33",        "33",               33, -1, {-1,-1} },
};
#define NTRACKS ((int)(sizeof k_tracks / sizeof k_tracks[0]))
/* The remix room's numbers, "track_01" to "track_18", as other names for the same songs. */
static const signed char k_room[18] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 14, 16, 17 };
/* The race's "select BGM" numbers, "BGM 01" to "BGM 15" (the names the README gives): BGM n is k_tracks[k_bgm[n-1]]
 * (the picker sub_00013760 plays fid 220, 5, 4, 8, 7, 3, 9, 12, 13, 14, 11, 10, 15, 16, 6 for BGM 01 to 15). */
static const signed char k_bgm[15] = { 14, 2, 1, 5, 4, 0, 6, 9, 10, 11, 8, 7, 12, 13, 3 };

static int bgm_number(int idx)          /* the race BGM number of track idx, 0 if it has none */
{
    int i;
    for (i = 0; i < 15; i++) if (k_bgm[i] == idx) return i + 1;
    return 0;
}

static WCHAR s_dir[MAX_PATH];           /* <exe dir>\music */
static uint8_t s_mine[NTRACKS];         /* track i is the player's */
static char s_name[NTRACKS][48];        /* the name the player gave it ("BGM 04 - My Song"): the F1 menu shows it */
static volatile LONG s_ready;

static void be16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t rbe32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t rle32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }

static uint8_t *read_all(const WCHAR *path, size_t *size)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    LARGE_INTEGER sz;
    uint8_t *buf = NULL;
    size_t got = 0;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < (1ll << 30) && (buf = (uint8_t *)malloc((size_t)sz.QuadPart)) != NULL) {
        while (got < (size_t)sz.QuadPart) {
            DWORD r = 0, want = (DWORD)((size_t)sz.QuadPart - got > (16u << 20) ? (16u << 20) : (size_t)sz.QuadPart - got);
            if (!ReadFile(h, buf + got, want, &r, NULL) || !r) break;
            got += r;
        }
        if (got != (size_t)sz.QuadPart) { free(buf); buf = NULL; }
    }
    CloseHandle(h);
    if (buf) *size = got;
    return buf;
}

static int write_all(const WCHAR *path, const void *data, size_t size)
{
    WCHAR tmp[MAX_PATH];
    HANDLE h;
    DWORD w = 0;
    int ok;
    _snwprintf(tmp, MAX_PATH, L"%s.tmp", path);
    h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(h, data, (DWORD)size, &w, NULL) && w == size;
    CloseHandle(h);
    if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(tmp);
    return ok;
}

/* ---- Decoding: any of the formats to 2-channel float -------------------------------------------------------------- */

typedef struct {
    float *pcm;                         /* interleaved stereo */
    size_t frames;
    unsigned rate;
    long long tag_start, tag_end;       /* loop from the file's tags, in its own samples; -1 none */
} pcm_t;

static float *to_stereo(float *in, size_t frames, unsigned ch)
{
    float *out;
    size_t i;
    if (ch == 2) return in;
    out = (float *)malloc(frames * 2 * sizeof(float));
    if (out)
        for (i = 0; i < frames; i++) {
            out[2 * i] = in[i * ch];
            out[2 * i + 1] = in[i * ch + (ch > 1 ? 1 : 0)];
        }
    return out;
}

static long long tag_value(const char *c, const char *key)
{
    size_t n = strlen(key);
    if (_strnicmp(c, key, n) || c[n] != '=') return -1;
    return _atoi64(c + n + 1);
}

static int decode(const uint8_t *data, size_t size, const WCHAR *ext, pcm_t *p)
{
    float *raw = NULL;
    unsigned ch = 0;
    memset(p, 0, sizeof *p);
    p->tag_start = p->tag_end = -1;
    if (!_wcsicmp(ext, L"wav")) {
        drwav_uint64 n = 0;
        raw = drwav_open_memory_and_read_pcm_frames_f32(data, size, &ch, &p->rate, &n, NULL);
        p->frames = (size_t)n;
        if (raw && ch != 2) { p->pcm = to_stereo(raw, p->frames, ch); drwav_free(raw, NULL); }
        else p->pcm = raw;
    } else if (!_wcsicmp(ext, L"mp3")) {
        drmp3_config cfg = {0};
        drmp3_uint64 n = 0;
        raw = drmp3_open_memory_and_read_pcm_frames_f32(data, size, &cfg, &n, NULL);
        ch = cfg.channels; p->rate = cfg.sampleRate; p->frames = (size_t)n;
        if (raw && ch != 2) { p->pcm = to_stereo(raw, p->frames, ch); drmp3_free(raw, NULL); }
        else p->pcm = raw;
    } else if (!_wcsicmp(ext, L"ogg")) {
        int err = 0, i;
        long long len_tag = -1;
        stb_vorbis *v = stb_vorbis_open_memory(data, (int)size, &err, NULL);
        stb_vorbis_info info;
        stb_vorbis_comment cm;
        size_t cap, got = 0;
        if (!v) return 0;
        info = stb_vorbis_get_info(v);
        cm = stb_vorbis_get_comment(v);
        for (i = 0; i < cm.comment_list_length; i++) {
            long long x;
            if ((x = tag_value(cm.comment_list[i], "LOOPSTART")) >= 0) p->tag_start = x;
            if ((x = tag_value(cm.comment_list[i], "LOOPEND")) >= 0) p->tag_end = x;
            if ((x = tag_value(cm.comment_list[i], "LOOPLENGTH")) >= 0) len_tag = x;
        }
        if (len_tag > 0 && p->tag_start >= 0 && p->tag_end < 0) p->tag_end = p->tag_start + len_tag;
        p->rate = info.sample_rate;
        cap = stb_vorbis_stream_length_in_samples(v);
        if (!cap) cap = (size_t)info.sample_rate * 60;
        p->pcm = (float *)malloc(cap * 2 * sizeof(float));
        while (p->pcm) {
            int n;
            if (got == cap) {
                float *more = (float *)realloc(p->pcm, cap * 2 * 2 * sizeof(float));
                if (!more) { free(p->pcm); p->pcm = NULL; break; }
                p->pcm = more; cap *= 2;
            }
            n = stb_vorbis_get_samples_float_interleaved(v, 2, p->pcm + got * 2, (int)((cap - got) * 2 > 0x40000000 ? 0x40000000 : (cap - got) * 2));
            if (n <= 0) break;
            got += (size_t)n;
        }
        p->frames = got;
        stb_vorbis_close(v);
        return p->pcm && p->frames && p->rate;
    }
    if (p->pcm != raw && raw == NULL) return 0;
    return p->pcm && p->frames && p->rate;
}

static void pcm_free(pcm_t *p, const WCHAR *ext)
{
    if (!p->pcm) return;
    /* the wav and mp3 buffers come from the decoders (malloc by default), as do the copies made here */
    if (!_wcsicmp(ext, L"wav")) drwav_free(p->pcm, NULL);
    else if (!_wcsicmp(ext, L"mp3")) drmp3_free(p->pcm, NULL);
    else free(p->pcm);
    p->pcm = NULL;
}

/* ---- Resampling to 48 kHz: windowed sinc ------------------------------------------------------------------------- */

#define RS_ZC   16                      /* zero crossings each side */
#define RS_RES  512                     /* table steps per zero crossing */
#define RS_PHASES_MAX 2048              /* rates whose ratio to 48 kHz needs more phases take the table path */

static float s_kern[RS_ZC * RS_RES + 2]; /* sinc with a Blackman window, |x| in zero crossings */

static void kern_init(void)
{
    const double pi = 3.14159265358979;
    int k;
    for (k = 0; k <= RS_ZC * RS_RES + 1; k++) {
        double x = (double)k / RS_RES, sn = x == 0 ? 1.0 : sin(pi * x) / (pi * x);
        double w = x >= RS_ZC ? 0.0 : 0.42 + 0.5 * cos(pi * x / RS_ZC) + 0.08 * cos(2 * pi * x / RS_ZC);
        s_kern[k] = (float)(sn * w);
    }
}

static double kern(double x)            /* x >= 0, in zero crossings */
{
    double q = x * RS_RES;
    int k = (int)q;
    if (k >= RS_ZC * RS_RES) return 0;
    return s_kern[k] + (s_kern[k + 1] - s_kern[k]) * (q - k);
}

static unsigned gcd(unsigned a, unsigned b) { while (b) { unsigned t = a % b; a = b; b = t; } return a; }

static float *resample(const float *in, size_t n, unsigned rate, size_t *out_n)
{
    const double step = (double)rate / RATE;        /* input samples per output sample */
    const double fc = step > 1.0 ? 0.97 / step : 1.0;  /* cut-off, relative to the input's Nyquist */
    const int K = (int)ceil(RS_ZC / fc);            /* taps each side */
    const unsigned g = gcd(rate, RATE), L = RATE / g, M = rate / g;   /* output i sits at input i*M/L */
    size_t m = (size_t)((unsigned long long)n * L / M), i;
    float *out = (float *)malloc((m ? m : 1) * 2 * sizeof(float)), *w = NULL;
    if (!out) return NULL;
    if (L <= RS_PHASES_MAX && (w = (float *)malloc((size_t)L * 2 * K * sizeof(float))) != NULL) {
        unsigned ph;                    /* polyphase: each phase's taps, normalised, once */
        for (ph = 0; ph < L; ph++) {
            double frac = (double)ph / L, sum = 0;
            int k;
            for (k = 0; k < 2 * K; k++) sum += (w[ph * 2 * K + k] = (float)kern(fabs((double)(K - 1 - k) + frac) * fc));
            if (sum > 1e-9) for (k = 0; k < 2 * K; k++) w[ph * 2 * K + k] = (float)(w[ph * 2 * K + k] / sum);
        }
    }
    for (i = 0; i < m; i++) {
        unsigned long long pos = (unsigned long long)i * M;
        long long c = (long long)(pos / L), j0 = c - K + 1;
        double l = 0, r = 0;
        int k;
        if (w) {
            const float *wp = w + (size_t)(pos % L) * 2 * K;
            if (j0 >= 0 && j0 + 2 * K <= (long long)n) {
                const float *x = in + 2 * j0;
                for (k = 0; k < 2 * K; k++) { l += x[2 * k] * wp[k]; r += x[2 * k + 1] * wp[k]; }
            } else
                for (k = 0; k < 2 * K; k++) {
                    long long j = j0 + k;
                    if (j < 0 || j >= (long long)n) continue;
                    l += in[2 * j] * wp[k]; r += in[2 * j + 1] * wp[k];
                }
        } else {                        /* an odd rate: the kernel per tap */
            double t = (double)pos / L, norm = 0;
            for (k = 0; k < 2 * K; k++) {
                long long j = j0 + k;
                double wt;
                if (j < 0 || j >= (long long)n) continue;
                wt = kern(fabs(t - (double)j) * fc);
                l += in[2 * j] * wt; r += in[2 * j + 1] * wt; norm += wt;
            }
            if (norm > 1e-9) { l /= norm; r /= norm; }
        }
        out[2 * i] = (float)l;
        out[2 * i + 1] = (float)r;
    }
    free(w);
    *out_n = m;
    return out;
}

/* ---- level: loudness (ITU-R BS.1770) and a peak limiter ------------------------------------------------------------- */

/* Loudness in LUFS of 48 kHz audio, ch channels interleaved, -1..1: K-weighted (BS.1770's two filters at 48 kHz),
 * 400 ms blocks every 100 ms, gated at -70 LUFS and 10 LU under the ungated mean. Below -70: -100. */
static double lufs(const float *x, size_t frames, int ch)
{
    const size_t sub = RATE / 10;
    size_t nsub = frames / sub, i, b, used = 0;
    double *ms, mean = 0.0, gate, sum = 0.0;
    int c;
    if (nsub < 4 || (ms = (double *)calloc(nsub, sizeof *ms)) == NULL) return -100.0;
    for (c = 0; c < ch && c < 2; c++) {
        double s1 = 0, s2 = 0, h1 = 0, h2 = 0;    /* the shelf's and the high-pass's state (direct form II) */
        for (i = 0; i < nsub * sub; i++) {
            double v = x[i * ch + c], w, y;
            w = v + 1.69065929318241 * s1 - 0.73248077421585 * s2;
            y = 1.53512485958697 * w - 2.69169618940638 * s1 + 1.19839281085285 * s2;
            s2 = s1; s1 = w;
            w = y + 1.99004745483398 * h1 - 0.99007225036621 * h2;
            y = w - 2.0 * h1 + h2;
            h2 = h1; h1 = w;
            ms[i / sub] += y * y;
        }
    }
    for (b = 0; b < nsub; b++) ms[b] /= (double)sub;
    /* 400 ms blocks: four 100 ms parts */
    for (b = 0; b + 3 < nsub; b++) {
        double z = (ms[b] + ms[b + 1] + ms[b + 2] + ms[b + 3]) / 4.0;
        if (z > 1e-7) { mean += z; used++; }          /* -70 LUFS */
    }
    if (!used) { free(ms); return -100.0; }
    gate = mean / (double)used * 0.1;                  /* 10 LU under */
    used = 0;
    for (b = 0; b + 3 < nsub; b++) {
        double z = (ms[b] + ms[b + 1] + ms[b + 2] + ms[b + 3]) / 4.0;
        if (z > 1e-7 && z >= gate) { sum += z; used++; }
    }
    free(ms);
    return used ? -0.691 + 10.0 * log10(sum / (double)used) : -100.0;
}

static unsigned rbe16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static int clamp16(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

/* The loudness of a game track (ADX): its first two minutes. */
static double adx_lufs(const uint8_t *b, size_t n)
{
    size_t hs, frames, f, p;
    int ch, k, j, c1, c2;
    float *x;
    double a, bb, c, l;
    if (n < 0x20 || b[0] != 0x80) return 0.0;
    hs = ((size_t)b[2] << 8 | b[3]) + 4;
    ch = b[7];
    if (ch < 1 || ch > 2 || rbe16(b + 0x10) == 0 || rbe32(b + 8) != RATE) return 0.0;
    a = sqrt(2.0) - cos(2.0 * 3.14159265358979 * rbe16(b + 0x10) / RATE); bb = sqrt(2.0) - 1.0;
    c = (a - sqrt((a + bb) * (a - bb))) / bb;
    c1 = (int)floor(c * 8192.0); c2 = (int)floor(c * c * -4096.0);
    frames = n > hs ? (n - hs) / (18 * (size_t)ch) : 0;
    if (frames > (size_t)RATE * 120 / 32) frames = (size_t)RATE * 120 / 32;
    if (frames < 64 || (x = (float *)malloc(frames * 32 * ch * sizeof *x)) == NULL) return 0.0;
    {
        int h1[2] = { 0, 0 }, h2[2] = { 0, 0 };
        for (f = 0, p = hs; f < frames; f++)
            for (k = 0; k < ch; k++, p += 18) {
                int scale = rbe16(b + p) + 1;
                for (j = 0; j < 32; j++) {
                    int nib = (b[p + 2 + j / 2] >> (j & 1 ? 0 : 4)) & 15, s;
                    if (nib >= 8) nib -= 16;
                    s = clamp16(nib * scale + ((c1 * h1[k] + c2 * h2[k]) >> 12));
                    h2[k] = h1[k]; h1[k] = s;
                    x[(f * 32 + j) * ch + k] = s / 32768.0f;
                }
            }
    }
    l = lufs(x, frames * 32, ch);
    free(x);
    return l > -99.0 ? l : 0.0;
}

/* Turn stereo audio up or down by gain and keep its peaks under -1 dBFS: the gain each sample needs, its minimum
 * over the next 10 ms, averaged over 10 ms (so it is down before a peak arrives), and recovering over ~150 ms. */
static void apply_level(float *x, size_t frames, double gain)
{
    enum { L = RATE / 100 };
    const float thr = 0.891f;
    float peak = 0.0f;
    size_t i;
    for (i = 0; i < frames * 2; i++) { float v = fabsf(x[i]); if (v > peak) peak = v; }
    if (peak * gain <= thr) {
        for (i = 0; i < frames * 2; i++) x[i] *= (float)gain;
        return;
    }
    {
        static __declspec(thread) float qv[L + 1], ring[L];
        static __declspec(thread) size_t qi[L + 1];
        size_t qh = 0, qn = 0, t;
        double avg = 0.0, rel = 1.0;
        const double k = 1.0 - exp(-1.0 / (0.15 * RATE));
        memset(ring, 0, sizeof ring);
        for (t = 0; t < frames + 2 * L; t++) {
            /* need[t]: the gain that keeps sample t under thr */
            if (t < frames) {
                float a = fabsf(x[t * 2]), b = fabsf(x[t * 2 + 1]), m = (a > b ? a : b) * (float)gain;
                float need = m > thr ? thr / m : 1.0f;
                while (qn && qv[(qh + qn - 1) % (L + 1)] >= need) qn--;
                qv[(qh + qn) % (L + 1)] = need; qi[(qh + qn) % (L + 1)] = t; qn++;
            }
            if (t >= L - 1) {                     /* min over [t-L+1, t]: for sample s = t-L+1 */
                size_t s = t - (L - 1);
                float mn;
                while (qn && qi[qh] < s) { qh = (qh + 1) % (L + 1); qn--; }
                mn = qn ? qv[qh] : 1.0f;
                avg += mn - ring[s % L]; ring[s % L] = mn;
                if (s >= L - 1) {                 /* average over [s-L+1, s]: for sample o = s */
                    size_t o = s;
                    double g = avg / L;
                    rel = rel + (1.0 - rel) * k;
                    if (g < rel) rel = g;
                    if (o < frames) { x[o * 2] *= (float)(gain * rel); x[o * 2 + 1] *= (float)(gain * rel); }
                } else if (s < frames) { x[s * 2] *= (float)gain; x[s * 2 + 1] *= (float)gain; }
            }
        }
    }
}

/* ---- ADX encoding (CRI type 3, 4 bits, as the game's tracks) -------------------------------------------------------- */

static int s_c1, s_c2;                  /* prediction coefficients for a 500 Hz high-pass at 48 kHz, 12-bit fixed */

static void adx_coefs(void)
{
    const double pi = 3.14159265358979;
    double a = sqrt(2.0) - cos(2.0 * pi * 500.0 / RATE), b = sqrt(2.0) - 1.0, c = (a - sqrt((a + b) * (a - b))) / b;
    s_c1 = (int)floor(c * 8192.0);
    s_c2 = (int)floor(c * c * -4096.0);
}

static int clip16(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

/* One channel's 32 samples into 18 bytes. The decoder adds its prediction from the samples it decoded, so the error is
 * measured against those (closed loop). The stored scale is one less than the step, as the game's decoder adds one. */
static void adx_block(const short *x, int *h1, int *h2, uint8_t *out)
{
    int j, mx = 0, mn = 0, s1 = *h1, s2 = *h2, scale;
    for (j = 0; j < 32; j++) {
        int d = x[j] - ((s_c1 * s1 + s_c2 * s2) >> 12);
        if (d > mx) mx = d;
        if (d < mn) mn = d;
        s2 = s1; s1 = x[j];
    }
    scale = (mx + 6) / 7;
    if ((-mn + 7) / 8 > scale) scale = (-mn + 7) / 8;
    if (scale < 1) scale = 1;
    if (scale > 0x1000) scale = 0x1000;
    be16(out, (unsigned)(scale - 1));
    s1 = *h1; s2 = *h2;
    for (j = 0; j < 32; j++) {
        int p = (s_c1 * s1 + s_c2 * s2) >> 12, d = x[j] - p, q, y;
        q = d >= 0 ? (d + scale / 2) / scale : -((-d + scale / 2) / scale);
        if (q > 7) q = 7;
        if (q < -8) q = -8;
        y = clip16(q * scale + p);
        s2 = s1; s1 = y;
        if (j & 1) out[2 + j / 2] |= (uint8_t)(q & 15);
        else out[2 + j / 2] = (uint8_t)((q & 15) << 4);
    }
    *h1 = s1; *h2 = s2;
}


/* The format from the file's first bytes; the extension only when they say nothing (a renamed file still plays). */
static const WCHAR *sniff(const WCHAR *path, const WCHAR *ext)
{
    uint8_t h[12] = {0};
    DWORD r = 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return ext;
    ReadFile(f, h, sizeof h, &r, NULL);
    CloseHandle(f);
    if (r < sizeof h) return ext;
    if (!memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) return L"wav";
    if (!memcmp(h, "RIFX", 4) || !memcmp(h, "RF64", 4)) return L"wav";
    if (!memcmp(h, "OggS", 4)) return L"ogg";
    if (!memcmp(h, "ID3", 3) || (h[0] == 0xFF && (h[1] & 0xE0) == 0xE0)) return L"mp3";
    if (h[0] == 0x80 && h[1] == 0x00) return L"adx";
    return ext;
}

static double ini_num(const WCHAR *sec, const WCHAR *key, double def)
{
    WCHAR ini[MAX_PATH], v[64];
    _snwprintf(ini, MAX_PATH, L"%s\\music.ini", s_dir);
    GetPrivateProfileStringW(sec, key, L"", v, 64, ini);
    return v[0] ? _wtof(v) : def;
}

static int ini_flag(const WCHAR *sec, const WCHAR *key, int def)
{
    WCHAR ini[MAX_PATH], v[16];
    _snwprintf(ini, MAX_PATH, L"%s\\music.ini", s_dir);
    GetPrivateProfileStringW(sec, key, L"", v, 16, ini);
    if (!v[0]) return def;
    return !_wcsicmp(v, L"on") || !_wcsicmp(v, L"yes") || !_wcsicmp(v, L"true") || !_wcsicmp(v, L"1");
}

/* frames: a multiple of 32. pcm: ch channels interleaved. loop_start: in samples, a multiple of 32, or -1 for no loop
 * (the loop ends at the end). */
static uint8_t *adx_encode(const float *pcm, size_t frames, int ch, long long loop_start, double volume, size_t *size)
{
    size_t frame = 18 * (size_t)ch, blocks = frames / 32, data = blocks * frame, end = ADX_HDR + data, pad, total, b;
    uint8_t *buf;
    int h[2][2] = {{0, 0}, {0, 0}};
    short x[2][32];
    pad = (2048 - (end + 4) % 2048) % 2048;
    if (pad < 14) pad += 2048;
    total = end + 4 + pad;
    buf = (uint8_t *)calloc(1, total);
    if (!buf) return NULL;
    be16(buf, 0x8000);
    be16(buf + 2, ADX_HDR - 4);
    buf[4] = 3; buf[5] = 18; buf[6] = 4; buf[7] = (uint8_t)ch;
    be32(buf + 8, RATE);
    be32(buf + 12, (uint32_t)frames);
    be16(buf + 16, 500);
    buf[18] = 3;
    if (loop_start >= 0) {
        be16(buf + 0x16, 1);
        be32(buf + 0x18, 1);
        be32(buf + 0x1C, (uint32_t)loop_start);
        be32(buf + 0x20, (uint32_t)(ADX_HDR + (size_t)loop_start / 32 * frame));
        be32(buf + 0x24, (uint32_t)frames);
        be32(buf + 0x28, (uint32_t)end);
    }
    memcpy(buf + ADX_HDR - 6, "(c)CRI", 6);
    for (b = 0; b < blocks; b++) {
        int j, c;
        for (j = 0; j < 32; j++)
            for (c = 0; c < ch; c++) {
                double v = pcm ? pcm[(b * 32 + j) * ch + c] * volume * 32767.0 : 0.0;
                x[c][j] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : (v >= 0 ? v + 0.5 : v - 0.5));
            }
        for (c = 0; c < ch; c++) adx_block(x[c], &h[c][0], &h[c][1], buf + ADX_HDR + b * frame + 18 * c);
    }
    be16(buf + end, 0x8001);            /* end of stream, then padding to a 2 KB sector, as the game's tracks */
    be16(buf + end + 2, (unsigned)pad);
    *size = total;
    return buf;
}

/* ---- Settings and the cache ---------------------------------------------------------------------------------------- */

static char s_cache[MAX_PATH];          /* SaveData\music_cache */

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    while (n--) { h ^= *b++; h *= 1099511628211ull; }
    return h;
}

/* Is this ADX header (n bytes of it) a looped track's? */
static int adx_loops(const uint8_t *e, size_t n)
{
    unsigned doff;
    if (n < 0x30 || e[0] != 0x80 || e[1] != 0x00) return 0;
    doff = (unsigned)e[2] << 8 | e[3];
    if (e[18] == 3 && doff >= 0x2C - 4) return rbe32(e + 0x18) != 0;
    if (e[18] == 4 && doff >= 0x38 - 4) return rbe32(e + 0x24) != 0;
    return 0;
}

/* The same header with its loop taken out (for the song's entry that plays once). */
static void adx_unloop(uint8_t *e, size_t n)
{
    unsigned doff;
    if (n < 0x30 || e[0] != 0x80 || e[1] != 0x00) return;
    doff = (unsigned)e[2] << 8 | e[3];
    if (e[18] == 3 && doff >= 0x2C - 4) memset(e + 0x16, 0, 0x2C - 0x16);
    if (e[18] == 4 && doff >= 0x38 - 4) memset(e + 0x24, 0, 0x38 - 0x24);
}

static void delete_matching(const WCHAR *pat_name)
{
    WCHAR cdir[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW cf;
    HANDLE fh;
    MultiByteToWideChar(CP_ACP, 0, s_cache, -1, cdir, MAX_PATH);
    _snwprintf(pat, MAX_PATH, L"%s\\%s", cdir, pat_name);
    if ((fh = FindFirstFileW(pat, &cf)) != INVALID_HANDLE_VALUE) {
        do { WCHAR old[MAX_PATH]; _snwprintf(old, MAX_PATH, L"%s\\%s", cdir, cf.cFileName); DeleteFileW(old); } while (FindNextFileW(fh, &cf));
        FindClose(fh);
    }
}

typedef struct {
    int idx, loops;
    double ref_lufs;                    /* the loudness of the game's track it replaces (0: not measured) */
    WIN32_FIND_DATAW fd;
    WCHAR path[MAX_PATH], ext[8], stem[MAX_PATH];  /* stem: the file's name without its extension */
    char out[MAX_PATH];                 /* the song as ADX: a cache file, or the player's own .adx */
    unsigned long long size;
    char once[MAX_PATH];                /* its header without the loop, for the entry that plays once ("" none) */
    unsigned hdr;                       /* that header's size */
} music_job;

/* The song for a player's file, in the cache: made now if it is not there. Fills m->out, size, once and hdr. */
static int track_for(music_job *m)
{
    WCHAR sec[MAX_PATH], cfile[MAX_PATH];
    char base[MAX_PATH];
    uint64_t key = 1469598103934665603ull;
    double ls, le, vol, gain_db = 0.0;
    int loop, level, ok = 0;
    uint8_t h[ADX_HDR];
    size_t hn = 0;
    const WCHAR *ext;
    {   /* music.ini: the section named as the file ("BGM 04"), or else by the song's name ("take_it") */
        WCHAR ini[MAX_PATH], probe[4];
        _snwprintf(ini, MAX_PATH, L"%s\\music.ini", s_dir);
        wcscpy(sec, m->stem);
        if (!GetPrivateProfileSectionW(sec, probe, 4, ini))
            MultiByteToWideChar(CP_ACP, 0, k_tracks[m->idx].name, -1, sec, MAX_PATH);
    }
    ext = sniff(m->path, m->ext);
    if (!_wcsicmp(ext, L"adx")) {       /* already ADX: as it is */
        HANDLE f = CreateFileW(m->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD r = 0;
        if (f == INVALID_HANDLE_VALUE) return 0;
        ReadFile(f, h, sizeof h, &r, NULL);
        CloseHandle(f);
        if (r < 0x20 || h[0] != 0x80 || h[1] != 0x00) return 0;
        WideCharToMultiByte(CP_ACP, 0, m->path, -1, m->out, MAX_PATH, NULL, NULL);
        m->size = (unsigned long long)m->fd.nFileSizeHigh << 32 | m->fd.nFileSizeLow;
        hn = ((size_t)h[2] << 8 | h[3]) + 4;
        if (hn > r) hn = r;
        ok = 1;
    } else {
        ls = ini_num(sec, L"loop_start", -1);
        le = ini_num(sec, L"loop_end", -1);
        vol = ini_num(sec, L"volume", 100) / 100.0;
        loop = ini_flag(sec, L"loop", m->loops);
        level = ini_flag(sec, L"level", 1) && m->ref_lufs != 0.0;
        key = fnv(key, CACHE_FMT, 5);
        key = fnv(key, &level, sizeof level);
        if (level) key = fnv(key, &m->ref_lufs, sizeof m->ref_lufs);
        key = fnv(key, ext, wcslen(ext) * sizeof(WCHAR));
        key = fnv(key, &m->fd.nFileSizeLow, sizeof m->fd.nFileSizeLow);
        key = fnv(key, &m->fd.nFileSizeHigh, sizeof m->fd.nFileSizeHigh);
        key = fnv(key, &m->fd.ftLastWriteTime, sizeof m->fd.ftLastWriteTime);
        key = fnv(key, &ls, sizeof ls); key = fnv(key, &le, sizeof le); key = fnv(key, &vol, sizeof vol); key = fnv(key, &loop, sizeof loop);
        snprintf(base, MAX_PATH, "%s\\%s-%016llx", s_cache, k_tracks[m->idx].name, (unsigned long long)key);
        snprintf(m->out, MAX_PATH, "%s.adx", base);
        MultiByteToWideChar(CP_ACP, 0, m->out, -1, cfile, MAX_PATH);
        {
            WIN32_FILE_ATTRIBUTE_DATA fa;
            if (GetFileAttributesExW(cfile, GetFileExInfoStandard, &fa) && (fa.nFileSizeLow || fa.nFileSizeHigh)) {
                HANDLE f = CreateFileW(cfile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                DWORD r = 0;
                if (f != INVALID_HANDLE_VALUE) { ReadFile(f, h, sizeof h, &r, NULL); CloseHandle(f); }
                if (r == sizeof h && h[0] == 0x80) {
                    m->size = (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow;
                    hn = ADX_HDR;
                    ok = 1;
                }
            }
        }
        if (!ok) {
            uint8_t *src, *out = NULL;
            size_t src_n = 0, out_n = 0;
            WCHAR stale[80];
            _snwprintf(stale, 80, L"%S-*.*", k_tracks[m->idx].name);  /* a stale cache file of this song goes */
            delete_matching(stale);
            if ((src = read_all(m->path, &src_n)) != NULL) {
                pcm_t p;
                if (decode(src, src_n, ext, &p)) {
                    float *pcm = p.pcm;
                    size_t frames = p.frames;
                    long long start = -1, endf = -1;
                    double ratio = (double)RATE / p.rate;
                    if (p.rate != RATE) {
                        size_t n = 0;
                        float *rs = resample(p.pcm, p.frames, p.rate, &n);
                        if (rs) { pcm = rs; frames = n; }
                    }
                    if (p.tag_start >= 0) start = (long long)(p.tag_start * ratio + 0.5);
                    if (p.tag_end > 0) endf = (long long)(p.tag_end * ratio + 0.5);
                    if (ls >= 0) start = (long long)(ls * RATE + 0.5);
                    if (le > 0) endf = (long long)(le * RATE + 0.5);
                    if (endf > 0 && (size_t)endf < frames) frames = (size_t)endf;
                    if (!loop) start = -1;
                    else if (start < 0 || (size_t)start >= frames) start = 0;
                    if (start > 0) start = (start + 16) / 32 * 32;
                    frames = frames / 32 * 32;      /* whole frames (at most 32 samples short of the end) */
                    if (start >= (long long)frames) start = 0;
                    if (level && frames >= 32) {   /* as loud as the game's track */
                        double l = lufs(pcm, frames, 2);
                        if (l > -99.0) {
                            gain_db = m->ref_lufs - l;
                            if (gain_db > 15.0) gain_db = 15.0;
                            if (gain_db < -20.0) gain_db = -20.0;
                        }
                    }
                    if (frames >= 32 && (gain_db != 0.0 || vol != 1.0)) {
                        if (pcm == p.pcm) {            /* the decoder's buffer: a copy to change */
                            float *c = (float *)malloc(frames * 2 * sizeof *c);
                            if (c) { memcpy(c, p.pcm, frames * 2 * sizeof *c); pcm = c; }
                        }
                        if (pcm != p.pcm) apply_level(pcm, frames, pow(10.0, gain_db / 20.0) * vol);
                    }
                    if (frames >= 32) out = adx_encode(pcm, frames, 2, start, pcm != p.pcm ? 1.0 : vol, &out_n);
                    if (out && write_all(cfile, out, out_n)) {
                        memcpy(h, out, ADX_HDR);
                        hn = ADX_HDR;
                        m->size = out_n;
                        ok = 1;
                    }
                    free(out);
                    if (pcm != p.pcm) free(pcm);
                    if (ok)
                        fprintf(stderr, "[MUSIC] %s: %.1f s from %u Hz%s, level %+.1f dB (the game's track: %.1f LUFS)\n",
                                k_tracks[m->idx].name, (double)frames / RATE, p.rate,
                                start < 0 ? ", no loop" : start ? ", loops from its loop point" : ", loops", gain_db, m->ref_lufs);
                    pcm_free(&p, ext);
                }
                free(src);
            }
        }
    }
    if (ok && k_tracks[m->idx].alt >= 0 && hn >= 0x30) {   /* the header of the entry that plays once */
        WCHAR wonce[MAX_PATH];
        uint8_t once[ADX_HDR];
        memcpy(once, h, hn);
        adx_unloop(once, hn);
        snprintf(m->once, MAX_PATH, "%s\\%s-once-%08x.hdr", s_cache, k_tracks[m->idx].name, (unsigned)fnv(1469598103934665603ull, h, hn));
        MultiByteToWideChar(CP_ACP, 0, m->once, -1, wonce, MAX_PATH);
        if (!write_all(wonce, once, hn)) m->once[0] = 0;
        m->hdr = (unsigned)hn;
    }
    return ok;
}

/* ---- Making the songs, in parallel --------------------------------------------------------------------------------- */

static music_job *s_jobs;
static LONG s_njobs;
static volatile LONG *s_next;

static DWORD WINAPI music_worker(LPVOID unused)
{
    LONG j;
    (void)unused;
#ifdef __ANDROID__
    { extern void am_android_fast(void); am_android_fast(); }   /* not on the small cores */
#endif
    while ((j = InterlockedIncrement(s_next) - 1) < s_njobs)
        if (!track_for(&s_jobs[j])) s_jobs[j].out[0] = 0;
    return 0;
}

/* ---- The archive --------------------------------------------------------------------------------------------------- */

/* "BGM 04", "bgm_04", "BGM-4", "bgm04" (prefix "bgm"): the number, or 0. */
static int numbered(const WCHAR *key, const WCHAR *prefix)
{
    size_t n = wcslen(prefix);
    const WCHAR *d = key + n;
    if (_wcsnicmp(key, prefix, n)) return 0;
    if (*d == L' ' || *d == L'_' || *d == L'-') d++;
    if (!iswdigit(d[0]) || (d[1] && (!iswdigit(d[1]) || d[2]))) return 0;
    return d[1] ? (d[0] - L'0') * 10 + (d[1] - L'0') : d[0] - L'0';
}

/* The song a file name stands for: "BGM 04", "Track 15", "main_menu"..., each optionally followed by " - " and the
 * name to show for it ("BGM 04 - My Song"). The name, if any, goes in title (empty if none). */
static int track_index(const WCHAR *stem, WCHAR *title)
{
    WCHAR key[MAX_PATH], *dash;
    int i;
    wcscpy(key, stem);
    title[0] = 0;
    if ((dash = wcsstr(key, L" - ")) != NULL || (dash = wcsstr(key, L" -")) != NULL || (dash = wcsstr(key, L"- ")) != NULL) {
        const WCHAR *t = dash + 1;
        while (*t == L'-' || *t == L' ') t++;
        wcscpy(title, t);
        *dash = 0;
        for (i = (int)wcslen(title); i > 0 && title[i - 1] == L' '; i--) title[i - 1] = 0;
    }
    for (i = (int)wcslen(key); i > 0 && key[i - 1] == L' '; i--) key[i - 1] = 0;
    for (i = 0; i < NTRACKS; i++) {
        WCHAR a[64];
        MultiByteToWideChar(CP_ACP, 0, k_tracks[i].name, -1, a, 64);
        if (!_wcsicmp(key, a)) return i;
    }
    if ((i = numbered(key, L"track")) >= 1 && i <= 18) return k_room[i - 1];
    if ((i = numbered(key, L"bgm")) >= 1 && i <= 15) return k_bgm[i - 1];
    return -1;
}

/* The name to show for a song in the F1 menu: plain ASCII, at most 40 characters. */
static void name_set(int idx, const WCHAR *title)
{
    char *o = s_name[idx];
    int n = 0;
    for (; *title && n < 40; title++) {
        WCHAR c = *title;
        if (c >= 0x20 && c < 0x7F) o[n++] = (char)c;
        else if (c == 0x2019 || c == 0x2018) o[n++] = '\'';
        else if (c == 0x2013 || c == 0x2014) o[n++] = '-';
        else if (c >= 0xC0 && c <= 0xFF) {  /* accented Latin letters: the letter alone */
            static const char lat[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
            o[n++] = lat[c - 0xC0];
        }
    }
    o[n] = 0;
}

static int song_ext(const WCHAR *ext)
{
    return !_wcsicmp(ext, L"ogg") || !_wcsicmp(ext, L"mp3") || !_wcsicmp(ext, L"wav") || !_wcsicmp(ext, L"adx");
}

/* The song the game's music channel plays now, for the F1 menu: its title, with "(yours)" for a player's song; NULL
 * when nothing plays or the entry is not one of the songs. Reads guest memory: call only while the game runs. */
const char *am_music_now(char *buf, size_t n)
{
    extern ptrdiff_t g_xbox_mem_offset;
    uint32_t fid;
    int i;
    if (!g_xbox_mem_offset) return NULL;
    fid = *(volatile uint32_t *)((uintptr_t)BGM_FID + g_xbox_mem_offset);
    for (i = 0; i < NTRACKS; i++)
        if (fid == (uint32_t)k_tracks[i].fid || (k_tracks[i].alt >= 0 && fid == (uint32_t)k_tracks[i].alt)) {
            int b = bgm_number(i);
            const char *t = s_mine[i] && s_name[i][0] ? s_name[i] : k_tracks[i].title;
            if (b) snprintf(buf, n, "BGM %02d %s%s", b, t, s_mine[i] ? " (yours)" : "");
            else snprintf(buf, n, "%s%s", t, s_mine[i] ? " (yours)" : "");
            return buf;
        }
    return NULL;
}

/* Put the player's songs in afs00.afs as the game sees it. Call before the game starts. game_dir: the game folder;
 * save_dir: SaveData (its music_cache keeps the songs made). */
void am_music_init(const char *game_dir, const char *save_dir)
{
    static music_job jobs[NTRACKS];
    char afs_a[MAX_PATH], toc_a[MAX_PATH], quiet_a[MAX_PATH];
    WCHAR afs[MAX_PATH], pat[MAX_PATH], wtmp[MAX_PATH], *sl;
    WIN32_FIND_DATAW fd;
    HANDLE fh, af;
    uint8_t claimed[NTRACKS] = {0}, *hdr = NULL;
    uint32_t n, first, i, *off = NULL, *size = NULL;
    int *rep = NULL, *alt_of = NULL, quiet = 0;
    size_t quiet_n = 0;
    LONG nj = 0, next = 0;
    DWORD t0 = GetTickCount(), r = 0;
    LARGE_INTEGER fsz;
    am_seg *segs = NULL;
    const char **src = NULL;
    int nseg = 0, nsrc = 0, replaced = 0;
    unsigned long long pos;

    if (!GetModuleFileNameW(NULL, s_dir, MAX_PATH - 8) || (sl = wcsrchr(s_dir, L'\\')) == NULL) wcscpy(s_dir, L".\\music");
    else wcscpy(sl, L"\\music");
    snprintf(afs_a, MAX_PATH, "%s\\src\\afs\\afs00.afs", game_dir);
    MultiByteToWideChar(CP_ACP, 0, afs_a, -1, afs, MAX_PATH);

    _snwprintf(pat, MAX_PATH, L"%s\\*.*", s_dir);
    if ((fh = FindFirstFileW(pat, &fd)) == INVALID_HANDLE_VALUE) return;
    do {
        WCHAR stem[MAX_PATH], title[MAX_PATH], *dot, *dot2;
        int idx;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        wcsncpy(stem, fd.cFileName, MAX_PATH - 1); stem[MAX_PATH - 1] = 0;
        if ((dot = wcsrchr(stem, L'.')) == NULL) continue;
        *dot = 0;
        if (!song_ext(dot + 1)) continue;
        if ((dot2 = wcsrchr(stem, L'.')) != NULL && song_ext(dot2 + 1)) *dot2 = 0;   /* "x.mp3.mp3" (hidden extensions) */
        if ((idx = track_index(stem, title)) < 0) { fprintf(stderr, "[MUSIC] %S: no song has that name (see music\\README.md)\n", fd.cFileName); continue; }
        if (claimed[idx]) { fprintf(stderr, "[MUSIC] %S: %s has a song already, this one is left out\n", fd.cFileName, k_tracks[idx].title); continue; }
        claimed[idx] = 1;
        memset(&jobs[nj], 0, sizeof jobs[nj]);
        jobs[nj].idx = idx;
        jobs[nj].fd = fd;
        wcscpy(jobs[nj].stem, stem);
        name_set(idx, title);
        _snwprintf(jobs[nj].path, MAX_PATH, L"%s\\%s", s_dir, fd.cFileName);
        wcsncpy(jobs[nj].ext, dot + 1, 7); jobs[nj].ext[7] = 0;
        nj++;
    } while (FindNextFileW(fh, &fd) && nj < NTRACKS);
    FindClose(fh);
    if (!nj) return;

    /* the archive's table */
    af = CreateFileW(afs, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (af == INVALID_HANDLE_VALUE || !GetFileSizeEx(af, &fsz)) {
        fprintf(stderr, "[MUSIC] could not read %s, the game's own music plays\n", afs_a);
        if (af != INVALID_HANDLE_VALUE) CloseHandle(af);
        return;
    }
    {
        uint8_t h8[8];
        if (!ReadFile(af, h8, 8, &r, NULL) || r != 8 || memcmp(h8, "AFS", 4) || (n = rle32(h8 + 4)) == 0 || n > 4096) goto bad;
    }
    off = (uint32_t *)calloc(n, sizeof *off);
    size = (uint32_t *)calloc(n, sizeof *size);
    rep = (int *)malloc(n * sizeof *rep);
    alt_of = (int *)malloc(n * sizeof *alt_of);
    if (!off || !size || !rep || !alt_of) goto bad;
    {
        uint8_t *t = (uint8_t *)malloc(8 + (size_t)n * 8);
        if (!t) goto bad;
        SetFilePointer(af, 0, NULL, FILE_BEGIN);
        if (!ReadFile(af, t, 8 + n * 8, &r, NULL) || r != 8 + n * 8) { free(t); goto bad; }
        for (i = 0; i < n; i++) { off[i] = rle32(t + 8 + i * 8); size[i] = rle32(t + 12 + i * 8); }
        free(t);
    }
    first = off[0];
    for (i = 0; i < n; i++)                 /* in order, each on the sector after the last: as the game counts them */
        if ((unsigned long long)off[i] + size[i] > (unsigned long long)fsz.QuadPart || off[i] % SECTOR ||
            (i && off[i] != ((off[i - 1] + size[i - 1] + SECTOR - 1) & ~(SECTOR - 1)))) {
            fprintf(stderr, "[MUSIC] %s is not as expected (entry %u), the game's own music plays\n", afs_a, i);
            goto bad;
        }
    if (first < 8 + n * 8 || first > (1u << 24) || (hdr = (uint8_t *)malloc(first)) == NULL) goto bad;
    SetFilePointer(af, 0, NULL, FILE_BEGIN);
    if (!ReadFile(af, hdr, first, &r, NULL) || r != first) goto bad;
    for (i = 0; i < (uint32_t)nj; i++) {    /* does the game's track loop, and how loud is it? */
        int fid = k_tracks[jobs[i].idx].fid;
        uint32_t want;
        uint8_t *e;
        LARGE_INTEGER at;
        if ((uint32_t)fid >= n) continue;
        want = size[fid] < 0x800 + RATE / 32 * 120 * 36 ? size[fid] : 0x800 + RATE / 32 * 120 * 36;
        if (want < 0x30 || (e = (uint8_t *)malloc(want)) == NULL) continue;
        at.QuadPart = off[fid];
        SetFilePointerEx(af, at, NULL, FILE_BEGIN);
        if (ReadFile(af, e, want, &r, NULL) && r == want) {
            jobs[i].loops = adx_loops(e, 0x30);
            jobs[i].ref_lufs = adx_lufs(e, want);
        }
        free(e);
    }
    CloseHandle(af);
    af = INVALID_HANDLE_VALUE;

    /* the songs, on as many threads as there are cores */
    snprintf(s_cache, MAX_PATH, "%s\\music_cache", save_dir);
    MultiByteToWideChar(CP_ACP, 0, s_cache, -1, wtmp, MAX_PATH);
    CreateDirectoryW(wtmp, NULL);
    adx_coefs();
    kern_init();
    {
        HANDLE th[16];
        SYSTEM_INFO si;
        int nt, t;
        GetSystemInfo(&si);
        nt = (int)si.dwNumberOfProcessors;
        if (nt > nj) nt = nj;
        if (nt > 16) nt = 16;
        if (nt < 1) nt = 1;
        s_jobs = jobs; s_njobs = nj; s_next = &next;
        for (t = 0; t < nt; t++) th[t] = CreateThread(NULL, 0, music_worker, NULL, 0, NULL);
        for (t = 0; t < nt; t++) if (th[t]) { WaitForSingleObject(th[t], INFINITE); CloseHandle(th[t]); }
        if (nt && !th[0]) music_worker(NULL);   /* no thread: here */
    }

    /* which entries change: rep[fid] = the job (looped or as it is), alt_of[fid] = the job whose song plays once there */
    for (i = 0; i < n; i++) rep[i] = alt_of[i] = -1;
    for (i = 0; i < (uint32_t)nj; i++) {
        const am_track *k = &k_tracks[jobs[i].idx];
        if (!jobs[i].out[0]) { fprintf(stderr, "[MUSIC] %S could not be read as %S, the game's own track plays\n", jobs[i].fd.cFileName, jobs[i].ext); continue; }
        if ((uint32_t)k->fid < n) rep[k->fid] = (int)i;
        if (k->alt >= 0 && (uint32_t)k->alt < n) { if (jobs[i].once[0]) alt_of[k->alt] = (int)i; else rep[k->alt] = (int)i; }
        if (k->mute[0] >= 0) quiet = 1;
        s_mine[jobs[i].idx] = 1;
        replaced++;
    }
    if (!replaced) goto bad;
    if (quiet) {                            /* a second of looped mono silence for the layers that play along */
        WCHAR wq[MAX_PATH];
        uint8_t *q = adx_encode(NULL, RATE / 32 * 32, 1, 0, 0.0, &quiet_n);
        snprintf(quiet_a, MAX_PATH, "%s\\quiet.adx", s_cache);
        MultiByteToWideChar(CP_ACP, 0, quiet_a, -1, wq, MAX_PATH);
        if (!q || !write_all(wq, q, quiet_n)) quiet = 0;
        free(q);
        for (i = 0; quiet && i < (uint32_t)nj; i++) {
            const am_track *k = &k_tracks[jobs[i].idx];
            int m;
            if (!jobs[i].out[0]) continue;
            for (m = 0; m < 2; m++) if (k->mute[m] >= 0 && (uint32_t)k->mute[m] < n) rep[k->mute[m]] = -2;   /* quiet */
        }
    }

    /* the pieces: sources 0 the archive, 1 its new table, then the songs, their once-headers and the silence */
    segs = (am_seg *)calloc((size_t)n * 3 + 2, sizeof *segs);
    src = (const char **)calloc((size_t)nj * 2 + 3, sizeof *src);
    if (!segs || !src) goto bad;
    src[nsrc++] = afs_a;
    snprintf(toc_a, MAX_PATH, "%s\\afs00-table.bin", s_cache);
    src[nsrc++] = toc_a;
    segs[nseg].voff = 0; segs[nseg].len = first; segs[nseg].soff = 0; segs[nseg].src = 1; nseg++;
    pos = first;
    for (i = 0; i < n; i++) {
        unsigned long long len;
        if (rep[i] >= 0) {                  /* a song, as made */
            music_job *m = &jobs[rep[i]];
            int s = nsrc;
            src[nsrc++] = m->out;
            len = m->size;
            segs[nseg].voff = pos; segs[nseg].len = len; segs[nseg].soff = 0; segs[nseg].src = s; nseg++;
        } else if (alt_of[i] >= 0) {        /* a song, once: its header without the loop, then the rest of it */
            music_job *m = &jobs[alt_of[i]];
            int s = -1, j;
            for (j = 2; j < nsrc; j++) if (src[j] == m->out) s = j;
            if (s < 0) { s = nsrc; src[nsrc++] = m->out; }
            src[nsrc] = m->once;
            len = m->size;
            segs[nseg].voff = pos; segs[nseg].len = m->hdr; segs[nseg].soff = 0; segs[nseg].src = nsrc++; nseg++;
            segs[nseg].voff = pos + m->hdr; segs[nseg].len = len - m->hdr; segs[nseg].soff = m->hdr; segs[nseg].src = s; nseg++;
        } else if (rep[i] == -2) {          /* quiet */
            int s = -1, j;
            for (j = 2; j < nsrc; j++) if (src[j] == quiet_a) s = j;
            if (s < 0) { s = nsrc; src[nsrc++] = quiet_a; }
            len = quiet_n;
            segs[nseg].voff = pos; segs[nseg].len = len; segs[nseg].soff = 0; segs[nseg].src = s; nseg++;
        } else {                            /* the game's own */
            len = size[i];
            segs[nseg].voff = pos; segs[nseg].len = len; segs[nseg].soff = off[i]; segs[nseg].src = 0; nseg++;
        }
        if (len > 0xFFFFFFFFull || pos > 0xFFFFFFFFull) { fprintf(stderr, "[MUSIC] the songs are too long for the archive\n"); goto bad; }
        hdr[8 + i * 8] = (uint8_t)pos; hdr[9 + i * 8] = (uint8_t)(pos >> 8); hdr[10 + i * 8] = (uint8_t)(pos >> 16); hdr[11 + i * 8] = (uint8_t)(pos >> 24);
        hdr[12 + i * 8] = (uint8_t)len; hdr[13 + i * 8] = (uint8_t)(len >> 8); hdr[14 + i * 8] = (uint8_t)(len >> 16); hdr[15 + i * 8] = (uint8_t)(len >> 24);
        pos += len;
        if (pos % SECTOR) {                 /* zeros to the next sector */
            unsigned long long pad = SECTOR - pos % SECTOR;
            segs[nseg].voff = pos; segs[nseg].len = pad; segs[nseg].soff = 0; segs[nseg].src = -1; nseg++;
            pos += pad;
        }
    }
    MultiByteToWideChar(CP_ACP, 0, toc_a, -1, wtmp, MAX_PATH);
    if (!write_all(wtmp, hdr, first)) goto bad;
    if (!xbox_FileRemap(afs_a, pos, segs, nseg, src, nsrc)) {
        fprintf(stderr, "[MUSIC] could not show the game the new afs00.afs, its own music plays\n");
        goto bad;
    }
    fprintf(stderr, "[MUSIC] %d song%s of the player's in place (%lu ms)\n", replaced, replaced == 1 ? "" : "s", GetTickCount() - t0);
    InterlockedExchange(&s_ready, 1);
    free(off); free(size); free(rep); free(alt_of); free(hdr); free(segs); free(src);
    return;
bad:
    if (af != INVALID_HANDLE_VALUE) CloseHandle(af);
    memset(s_mine, 0, sizeof s_mine);
    memset(s_name, 0, sizeof s_name);
    free(off); free(size); free(rep); free(alt_of); free(hdr); free(segs); free(src);
}


/* The select BGM screen's title bubble is a picture: a sheet with every race song's name (am_music_title.c).
 * The player's names go into it in place of the game's: its hashes (am_texdump_hash) are the US/Japanese
 * and the European sheet's, full and image-only. */
static int s_named = -1;

int am_music_named(void)
{
    if (s_named < 0) {
        int n;
        s_named = 0;
        for (n = 0; n < 15; n++)
            if (s_mine[k_bgm[n]] && s_name[k_bgm[n]][0]) s_named = 1;
    }
    return s_named;
}

uint32_t *am_music_title_sheet(uint64_t h, uint64_t hi, const uint32_t *src, uint32_t w, uint32_t hh, int *scale)
{
    extern uint32_t *am_title_sheet(const uint32_t *src, uint32_t w, uint32_t h, const char *const names[15], int S);
    static const uint64_t sheets[] = { 0x6c4458c88c5f1369ull, 0xa5ce1255313c35d5ull,     /* exact */
                                       0x5b79b936dbda04b7ull, 0x8cf76b7cc7e74c7bull };   /* image-only */
    const char *names[15];
    int i, n, hit = 0;
    if (!am_music_named()) return NULL;
    for (i = 0; i < 4; i++) if (h == sheets[i] || (hi && hi == sheets[i])) hit = 1;
    if (!hit) return NULL;
    for (n = 0; n < 15; n++) names[n] = s_mine[k_bgm[n]] && s_name[k_bgm[n]][0] ? s_name[k_bgm[n]] : NULL;
    *scale = 4;
    return am_title_sheet(src, w, hh, names, 4);
}
