/**
 * Auto Modellista: Direct3D 11 render back end.
 *
 * Plugs into xboxrecomp's render back-end slot (nv2a_backend.h). The
 * pushbuffer executor still decodes the game's GPU commands, runs vertex
 * programs and clips on the CPU, but instead of rasterising every pixel in
 * software it hands finished triangles (in surface pixels) to this file,
 * which draws them on the host GPU and presents them in its own window.
 *
 * Enabled with AM_D3D11=1 (scripts/run.ps1 -D3D11). Off by default: the CPU
 * rasteriser stays the reference.
 *
 * Version 1 scope:
 *   - one render target per guest colour surface, with its own depth/stencil
 *   - texture stage 0 modulated by the vertex colour (what the interface
 *     passes on); register combiners and stages 1-3 are NOT applied yet, so
 *     the cel shading is missing
 *   - blend, alpha test, depth, stencil, colour mask, culling
 *   - render-to-texture: sampling a surface this back end rendered uses the
 *     GPU copy (nothing is written back to guest memory)
 *   - textures decoded with nv2a_backend_decode_texture and cached, re-checked
 *     once per frame with a sparse hash of their guest bytes
 *
 * All callbacks run on the NV2A poll thread, one at a time, so nothing here
 * is locked. The window is created lazily on the first call and its messages
 * are pumped from flip().
 */

#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <math.h>
#ifndef _WIN32
/* Linux: D3D11 is the Vulkan layer (src/vk/am_d3d11vk.c), the window SDL3's. */
#include <SDL3/SDL.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include "keyboard_sdl.h"
#include "linux/am_deck_keys.h"
#include "linux/am_icon.h"
static SDL_Window *s_win;
static volatile int s_fs_req = -1;          /* the menu's display setting, for the window's thread */
static volatile int s_pix_w, s_pix_h;       /* the window's size in pixels, for the menu */
#endif

#include "../external/xboxrecomp/src/kernel/nv2a_backend.h"
#include "am_vsh_hlsl.h"
#include "am_config.h"            /* am_ini_path: match display's saved ceiling */
static void scale_limit_load(const char *gpu);
#include "am_border.h"
#include "am_smaa.h"
#include "am_texdump.h"
#include "am_texpack.h"
#include "am_prompts.h"
#include "am_wheel.h"

int am_music_named(void);                  /* am_music.c: the select BGM screen's names */
uint32_t *am_music_title_sheet(uint64_t h, uint64_t hi, const uint32_t *src, uint32_t w, uint32_t hh, int *scale);

extern ptrdiff_t xbox_GetMemoryOffset(void);

/* The input layout below assumes this exact layout. */
typedef char nv2a_vertex_is_32_bytes[(sizeof(Nv2aVertex) == 32) ? 1 : -1];

/* ---- Device and window ------------------------------------------------ */

static HWND                    s_hwnd;
static IDXGIAdapter3 *s_adapter3;
static ID3D11Device           *s_dev;
static ID3D11DeviceContext    *s_ctx;
static IDXGISwapChain         *s_swap;
void am_d3d11_release(void);
static int                     s_tearing;   /* AM_UNCAPPED */
static ID3D11RenderTargetView *s_back_rtv;
static int                     s_resize_pending;
static int                     s_init_failed;
static int                     s_ready;        /* every object below created */

static ID3D11VertexShader *s_vs, *s_blit_vs;
static ID3D11PixelShader  *s_ps, *s_blit_ps;
static ID3D11InputLayout  *s_layout;
static ID3D11Buffer       *s_vb, *s_cb;
static ID3D11RasterizerState *s_rs;
static ID3D11RasterizerState *s_rs_scissor;   /* draws: clipped to the surface clip */

/* The roadside posters are drawn twice on the same quads: a grey backing,
 * then the poster with depth test LESS. The game puts the poster only a few
 * depth units (of 16777215) in front, and the vertex program's own rounding
 * swings that by tens of units from frame to frame, so the whole poster
 * flashes grey (Akagi's "a" boards by the pit; xemu shows it too). At our
 * resolution it's glaring, so the printed side of a draw from the poster
 * sheet (an Akagi texture) is pulled forward by 192 depth units.
 * AM_POSTER_BIAS=0: as the game draws them. */
#define POSTER_BIAS (-192)
static ID3D11RasterizerState *s_rs_scissor_poster;
static int poster_tex(uint64_t h)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("AM_POSTER_BIAS"); on = !(e && e[0] == '0'); }
    return on && h == 0x54d2f05e1b1145dfull;   /* the sign sheet: "a" posters, PIT */
}
static ID3D11DeviceContext1  *s_ctx1;         /* ClearView, for partial clears */
static const GUID s_iid_ctx1 = { 0xbb2c6faa, 0xb5fb, 0x4082, { 0x8e, 0x6b, 0x38, 0x8b, 0x8c, 0xfa, 0x90, 0xe1 } };
static ID3D11SamplerState *s_blit_sampler;
static ID3D11SamplerState *s_point_sampler;   /* present with AM_PRESENT_FILTER nearest/integer */

#define VB_VERTS 262144u           /* ring capacity in vertices (7 MB) */
static UINT s_vb_pos;

typedef struct {
    float rt_w, rt_h, zscale, textured;
    float alpha_func, alpha_ref, tex_w, tex_h;
    float hp_k, hp_cx, hp_pad0, hp_pad1;   /* Hor+: x' = (x - cx) * k + cx; k 1 = off */
} Consts;

/* Mirrors cbuffer RC (b1). 448 bytes. */
typedef struct {
    uint32_t st[8][4];            /* color_icw, alpha_icw, color_ocw, alpha_ocw */
    float    f0[8][4], f1[8][4];  /* factor0/1 as r,g,b,a */
    uint32_t fin[4];              /* final0, final1, control, stage_program */
    float    fc0[4], fc1[4];
    float    fog[4];              /* fog colour (rgb); .a unused (per-vertex) */
    uint32_t on[4];
} RcConsts;
typedef char rc_consts_is_464[(sizeof(RcConsts) == 464) ? 1 : -1];
static ID3D11Buffer *s_rc_cb;
static int           s_rc_enabled = 1;   /* AM_D3D11_COMBINERS=0 turns them off */
static unsigned      s_st_rc;            /* draws that went through the combiners */

static unsigned      s_st_rc_skip;       /* combiner programs that need inputs we don't pass yet */

/* 1 if the program reads only what this back end supplies: v0, t0, c0/c1,
 * zero, r0/r1, fog (3). Registers 5 (v1) and 9-11 (t1-t3), or texture stages
 * 1-3 switched on, need inputs the interface does not carry yet; such a
 * program is drawn as texture x diffuse instead, which is what the game
 * looked like before combiners and is far closer than a black result. */
static int rc_supported(const Nv2aBackendCombiner *bc)
{
    uint32_t n = bc->control & 0xFF, s, k;
    if (n > 8) n = 8;
    if (bc->stage_program & ~0x1Fu) return 0;          /* stages 1-3 in use */
    for (s = 0; s < n; s++)
        for (k = 0; k < 4; k++) {
            uint32_t c = (bc->color_icw[s] >> (8 * k)) & 0xFF, a = (bc->alpha_icw[s] >> (8 * k)) & 0xFF;
            uint32_t rc_ = c & 0xF, ra = a & 0xF;
            if (rc_ == 5 || (rc_ >= 9 && rc_ <= 11)) return 0;
            if (ra == 5 || (ra >= 9 && ra <= 11)) return 0;
        }
    if (bc->final0 || bc->final1) {
        for (k = 0; k < 4; k++) {
            uint32_t r0_ = (bc->final0 >> (8 * k)) & 0xF;
            if (r0_ == 5 || r0_ == 14 || (r0_ >= 9 && r0_ <= 11)) return 0;
        }
        for (k = 1; k < 4; k++) {                      /* E, F, G (byte 0 is flags) */
            uint32_t r1_ = (bc->final1 >> (8 * k)) & 0xF;
            if (r1_ == 5 || r1_ == 14 || (r1_ >= 9 && r1_ <= 11)) return 0;
        }
    }
    return 1;
}

static void unpack_argb(uint32_t c, float o[4])
{
    o[0] = (float)((c >> 16) & 0xFF) / 255.0f;
    o[1] = (float)((c >> 8) & 0xFF) / 255.0f;
    o[2] = (float)(c & 0xFF) / 255.0f;
    o[3] = (float)(c >> 24) / 255.0f;
}
static RcConsts      s_rc_last;
static int           s_rc_last_valid;
/* ---- Shaders ------------------------------------------------------------ */

static const char s_hlsl[] =
"cbuffer C : register(b0) {\n"
"  float2 rtSize; float zscale; float textured;\n"
"  float alphaFunc; float alphaRef; float2 texSize;\n"
"  float hpK; float hpCx; float2 hpPad; };\n"
"Texture2D T : register(t0); SamplerState S : register(s0);\n"
"struct VI { float4 p : POSITION; float4 c : COLOR; float2 uv : TEXCOORD; float fog : FOG; };\n"
"struct PI { float4 pos : SV_Position; float4 c : COLOR; float3 uv : TEXCOORD; float fog : FOG; };\n"
"PI vs_main(VI i) {\n"
"  PI o;\n"
"  float w = i.p.w > 0.0 ? 1.0 / i.p.w : 1.0;\n"
"  float x = ((i.p.x - hpCx) * hpK + hpCx) / rtSize.x * 2.0 - 1.0;\n"
"  float y = 1.0 - i.p.y / rtSize.y * 2.0;\n"
"  float z = saturate(i.p.z / zscale);\n"
"  o.pos = float4(x * w, y * w, z * w, w);\n"
"  o.c = i.c; o.uv = float3(i.uv / texSize, 1.0); o.fog = i.fog;\n"
"  return o; }\n"
"cbuffer RC : register(b1) {\n"
"  uint4 rcSt[8]; float4 rcF0[8]; float4 rcF1[8];\n"
"  uint4 rcFin; float4 rcFc0; float4 rcFc1; float4 rcFog; uint4 rcOn; };\n"
"HF mapIn(HF x, uint b) {\n"
"  HF p = max(x, 0.0); uint m = (b >> 5) & 7;\n"
"  if (m == 0) return p; if (m == 1) return 1.0 - saturate(x);\n"
"  if (m == 2) return 2.0 * p - 1.0; if (m == 3) return -2.0 * p + 1.0;\n"
"  if (m == 4) return p - 0.5; if (m == 5) return -p + 0.5;\n"
"  if (m == 6) return x; return -x; }\n"
"HF mapOut(HF x, uint m) {\n"
"  if (m == 0x08) return x - 0.5; if (m == 0x10) return x * 2.0;\n"
"  if (m == 0x18) return (x - 0.5) * 2.0; if (m == 0x20) return x * 4.0;\n"
"  if (m == 0x30) return x * 0.5; return x; }\n"
"HF3 mapOut3(HF3 v, uint m) { return HF3(mapOut(v.x, m), mapOut(v.y, m), mapOut(v.z, m)); }\n"
"HF3 rdRGB(HF4 R[16], uint b) {\n"
"  b &= 0xFF; HF4 r = R[b & 15]; HF3 v = (b & 16) ? r.aaa : r.rgb;\n"
"  return HF3(mapIn(v.x, b), mapIn(v.y, b), mapIn(v.z, b)); }\n"
"HF rdA(HF4 R[16], uint b) {\n"
"  b &= 0xFF; HF4 r = R[b & 15]; return mapIn((b & 16) ? r.a : r.b, b); }\n"
"HF4 rcEval(HF4 v0, HF4 t0, HF fogf) {\n"
"  HF4 R[16]; uint k;\n"
"  [unroll] for (k = 0; k < 16; k++) R[k] = HF4(0, 0, 0, 0);\n"
"  R[3] = HF4(rcFog.rgb, fogf);\n"
"  R[4] = v0; R[8] = t0; R[9] = HF4(0,0,0,1); R[10] = HF4(0,0,0,1); R[11] = HF4(0,0,0,1);\n"
"  R[12].a = (RCFIN.w & 0x1F) ? t0.a : 1.0;\n"
"  uint n = min(RCFIN.z & 0xFF, 8), fl0 = RCFIN.z >> 8;\n"
"  RC_LOOP for (uint s = 0; s < n; s++) {\n"
"    uint icw = RCST[s].x, aicw = RCST[s].y, ocw = RCST[s].z, aocw = RCST[s].w;\n"
"    uint fl = ocw >> 12, afl = aocw >> 12, d;\n"
"    R[1] = rcF0[(fl0 & 0x010) ? s : 0]; R[2] = rcF1[(fl0 & 0x100) ? s : 0];\n"
"    bool mux = (fl0 & 1) ? (R[12].a >= 0.5) : ((((int)(R[12].a * 255.0)) & 1) != 0);\n"
"    HF3 A = rdRGB(R, icw >> 24), B = rdRGB(R, icw >> 16), C = rdRGB(R, icw >> 8), D = rdRGB(R, icw);\n"
"    HF aA = rdA(R, aicw >> 24), aB = rdA(R, aicw >> 16), aC = rdA(R, aicw >> 8), aD = rdA(R, aicw);\n"
"    HF3 pab = (fl & 2) ? dot(A, B).xxx : A * B;\n"
"    HF3 pcd = (fl & 1) ? dot(C, D).xxx : C * D;\n"
"    HF3 sm = (fl & 4) ? (mux ? pcd : pab) : pab + pcd;\n"
"    HF3 ab = clamp(mapOut3(pab, fl & 0x38), -1.0, 1.0);\n"
"    HF3 cd = clamp(mapOut3(pcd, fl & 0x38), -1.0, 1.0);\n"
"    HF3 ms = clamp(mapOut3(sm, fl & 0x38), -1.0, 1.0);\n"
"    HF qab = aA * aB, qcd = aC * aD;\n"
"    HF qs = (afl & 4) ? (mux ? qcd : qab) : qab + qcd;\n"
"    HF aab = clamp(mapOut(qab, afl & 0x38), -1.0, 1.0);\n"
"    HF acd = clamp(mapOut(qcd, afl & 0x38), -1.0, 1.0);\n"
"    HF ams = clamp(mapOut(qs, afl & 0x38), -1.0, 1.0);\n"
"    d = (ocw >> 4) & 15; if (d) { R[d].rgb = ab; if (fl & 0x80) R[d].a = ab.b; }\n"
"    d = ocw & 15;        if (d) { R[d].rgb = cd; if (fl & 0x40) R[d].a = cd.b; }\n"
"    d = (ocw >> 8) & 15; if (d) R[d].rgb = ms;\n"
"    d = (aocw >> 4) & 15; if (d) R[d].a = aab;\n"
"    d = aocw & 15;        if (d) R[d].a = acd;\n"
"    d = (aocw >> 8) & 15; if (d) R[d].a = ams;\n"
"    R[0] = HF4(0, 0, 0, 0); }\n"
"  HF4 o;\n"
"  if (RCFIN.x || RCFIN.y) {\n"
"    uint f0 = RCFIN.x, f1 = RCFIN.y, ff = f1 & 0xFF;\n"
"    R[1] = rcFc0; R[2] = rcFc1;\n"
"    HF3 sa = (ff & 0x40) ? 1.0 - R[5].rgb : R[5].rgb;\n"
"    HF3 sb = (ff & 0x20) ? 1.0 - R[12].rgb : R[12].rgb;\n"
"    R[14] = HF4((ff & 0x80) ? saturate(sa + sb) : sa + sb, 0);\n"
"    HF3 E = rdRGB(R, f1 >> 24), F = rdRGB(R, f1 >> 16);\n"
"    R[15] = HF4(E * F, 0);\n"
"    HF3 A = rdRGB(R, f0 >> 24), B = rdRGB(R, f0 >> 16), C = rdRGB(R, f0 >> 8), D = rdRGB(R, f0);\n"
"    o = HF4(D + C * (1.0 - A) + B * A, rdA(R, f1 >> 8));\n"
"  } else o = R[12];\n"
"  return saturate(o); }\n"
/* A glyph sheet (hpPad.x, s_tex_text): its 16-pixel letters drawn large.
 * The colour without the transparent black it was blended with, and the
 * blurred edge tightened, so the letters are crisp at any size. */
"float4 TS(float2 uv) {\n"
"  float4 t = T.Sample(S, uv);\n"
"  if (PTEXT) { t.rgb = saturate(t.rgb / max(t.a, 0.004)); t.a = smoothstep(0.3, 0.7, t.a); }\n"
"  return t; }\n"
"float4 ps_main(PI i) : SV_Target {\n"
"  float4 col;\n"
"  if (PRC) {\n"
"    float4 t0 = PTEX ? TS(i.uv.xy / i.uv.z) : float4(0, 0, 0, 1);\n"
"    col = rcEval(i.c, t0, i.fog);\n"
"  } else {\n"
"    col = i.c;\n"
"    if (PTEX) col *= TS(i.uv.xy / i.uv.z);\n"
"  }\n"
"  if (PALPHA >= 0) {\n"
"    float a = round(col.a * 255.0); int f = PALPHA; bool ok = true;\n"
"    if (f == 0) ok = false;\n"
"    else if (f == 1) ok = a <  alphaRef;\n"
"    else if (f == 2) ok = a == alphaRef;\n"
"    else if (f == 3) ok = a <= alphaRef;\n"
"    else if (f == 4) ok = a >  alphaRef;\n"
"    else if (f == 5) ok = a != alphaRef;\n"
"    else if (f == 6) ok = a >= alphaRef;\n"
"    if (!ok) discard; }\n"
"  return col; }\n"
"struct BO { float4 pos : SV_Position; float2 uv : TEXCOORD; };\n"
"\n#ifndef BLIT_TURN\n#define BLIT_TURN(p) (p).xy\n#endif\n"
"BO blit_vs(uint id : SV_VertexID) {\n"
"  BO o; float2 t = float2((id << 1) & 2, id & 2);\n"
"  o.pos = float4(t * float2(2, -2) + float2(-1, 1), 0, 1); o.uv = t;\n"
"  o.pos.xy = BLIT_TURN(o.pos); return o; }\n"
"float4 copy_ps(BO i) : SV_Target { return T.Sample(S, i.uv); }\n"
"float4 blit_ps(BO i) : SV_Target { float4 c = T.Sample(S, i.uv); return float4(c.rgb, 1); }\n"
"float4 ov_ps(BO i) : SV_Target { return T.Sample(S, i.uv); }\n";

/* The combiner evaluator reads its registers by index. With the program in
 * a constant buffer the GPU has to keep them in an indexable scratch array,
 * which made every combiner pixel slow (menus ran at ~16 fps once fog moved
 * every draw onto this path). The generic shader still works that way; each
 * program the game uses also gets its own copy with the stage words baked in
 * as constants and the loop unrolled, so every index is known at compile time
 * and the registers are plain registers. */
static const char s_generic_prefix[] =
    "#define RCST rcSt\n#define RCFIN rcFin\n#define RC_LOOP [loop]\n"
    "#define HF float\n#define HF3 float3\n#define HF4 float4\n"
    "#define PTEXT (hpPad.x > 0.5)\n#define PRC (rcOn.x)\n#define PTEX (textured > 0.5)\n#define PALPHA ((int)alphaFunc)\n";

/* A tablet's GPU sorts out hidden pixels before it runs their shader, but not for a shader that may discard: the alpha
 * test as a run-time switch cost every draw that. So there each shader is also made for one state: the alpha test
 * (none: no discard in it), textured or not, a glyph sheet or not, the combiners in use or not. Their arithmetic is on
 * colours, for which 16-bit floats do. AM_PS_VARIANTS=0/1 (test setting). */
static int ps_variants(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("AM_PS_VARIANTS");
#ifdef __ANDROID__
        on = !(e && e[0] == '0');
#else
        on = e && e[0] == '1';
#endif
    }
    return on;
}

static ID3DBlob *compile_src(const char *prefix, const char *entry, const char *target)
{
    ID3DBlob *code = NULL, *err = NULL;
    size_t pl = strlen(prefix), hl = sizeof s_hlsl - 1;
    char *src = (char *)malloc(pl + hl + 1);
    HRESULT hr;
    if (!src) return NULL;
    memcpy(src, prefix, pl); memcpy(src + pl, s_hlsl, hl); src[pl + hl] = 0;
    hr = D3DCompile(src, pl + hl, "am_d3d11", NULL, NULL,
                    entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                    &code, &err);
    free(src);
    if (FAILED(hr)) {
        fprintf(stderr, "[D3D11] shader %s failed: %s\n", entry,
                err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "?");
        if (err) ID3D10Blob_Release(err);
        return NULL;
    }
    if (err) ID3D10Blob_Release(err);
    return code;
}

static ID3DBlob *compile(const char *entry, const char *target)
{
    return compile_src(s_generic_prefix, entry, target);
}

/* Shaders made while the game runs (a combiner program's own pixel shader, a
 * vertex program's vertex shader) compile on a pool thread, not the GPU
 * model's: one took 100-200 ms and the frame it landed in hitched. Until one
 * is ready its draws take the path they took before it existed, the generic
 * combiner shader or the CPU vertex path, which draw the same picture more
 * slowly. AM_ASYNC_SHADERS=0 compiles in place again. */
enum { SH_PENDING, SH_READY, SH_FAILED };
typedef struct {
    char *src; size_t len; const char *name, *entry, *target; UINT flags;
    int pixel;                          /* 1 pixel shader, 0 vertex shader */
    void *volatile *out; volatile LONG *state; volatile LONG *counter;
} ShaderJob;

static int async_shaders(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("AM_ASYNC_SHADERS"); on = !(e && e[0] == '0'); }
    return on;
}

static void shader_job_run(ShaderJob *j)
{
    ID3DBlob *code = NULL, *err = NULL;
    void *obj = NULL;
    if (SUCCEEDED(D3DCompile(j->src, j->len, j->name, NULL, NULL, j->entry, j->target,
                             j->flags, 0, &code, &err))) {
        if (j->pixel)
            ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code),
                                           ID3D10Blob_GetBufferSize(code), NULL, (ID3D11PixelShader **)&obj);
        else
            ID3D11Device_CreateVertexShader(s_dev, ID3D10Blob_GetBufferPointer(code),
                                            ID3D10Blob_GetBufferSize(code), NULL, (ID3D11VertexShader **)&obj);
        ID3D10Blob_Release(code);
    } else {
        static volatile LONG shown;
        if (InterlockedIncrement(&shown) <= 4)
            fprintf(stderr, "[D3D11] %s shader did not compile: %s\n", j->pixel ? "combiner" : "vertex program",
                    err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "?");
    }
    if (err) ID3D10Blob_Release(err);
    InterlockedExchangePointer((PVOID volatile *)j->out, obj);
    if (obj && j->counter) InterlockedIncrement(j->counter);
    InterlockedExchange(j->state, obj ? SH_READY : SH_FAILED);
    free(j->src);
    free(j);
}

static void CALLBACK shader_job_cb(PTP_CALLBACK_INSTANCE inst, void *ctx)
{
    (void)inst;
    shader_job_run((ShaderJob *)ctx);
}

/* Takes src (malloc'd). In place when async shaders are off or the pool
 * refuses the job. */
static void shader_compile(char *src, size_t len, const char *name, const char *entry, const char *target,
                           UINT flags, int pixel, void *volatile *out, volatile LONG *state, volatile LONG *counter)
{
    ShaderJob *j = (ShaderJob *)malloc(sizeof *j);
    if (!j) { free(src); InterlockedExchange(state, SH_FAILED); return; }
    j->src = src; j->len = len; j->name = name; j->entry = entry; j->target = target; j->flags = flags;
    j->pixel = pixel; j->out = out; j->state = state; j->counter = counter;
    if (!async_shaders() || !TrySubmitThreadpoolCallback(shader_job_cb, j, NULL))
        shader_job_run(j);
}

/* Per-program pixel shaders (see s_generic_prefix). */
#define MAX_RC_PS 256
typedef struct { uint32_t key[37]; ID3D11PixelShader *volatile ps; volatile LONG state; } RcPs;
static RcPs s_rc_ps[MAX_RC_PS];
static int  s_rc_ps_n;

/* state: 0, or 1 | alpha function + 1 << 4 | textured << 8 | glyph sheet << 9 | combiners << 10 (ps_variants). */
static ID3D11PixelShader *rc_ps_for(const uint32_t st[8][4], const uint32_t fin[4], uint32_t state)
{
    uint32_t key[37];
    char pre[3072];
    int i, n = 0;
    RcPs *e;
    memcpy(key, st, 32 * 4); memcpy(key + 32, fin, 16); key[36] = state;
    for (i = 0; i < s_rc_ps_n; i++)
        if (!memcmp(s_rc_ps[i].key, key, sizeof key))
            return s_rc_ps[i].state == SH_READY ? s_rc_ps[i].ps : NULL;
    if (s_rc_ps_n >= MAX_RC_PS) return NULL;
    n += snprintf(pre + n, sizeof pre - n, "static const uint4 kSt[8] = {");
    for (i = 0; i < 8; i++)
        n += snprintf(pre + n, sizeof pre - n, "%suint4(%uu,%uu,%uu,%uu)", i ? "," : "",
                      st[i][0], st[i][1], st[i][2], st[i][3]);
    n += snprintf(pre + n, sizeof pre - n,
                  "};\nstatic const uint4 kFin = uint4(%uu,%uu,%uu,%uu);\n"
                  "#define RCST kSt\n#define RCFIN kFin\n#define RC_LOOP [unroll]\n",
                  fin[0], fin[1], fin[2], fin[3]);
    if (state)
        n += snprintf(pre + n, sizeof pre - n,
                      "#define HF min16float\n#define HF3 min16float3\n#define HF4 min16float4\n"
                      "#define PALPHA (%d)\n#define PTEX %d\n#define PTEXT %d\n#define PRC %d\n",
                      (int)((state >> 4) & 15) - 1, (state >> 8) & 1, (state >> 9) & 1, (state >> 10) & 1);
    else
        n += snprintf(pre + n, sizeof pre - n, "%s", strstr(s_generic_prefix, "#define HF "));
    e = &s_rc_ps[s_rc_ps_n++];
    memcpy(e->key, key, sizeof key);
    e->ps = NULL; e->state = SH_PENDING;
    {
        size_t hl = sizeof s_hlsl - 1;
        char *src = (char *)malloc((size_t)n + hl + 1);
        if (!src) { e->state = SH_FAILED; return NULL; }
        memcpy(src, pre, (size_t)n); memcpy(src + n, s_hlsl, hl); src[n + hl] = 0;
        shader_compile(src, (size_t)n + hl, "am_d3d11", "ps_main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3,
                       1, (void *volatile *)&e->ps, &e->state, NULL);
    }
    return e->state == SH_READY ? e->ps : NULL;
}

/* ---- Window ------------------------------------------------------------- */

/* Borderless fullscreen (AM_FULLSCREEN=1 at start; Alt+Enter or F11 toggles):
 * the window, without its frame, over the whole monitor it is on. No mode
 * change, so switching and alt-tabbing are instant. */
static int s_is_full;
#ifdef _WIN32
static volatile LONG s_hz_stale = 1;    /* the monitor's refresh rate may have changed */
static WINDOWPLACEMENT s_win_place = { sizeof(WINDOWPLACEMENT) };

static void toggle_fullscreen(HWND h)
{
    if (!s_is_full) {
        MONITORINFO mi = { sizeof mi };
        GetWindowPlacement(h, &s_win_place);
        if (!GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
        SetWindowLongA(h, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        s_is_full = 1;
    } else {
        SetWindowLongA(h, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPlacement(h, &s_win_place);
        SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        s_is_full = 0;
    }
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    {   /* the Esc and F1 menus, and keyboard play (am_overlay.c) */
        extern int am_overlay_wndproc(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *result);
        LRESULT r;
        if (am_overlay_wndproc(h, m, w, l, &r)) return r;
    }
    switch (m) {
    case WM_APP + 41:                          /* the menu's display setting: 1 fullscreen */
        if ((w != 0) != (s_is_full != 0)) toggle_fullscreen(h);
        return 0;
    case WM_SYSKEYDOWN:
        if (w == VK_RETURN && (l & (1 << 29))) { toggle_fullscreen(h); return 0; }
        break;
    case WM_KEYDOWN:
        if (w == VK_F11) { toggle_fullscreen(h); return 0; }
        break;
    case WM_SYSCHAR:
        if (w == VK_RETURN) return 0;          /* no beep on Alt+Enter */
        break;
    case WM_CLOSE: {
        extern void am_log_drain(void);   /* main.c */
        fprintf(stderr, "[EXIT] window closed\n");
        am_d3d11_release();
        am_log_drain();
        ExitProcess(0);
    }
        return 0;
    case WM_SIZE:
        s_resize_pending = 1;
        s_hz_stale = 1;
        return 0;
    case WM_MOVE:                              /* perhaps to another monitor */
    case WM_DISPLAYCHANGE:
        s_hz_stale = 1;
        break;
    }
    return DefWindowProcA(h, m, w, l);
}

/* Before the process ends: the GPU's work finished and the swap chain
 * released. Ending with frames still queued (ExitProcess at once, as every
 * quit did) left Windows in a state where the next start's frames were never
 * shown: at 3x and above every other start stalled at the first logos, each
 * Present waiting 3 s with the GPU idle, at 0.33 fps for good, on an RTX 3070
 * and a Radeon 680M alike (v1.0.9 too, at 3x). On the window's thread, which
 * is this one's (window close, the menu's quit, its restart). Once. */
void am_d3d11_release(void)
{
    static int done;
    ID3D11Query *q = NULL;
    D3D11_QUERY_DESC qd = { D3D11_QUERY_EVENT, 0 };
    BOOL idle = FALSE;
    int ms = 0;
    if (done || !s_ctx || !s_swap) return;
    done = 1;
    ID3D11DeviceContext_ClearState(s_ctx);
    if (SUCCEEDED(ID3D11Device_CreateQuery(s_dev, &qd, &q))) {
        ID3D11DeviceContext_End(s_ctx, (ID3D11Asynchronous *)q);
        ID3D11DeviceContext_Flush(s_ctx);
        while (ms < 2000 && ID3D11DeviceContext_GetData(s_ctx, (ID3D11Asynchronous *)q, &idle, sizeof idle, 0) == S_FALSE) {
            Sleep(1);
            ms++;
        }
        ID3D11Query_Release(q);
    }
    IDXGISwapChain_Release(s_swap);
    s_swap = NULL;
    fprintf(stderr, "[EXIT] GPU idle after %d ms, swap chain released\n", ms);
}

static void pump(void)
{
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

/* The menu, while the game is paused under it (am_overlay.c): on this
 * thread, the window's. */
void am_d3d11_pump(void)
{
    if (s_hwnd) pump();
}
#else
static void toggle_fullscreen(HWND h)
{
    (void)h;
    s_is_full = !s_is_full;
    SDL_SetWindowFullscreen(s_win, s_is_full ? true : false);
}

static int s_away;                              /* Android: the app is not on the screen */

#ifdef __ANDROID__
/* Android's app events: SDL only calls watchers with them, on the thread that pumps events. No window from "to the
 * background" until the app is back. */
static bool SDLCALL app_event(void *ctx, SDL_Event *ev)
{
    extern void am_vk_surface_lost(void);       /* vk/am_vk.c */
    extern void am_log_drain(void);             /* main_linux.c */
    extern void am_overlay_background(int on);
    (void)ctx;
    if (ev->type == SDL_EVENT_WILL_ENTER_BACKGROUND || ev->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
        am_vk_surface_lost();
        s_away = ev->type == SDL_EVENT_WILL_ENTER_BACKGROUND;
        am_overlay_background(s_away);
        fprintf(stderr, "[ANDROID] %s\n", s_away ? "to the background" : "back in the foreground");
        am_log_drain();
    } else if (ev->type == SDL_EVENT_TERMINATING) {
        fprintf(stderr, "[EXIT] closed by Android\n");
        am_log_drain();
        _exit(0);
    }
    return true;
}
#endif

static void sdl_event(const SDL_Event *ev)
{
    extern int am_overlay_sdl_event(const SDL_Event *ev, float scale);   /* am_overlay.c */
    /* The menus and keyboard play have the keys (they press the toolkit's for
     * the bound ones, as on Windows); the rest goes to the pad stand-in. */
    if (!am_overlay_sdl_event(ev, s_win ? SDL_GetWindowPixelDensity(s_win) : 1.0f))
        xbox_InputSdlEvent(ev);
    switch (ev->type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: {
        extern void am_log_drain(void);   /* main_linux.c */
        fprintf(stderr, "[EXIT] window closed\n");
        am_log_drain();
        _exit(0);
    }
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        s_resize_pending = 1;
        break;
    case SDL_EVENT_KEY_DOWN:
        if (!ev->key.repeat && (ev->key.key == SDLK_F11 || (ev->key.key == SDLK_RETURN && (ev->key.mod & SDL_KMOD_ALT))))
            toggle_fullscreen(NULL);
        break;
    }
}

static void deck_deliver(const SDL_Event *ev, void *ctx)
{
    (void)ctx;
    sdl_event(ev);
}

static void pump(void)
{
    extern unsigned long long sdl3pad_last_press_ns(void);   /* the toolkit's pad reader */
    extern int am_quit_signal(void);                          /* main_linux.c: SIGTERM, SIGINT or SIGHUP */
    SDL_Event ev;
    int deck = am_deck_active();
    int sig = am_quit_signal();
    if (sig) {
        extern void am_log_drain(void);   /* main_linux.c */
        fprintf(stderr, "[EXIT] quit by signal %d (%s)\n", sig,
                sig == SIGTERM ? "SIGTERM" : sig == SIGINT ? "SIGINT" : sig == SIGHUP ? "SIGHUP" : "?");
        am_log_drain();
        _exit(0);
    }
    /* Steam Deck, Desktop Mode: Steam's keys for controller presses are dropped (linux/am_deck_keys.c). The game
     * reads the pads itself (no controller events), so their presses are sampled here. */
    if (deck) { unsigned long long p = sdl3pad_last_press_ns(); if (p) am_deck_pad_pressed(p); }
    while (SDL_PollEvent(&ev))
        if (!am_deck_filter(&ev)) sdl_event(&ev);
    if (deck) {
        unsigned long long p = sdl3pad_last_press_ns();
        if (p) am_deck_pad_pressed(p);
        am_deck_flush(deck_deliver, NULL);
    }
    if (s_fs_req >= 0) {
        int on = s_fs_req;
        s_fs_req = -1;
        if ((on != 0) != (s_is_full != 0)) toggle_fullscreen(NULL);
    }
}

void am_d3d11_request_fullscreen(int on) { s_fs_req = on ? 1 : 0; }

void am_d3d11_window_pixels(int *w, int *h) { *w = s_pix_w; *h = s_pix_h; }

static void present_again(void);
static volatile int s_ov_on, s_ov_new;
static DWORD s_ov_last;

/* While the game is paused under the menu (am_overlay.c's idle hook, on
 * this thread): the window's events, and the last frame shown again with
 * the menu's new picture over it. */
void am_d3d11_pump(void)
{
    if (!s_win) return;
    pump();
    if (s_away) return;
#ifdef __ANDROID__
    {
        extern int am_touch_edit_dirty(void);   /* a control dragged in the editor */
        if (s_ov_on && am_touch_edit_dirty()) s_ov_last = GetTickCount() - 1000;
    }
#endif
    if (s_ov_on && (s_ov_new || GetTickCount() - s_ov_last > 100)) {
        s_ov_last = GetTickCount();
        present_again();
    }
}
#endif

static void make_back_rtv(void)
{
    ID3D11Texture2D *bb = NULL;
    if (s_back_rtv) { ID3D11RenderTargetView_Release(s_back_rtv); s_back_rtv = NULL; }
    if (SUCCEEDED(IDXGISwapChain_GetBuffer(s_swap, 0, &IID_ID3D11Texture2D, (void **)&bb))) {
        ID3D11Device_CreateRenderTargetView(s_dev, (ID3D11Resource *)bb, NULL, &s_back_rtv);
        ID3D11Texture2D_Release(bb);
    }
}

/* Hor+ and the picture options (defined with the render targets below). */
static float s_hp_k;
static int s_fullscreen;
static volatile LONG s_vsync;
static void hp_config(void);

static int init(void)
{
    WNDCLASSA wc;
    RECT r = { 0, 0, 1280, 960 };
    DXGI_SWAP_CHAIN_DESC sd;
    D3D11_INPUT_ELEMENT_DESC ie[4];
    D3D11_BUFFER_DESC bd;
    D3D11_RASTERIZER_DESC rd;
    D3D11_SAMPLER_DESC smp;
    ID3DBlob *vs, *ps, *bvs, *bps;
    HRESULT hr;
    IDXGIAdapter1 *gpu = NULL;

    if (s_ready) return 1;
    if (s_init_failed) return 0;
    s_init_failed = 1;                 /* cleared on success */
    hp_config();
    r.right = (LONG)(960.0f * (4.0f / 3.0f) / s_hp_k + 0.5f);   /* 1280 at 4:3, 1707 at 16:9 */

#ifdef _WIN32
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));   /* src/app.rc */
    wc.lpszClassName = "AMD3D11";
    RegisterClassA(&wc);
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    s_hwnd = CreateWindowA("AMD3D11", "Auto Modellista [D3D11]", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                           NULL, NULL, wc.hInstance, NULL);
    if (!s_hwnd) return 0;

    memset(&sd, 0, sizeof sd);
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = s_hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    /* AM_UNCAPPED=1: present with tearing, so the monitor's refresh does not
     * pace the window. A windowed flip-model swap chain presented at interval
     * 0 is still paced by the compositor at the refresh rate; that was the
     * 60 fps ceiling an uncapped test hit (docs/PERFORMANCE.md). A test
     * setting, with RECOMP_VBLANK_HZ: the game paces itself on the emulated
     * vblank. */
    {
        const char *u = getenv("AM_UNCAPPED");
        s_tearing = u && *u && strcmp(u, "0") != 0;
    }
    if (s_tearing)
        sd.Flags = 2048;   /* DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING */
    {   /* A laptop with two GPUs: the fast one (Windows' "high performance"
         * choice), not the default, which is usually the integrated one.
         * AM_GPU=default leaves the choice to Windows. */
        const char *g = getenv("AM_GPU");
        IDXGIFactory6 *f6 = NULL;
        if (!(g && strcmp(g, "default") == 0) &&
            SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory6, (void **)&f6)) && f6) {
            IDXGIAdapter1 *a = NULL;
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(IDXGIFactory6_EnumAdapterByGpuPreference(f6, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                                  &IID_IDXGIAdapter1, (void **)&a)) && a) {
                if (SUCCEEDED(IDXGIAdapter1_GetDesc1(a, &d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                    gpu = a;
                else
                    IDXGIAdapter1_Release(a);
            }
            IDXGIFactory6_Release(f6);
        }
    }
    hr = D3D11CreateDeviceAndSwapChain((IDXGIAdapter *)gpu, gpu ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0,
                                       D3D11_SDK_VERSION, &sd, &s_swap, &s_dev, NULL, &s_ctx);
    if (FAILED(hr) && gpu) {           /* that adapter refused: Windows' choice */
        IDXGIAdapter1_Release(gpu);
        gpu = NULL;
        hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0,
                                           D3D11_SDK_VERSION, &sd, &s_swap, &s_dev, NULL, &s_ctx);
    }
    if (FAILED(hr) && s_tearing) {
        fprintf(stderr, "[D3D11] tearing swap chain unsupported; presenting with vsync\n");
        s_tearing = 0;
        sd.Flags = 0;
        hr = D3D11CreateDeviceAndSwapChain((IDXGIAdapter *)gpu, gpu ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0,
                                           D3D11_SDK_VERSION, &sd, &s_swap, &s_dev, NULL, &s_ctx);
    } else if (s_tearing)
        fprintf(stderr, "[D3D11] AM_UNCAPPED: presenting with tearing, not paced by the monitor\n");
    if (gpu) IDXGIAdapter1_Release(gpu);
    if (FAILED(hr)) {
        fprintf(stderr, "[D3D11] device creation failed (0x%08lX)\n", (unsigned long)hr);
        return 0;
    }
    {   /* Which GPU we got: a software adapter (WARP, the Basic Render
         * Driver) runs every draw on the CPU. */
        IDXGIDevice *dd = NULL;
        IDXGIAdapter *ad = NULL;
        DXGI_ADAPTER_DESC desc;
        if (SUCCEEDED(ID3D11Device_QueryInterface(s_dev, &IID_IDXGIDevice, (void **)&dd)) && dd) {
            if (SUCCEEDED(IDXGIDevice_GetAdapter(dd, &ad)) && ad) {
                if (SUCCEEDED(IDXGIAdapter_GetDesc(ad, &desc))) {
                    char name[128];
                    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof name, NULL, NULL);
                    name[sizeof name - 1] = 0;
                    scale_limit_load(name);
                }
                if (SUCCEEDED(IDXGIAdapter_GetDesc(ad, &desc)))
                    fprintf(stderr, "[D3D11] adapter: %ls (vendor 0x%04X, %u MB dedicated, %u MB shared), feature level 0x%X\n",
                            desc.Description, desc.VendorId, (unsigned)(desc.DedicatedVideoMemory >> 20),
                            (unsigned)(desc.SharedSystemMemory >> 20), (unsigned)ID3D11Device_GetFeatureLevel(s_dev));
                if (SUCCEEDED(IDXGIAdapter_GetDesc(ad, &desc)) && desc.VendorId == 0x1414)
                    fprintf(stderr, "[D3D11] WARNING: this is Windows' software renderer: every frame is drawn by the CPU."
                            " The graphics card is disabled or has no driver (Device Manager, Display adapters).\n");
                IDXGIAdapter_QueryInterface(ad, &IID_IDXGIAdapter3, (void **)&s_adapter3);   /* video memory use, for hitches */
                IDXGIAdapter_Release(ad);
            }
            IDXGIDevice_Release(dd);
        }
    }
    {   /* Alt+Enter is ours (borderless), not DXGI's exclusive fullscreen */
        IDXGIFactory *fac = NULL;
        if (SUCCEEDED(IDXGISwapChain_GetParent(s_swap, &IID_IDXGIFactory, (void **)&fac)) && fac) {
            IDXGIFactory_MakeWindowAssociation(fac, s_hwnd, DXGI_MWA_NO_ALT_ENTER);
            IDXGIFactory_Release(fac);
        }
    }
    if (s_fullscreen)
        toggle_fullscreen(s_hwnd);
    make_back_rtv();
    {
        extern void am_overlay_start(HWND game);
        am_overlay_start(s_hwnd);
    }
#else
    (void)wc; (void)sd; (void)gpu;
    {
        int ww = (int)r.right, wh = 960;
        const char *u = getenv("AM_UNCAPPED");
        s_tearing = u && *u && strcmp(u, "0") != 0;
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            fprintf(stderr, "[D3D11] no display (%s); back end disabled\n", SDL_GetError());
            return 0;
        }
        {   /* fit the desktop: a Steam Deck is 1280x800 */
            SDL_Rect ub;
            if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &ub) && ub.h > 0 && wh > ub.h * 9 / 10) {
                float f = (float)(ub.h * 9 / 10) / (float)wh;
                ww = (int)((float)ww * f); wh = (int)((float)wh * f);
            }
        }
#ifdef __ANDROID__
        SDL_AddEventWatch(app_event, NULL);
#endif
        s_win = SDL_CreateWindow("Auto Modellista [Vulkan]", ww, wh,
                                 SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!s_win) {
            fprintf(stderr, "[D3D11] window: %s\n", SDL_GetError());
            return 0;
        }
        am_set_window_icon(s_win);
        hr = am11_create(s_win, s_vsync ? 1 : 0, &s_dev, &s_ctx, &s_swap);
        if (FAILED(hr)) {
            fprintf(stderr, "[D3D11] Vulkan could not start; back end disabled\n");
            return 0;
        }
        fprintf(stderr, "[D3D11] adapter: %s\n", am11_adapter_name());
        scale_limit_load(am11_adapter_name());
        xbox_InputSdlInit(s_win);
        s_hwnd = (HWND)s_win;
        if (s_fullscreen) toggle_fullscreen(s_hwnd);
        make_back_rtv();
        {
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(s_win, &pw, &ph);
            s_pix_w = pw; s_pix_h = ph;
        }
        {
            extern void am_overlay_start(HWND game);
            am_overlay_start(s_hwnd);
        }
    }
#endif
    am_texpack_init(s_dev);                   /* textures\ next to the exe, if there */

    vs = compile("vs_main", "vs_5_0");  ps = compile("ps_main", "ps_5_0");
    bvs = compile("blit_vs", "vs_5_0"); bps = compile("blit_ps", "ps_5_0");
    if (!vs || !ps || !bvs || !bps) {
        fprintf(stderr, "[D3D11] shader compile failed; back end disabled\n");
        return 0;
    }
    ID3D11Device_CreateVertexShader(s_dev, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), NULL, &s_vs);
    ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps), NULL, &s_ps);
#ifndef _WIN32
    { extern void am11_generic_ps(ID3D11PixelShader *ps); am11_generic_ps(s_ps); }
#endif
    ID3D11Device_CreateVertexShader(s_dev, ID3D10Blob_GetBufferPointer(bvs), ID3D10Blob_GetBufferSize(bvs), NULL, &s_blit_vs);
    ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(bps), ID3D10Blob_GetBufferSize(bps), NULL, &s_blit_ps);

    /* Matches Nv2aVertex: x y z rhw, diffuse 0xAARRGGBB, u v (texels). */
    memset(ie, 0, sizeof ie);
    ie[0].SemanticName = "POSITION"; ie[0].Format = DXGI_FORMAT_R32G32B32A32_FLOAT; ie[0].AlignedByteOffset = 0;
    ie[1].SemanticName = "COLOR";    ie[1].Format = DXGI_FORMAT_B8G8R8A8_UNORM;     ie[1].AlignedByteOffset = 16;
    ie[2].SemanticName = "TEXCOORD"; ie[2].Format = DXGI_FORMAT_R32G32_FLOAT;       ie[2].AlignedByteOffset = 20;
    ie[3].SemanticName = "FOG";      ie[3].Format = DXGI_FORMAT_R32_FLOAT;          ie[3].AlignedByteOffset = 28;
    hr = ID3D11Device_CreateInputLayout(s_dev, ie, 4, ID3D10Blob_GetBufferPointer(vs),
                                        ID3D10Blob_GetBufferSize(vs), &s_layout);
    ID3D10Blob_Release(vs); ID3D10Blob_Release(ps); ID3D10Blob_Release(bvs); ID3D10Blob_Release(bps);
    if (FAILED(hr)) return 0;

    memset(&bd, 0, sizeof bd);
    bd.ByteWidth = VB_VERTS * sizeof(Nv2aVertex);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &bd, NULL, &s_vb))) return 0;
    bd.ByteWidth = sizeof(Consts);
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &bd, NULL, &s_cb))) return 0;
    bd.ByteWidth = sizeof(RcConsts);
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &bd, NULL, &s_rc_cb))) return 0;

    /* Culling is done per triangle on the CPU from projected positions (see
     * nv2a_backend.h's advice), so the rasteriser never culls. */
    memset(&rd, 0, sizeof rd);
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ID3D11Device_CreateRasterizerState(s_dev, &rd, &s_rs);
    rd.ScissorEnable = TRUE;
    ID3D11Device_CreateRasterizerState(s_dev, &rd, &s_rs_scissor);
    rd.DepthBias = POSTER_BIAS;
    ID3D11Device_CreateRasterizerState(s_dev, &rd, &s_rs_scissor_poster);
#ifdef _WIN32
    if (FAILED(ID3D11DeviceContext_QueryInterface(s_ctx, &s_iid_ctx1, (void **)&s_ctx1)))
        s_ctx1 = NULL;
#else
    s_ctx1 = s_ctx;
#endif

    memset(&smp, 0, sizeof smp);
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11Device_CreateSamplerState(s_dev, &smp, &s_blit_sampler);
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    ID3D11Device_CreateSamplerState(s_dev, &smp, &s_point_sampler);

    if (!s_vs || !s_ps || !s_blit_vs || !s_blit_ps || !s_rs || !s_rs_scissor || !s_blit_sampler)
        return 0;
    s_init_failed = 0;
    {
        const char *e = getenv("AM_D3D11_COMBINERS");
        s_rc_enabled = !(e && e[0] == '0');
    }
    s_ready = 1;
    fprintf(stderr, "[D3D11] back end up\n");
    return 1;
}

/* ---- Render targets (one per guest colour surface) ------------------- */

typedef struct {
    uint32_t color_va, w, h;      /* guest size: what draws, clears and the VS work in */
    uint32_t hw, hh;              /* host texture size: w x h times the render scale, wider under Hor+ */
    ID3D11Texture2D          *tex;
    ID3D11RenderTargetView   *rtv;
    ID3D11ShaderResourceView *srv;
    ID3D11Texture2D          *ds_tex;
    ID3D11DepthStencilView   *dsv;
    uint32_t last_used;
    /* Who wrote it last: the GPU (a draw into it) or the game's CPU (its
     * guest memory changed). A surface the CPU fills -- menu art, movie
     * frames -- and the game then samples must come from guest memory; our
     * GPU copy of it was only ever cleared. */
    uint32_t gpu_frame, cpu_frame, guest_hash, hash_frame;
    int      hash_init;
    uint32_t clears_since_flip;   /* these three: frame skipping (frame_skip) */
    uint32_t fresh_run;           /* frames in a row that began by clearing it whole */
    uint8_t  fresh, skipping;     /* this frame did; this frame's drawing into it is left out */
    uint32_t draws_since_flip;    /* 0 at a flip: cleared but never drawn -> don't show it */
    int      sampled;             /* ever read back as a texture: off-screen, never presented */
} Target;

#define MAX_TARGETS 32
static Target   s_targets[MAX_TARGETS];
static Target  *s_bound;           /* currently bound as render target */
static Target  *s_present;         /* the surface to show at flip */
static Target  *s_last_onscreen;   /* the last flip-buffer candidate (never an off-screen one) */
/* Per-interval counters, printed every ~5 s (RECOMP_D3D11_STATS=0 silences). */
static unsigned s_st_held;
static unsigned s_st_uploads, s_st_evicts;     /* texture decodes / cache evictions */
static double   s_st_upload_ms, s_st_upload_max_ms;          /* flips that would have shown an empty frame */
static int      s_shown_once;
static unsigned s_st_draws, s_st_texreq, s_st_texok, s_st_rtt, s_st_rtt_self, s_st_rtt_guest;
static unsigned s_st_gpu_vsh;   /* program batches whose vertex program ran on the GPU */
static uint32_t s_frame = 1;

static uint32_t tex_hash(const Nv2aTexture *t, int full);
static int s_tex_force_full;      /* set around tex_get for CPU-fed render targets */

/* 1: sample this target from guest memory instead of the GPU copy. */
static int target_cpu_newer(Target *rt, const Nv2aTexture *tx)
{
    if (rt->hash_frame != s_frame) {
        /* Whole hash: the game may write a few glyphs into a CPU-fed
         * surface, and a sparse sample missed them (letters stayed blank). */
        uint32_t h = tex_hash(tx, 2);
        rt->hash_frame = s_frame;
        if (!rt->hash_init) { rt->hash_init = 1; rt->guest_hash = h; }
        else if (h != rt->guest_hash) { rt->guest_hash = h; rt->cpu_frame = s_frame; }
    }
    if (!rt->gpu_frame) return 1;               /* never drawn into: CPU-fed */
    return rt->cpu_frame > rt->gpu_frame;
}

static void target_free(Target *t)
{
    if (t->srv) ID3D11ShaderResourceView_Release(t->srv);
    if (t->rtv) ID3D11RenderTargetView_Release(t->rtv);
    if (t->tex) ID3D11Texture2D_Release(t->tex);
    if (t->dsv) ID3D11DepthStencilView_Release(t->dsv);
    if (t->ds_tex) ID3D11Texture2D_Release(t->ds_tex);
    memset(t, 0, sizeof *t);
}

/* ---- Frame skipping (AM_FRAMESKIP) ----------------------------------------
 *
 * The game moves on one step per frame, 60 a second: a device that draws 40
 * plays it at two thirds of its speed. When drawing is what holds it up, every
 * second frame's drawing is left out, or two of three where that is not enough:
 * the game runs at its own speed and shows fewer pictures.
 *
 * Only surfaces that every frame clears whole before anything else are left
 * out (the scene and the two flip buffers), so nothing is missing from the
 * next frame. Whatever is drawn once and kept, or drawn into over several
 * frames, is drawn. AM_FRAMESKIP: auto (Android's default), 0 (elsewhere the
 * default), 1 (always, a test). */
enum { FRESH_FRAMES = 30 };
static int s_skip_now;                  /* the frame being drawn is left out */

static int skip_batch(uint32_t color_va)
{
    int i;
    if (!s_skip_now) return 0;
    for (i = 0; i < MAX_TARGETS; i++)
        if (s_targets[i].tex && s_targets[i].color_va == color_va) return s_targets[i].skipping;
    return 0;
}

/* A clear of t: 1 if it is left out with the rest of its frame. */
static int skip_clear(Target *t, int whole)
{
    if (whole && !t->clears_since_flip && !t->draws_since_flip) {
        t->fresh = 1;
        t->skipping = s_skip_now && t->fresh_run >= FRESH_FRAMES && t->w >= 640 && t->h >= 448;
    }
    t->clears_since_flip++;
    return t->skipping;
}

static Target *target_find(uint32_t va)
{
    int i;
    for (i = 0; i < MAX_TARGETS; i++)
        if (s_targets[i].tex && s_targets[i].color_va == va)
            return &s_targets[i];
    return NULL;
}

/* ---- Hor+ widescreen (AM_ASPECT) ------------------------------------------
 *
 * The game builds every projection at 4:3 and draws at 640x480. AM_ASPECT
 * (16:9, 16:10, 21:9 or a ratio like 1.7778; 4:3 = off; main.c defaults it
 * to 16:9) shows more
 * at the sides instead of stretching:
 *
 *  - A 4:3 frame-sized target (>= 512 wide, about 4:3: not a 512x512 shadow
 *    map, whose lookups assume its own layout) gets a host texture 1/k as
 *    wide, k = (4/3) / aspect: 853 px for 640 at 16:9.
 *  - Every batch drawn into it is squeezed toward the centre by k in the VS
 *    (x' = (x - cx) * k + cx, then / guest width as before). The 4:3 view
 *    lands on the middle 640 host pixels at 1:1, and the 3D that fell off
 *    its edges -- the executor clips only at the near plane, so it is all
 *    still here -- fills the sides. 2D stays 4:3 in the middle columns;
 *    the race HUD is moved out to the edges guest-side (am_hud.c).
 *  - A flat full-width pass that is untextured (a fade) or samples a
 *    render target the GPU drew (the game composites its 3D from the
 *    off-screen 640x480 surface 0x822E0000) is not squeezed: it spans the
 *    whole host width, so a frame copy copies the wide frame 1:1. Full-screen
 *    art (menus, CPU-fed movie frames) stays 4:3.
 *  - The flip presents the target at its own width's aspect.
 *  - The game culls by its projection, so a 4:3 one dropped what only the
 *    sides show (objects popped in and out there). Its 4:3 projections are
 *    therefore built at the screen's aspect (am_overrides.c, sub_001075D0),
 *    so it keeps them. A draw made with such a projection is already as
 *    narrow as the squeeze makes a 4:3 one: it is drawn unsqueezed into a
 *    wide target, and stretched back to 4:3 into any other (a shadow or
 *    reflection map). draw_proj_k reads the aspect from the draw's own
 *    position rows, so every other draw is drawn as before.
 *    AM_WIDE_CULL=0 keeps the 4:3 projections (and the popping). */
static float s_hp_k = 1.0f;       /* 1: Hor+ off */

/* ---- Picture options (automodellista.ini [settings], or the environment) --
 *   AM_RENDER_SCALE   match (the default): the multiple that matches the
 *                     display (match_scale), lowered while the GPU cannot
 *                     hold 60 fps (scale_watch). 1, 2, 3, 4, 4.5 or 5
 *                     (scale_step): every render target drawn
 *                     at that multiple of the guest's size (2 = 1280x960 for
 *                     a 640x480 frame). Sharper 3D and 2D; costs GPU only
 *                     (the vertices are the same).
 *   AM_MIPMAPS        1 (default): textures the game gave mip levels get a
 *                     full GPU-made mip chain; less shimmer in the distance.
 *   AM_ANISO          0, 2, 4, 8, 16: anisotropic filtering on those textures
 *                     (sharper road and walls at a slant).
 *   AM_PRESENT_FILTER linear (default) or nearest ("integer", an older value: linear).
 *   AM_FULLSCREEN     1 (default): borderless fullscreen at start. Alt+Enter toggles.
 *   AM_VSYNC          1 (default): present on the monitor's refresh (no tearing);
 *                     0: present at once, tearing allowed where the display can. */
static double s_scale = 1.0;    /* always one of SCALES */
static unsigned s_aniso = 0;
static int s_scale_match = 1;     /* AM_RENDER_SCALE=match: s_scale follows the display */
static const double SCALES[] = { 1.0,
#ifdef __ANDROID__
    1.3,                    /* 624 lines: where a small tablet's 800 are too many and 480 are few (never in the menu) */
#endif
    2.0, 3.0, 4.0, 4.5, 5.0 };    /* 4.5: 2160 lines, exactly 4K's */
#define SCALE_TOP 5.0
static double s_scale_limit = SCALE_TOP;    /* match display's ceiling on this GPU (scale_watch) */

/* The first of SCALES at or above v (5 when none is). */
static double scale_step(double v)
{
    int i;
    for (i = 0; i < (int)(sizeof SCALES / sizeof SCALES[0]) - 1 && SCALES[i] < v - 1e-6; i++) ;
    return SCALES[i];
}

/* The step under v, 1 at the least. */
static double scale_below(double v)
{
    int i;
    for (i = (int)(sizeof SCALES / sizeof SCALES[0]) - 1; i > 0 && SCALES[i] >= v - 1e-6; i--) ;
    return SCALES[i];
}
static char s_gpu_name[128];        /* the adapter, for the saved ceiling */
static int s_mips = 1, s_present_filter = 1, s_fullscreen = 1;
static volatile LONG s_vsync = 1;

/* The menu's picture scaling (am_config.c's order: smooth, sharp), from the
 * next flip. */
void am_d3d11_set_present_filter(int index)
{
    s_present_filter = index == 1 ? 0 : 1;
}

/* The menu's vsync, from the next flip. */
void am_d3d11_set_vsync(int on)
{
    InterlockedExchange(&s_vsync, on ? 1 : 0);
}

/* The menu's render scale, screen shape and texture filtering, from the next
 * flip (live_apply): the menu runs on its own thread, the renderer on the
 * game's. */
static void hp_config(void);
static float shape_k(const char *e);
static volatile LONG s_want_scale /* tenths */, s_want_aniso = -1, s_want_shape;
static float s_want_k = 1.0f;

/* 0: match the display (worked out on the renderer's thread, where the
 * window is). */
void am_d3d11_set_render_scale(double scale)
{
    hp_config();
    InterlockedExchange(&s_want_scale, scale >= 1.0 ? (LONG)(scale_step(scale) * 10.0 + 0.5) : -1);
}

void am_d3d11_set_aniso(unsigned aniso)
{
    hp_config();
    InterlockedExchange(&s_want_aniso, (LONG)(aniso > 16 ? 16 : aniso));
}

void am_d3d11_set_aspect(const char *shape)
{
    hp_config();
    s_want_k = shape_k(shape);
    InterlockedExchange(&s_want_shape, 1);
}

static unsigned opt_uint(const char *name, unsigned def, unsigned lo, unsigned hi)
{
    const char *e = getenv(name);
    unsigned v = (e && *e) ? (unsigned)atoi(e) : def;
    return v < lo ? lo : v > hi ? hi : v;
}

/* A screen shape (AM_ASPECT: auto, 4:3, 16:9, a ratio) as Hor+'s k: 1 for
 * 4:3 and narrower. auto (the default) is the desktop's shape, the primary
 * monitor's, where the window opens. */
static float shape_k(const char *e)
{
    float a = 4.0f / 3.0f;
    if (!e || !*e || !_stricmp(e, "auto")) {
#ifdef _WIN32
        MONITORINFO mi = { sizeof mi };
        POINT origin = { 0, 0 };
        if (GetMonitorInfoA(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            LONG w = mi.rcMonitor.right - mi.rcMonitor.left, h = mi.rcMonitor.bottom - mi.rcMonitor.top;
            if (w > 0 && h > 0) a = (float)w / (float)h;
            fprintf(stderr, "[D3D11] screen shape: auto, the desktop's %ldx%ld (%.4f)\n", w, h, a);
        }
#else
        const SDL_DisplayMode *dm = NULL;
        if (SDL_InitSubSystem(SDL_INIT_VIDEO)) dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
        if (dm && dm->w > 0 && dm->h > 0) {
            a = (float)dm->w / (float)dm->h;
            fprintf(stderr, "[D3D11] screen shape: auto, the desktop's %dx%d (%.4f)\n", dm->w, dm->h, a);
        }
#endif
        e = "auto";
    } else {
        float n = 0, d = 0;
        if (sscanf(e, "%f:%f", &n, &d) == 2 && n > 0 && d > 0) a = n / d;
        else if (sscanf(e, "%f", &n) == 1 && n > 0) a = n;
    }
    if (a > 4.0f / 3.0f + 0.01f && a < 4.0f) {
        fprintf(stderr, "[D3D11] Hor+ widescreen: aspect %.4f (AM_ASPECT=%s), "
                        "4:3 frame targets %.3fx wider\n", a, e, a / (4.0f / 3.0f));
        return (4.0f / 3.0f) / a;
    }
    fprintf(stderr, "[D3D11] screen shape %s: 4:3, the original picture\n", e);
    return 1.0f;
}

/* Match display: the smallest multiple whose 3D is at least as sharp as the
 * screen shows it. The picture (4:3, or as wide as Hor+ makes it) is fitted
 * to the display the window is on (the primary one before there is a
 * window); its height there, over the guest's 480 lines, rounded up to
 * a step: 1080p 3x (1440 lines, scaled down), a Steam Deck's 800 2x, 1440p 3x, 4K 4.5x. */
/* AM_SCALE_EXACT=1 (Android's default): where the match is not a whole number,
 * the targets are made at exactly the display's lines instead of the next
 * whole multiple -- 2.5x for 1200 lines, where 3x would draw 44% more pixels
 * and shrink them. s_scale is still the step above it, one of
 * scale_watch's ladder; s_scale_fit is what that top step really is. */
static double s_scale_fit;
static double scale_factor(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("AM_SCALE_EXACT");
#ifdef __ANDROID__
        on = !(e && e[0] == '0');
#else
        on = e && e[0] == '1';
#endif
    }
    if (on && s_scale_match && s_scale_fit >= 1.0 && s_scale_fit < s_scale) return s_scale_fit;
    return s_scale;
}

static double match_scale(void)
{
    long w = 0, h = 0;
    double shown, aspect = (4.0 / 3.0) / (double)s_hp_k;
    double n;
#ifdef _WIN32
    MONITORINFOEXA mi;
    DEVMODEA dm;
    POINT origin = { 0, 0 };
    HMONITOR mon = s_hwnd ? MonitorFromWindow(s_hwnd, MONITOR_DEFAULTTOPRIMARY)
                          : MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    if (GetMonitorInfoA(mon, (MONITORINFO *)&mi)) {
        if (EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {   /* pixels, whatever the DPI scale */
            w = (long)dm.dmPelsWidth; h = (long)dm.dmPelsHeight;
        } else {
            w = mi.rcMonitor.right - mi.rcMonitor.left; h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        }
    }
#else
    const SDL_DisplayMode *dm = NULL;
    if (SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        SDL_DisplayID id = s_win ? SDL_GetDisplayForWindow(s_win) : 0;
        dm = SDL_GetDesktopDisplayMode(id ? id : SDL_GetPrimaryDisplay());
    }
    if (dm) {
        float d = dm->pixel_density > 0.0f ? dm->pixel_density : 1.0f;
        w = (long)(dm->w * d + 0.5f); h = (long)(dm->h * d + 0.5f);
    }
#endif
    {   /* AM_DISPLAY_SIZE=3840x2160: match that instead (test setting) */
        const char *e = getenv("AM_DISPLAY_SIZE");
        long ew, eh;
        if (e && sscanf(e, "%ldx%ld", &ew, &eh) == 2) { w = ew; h = eh; }
    }
    if (w <= 0 || h <= 0) {
        fprintf(stderr, "[D3D11] render scale: match display, no display size; 2x\n");
        return 2.0;
    }
    shown = (double)w / aspect < (double)h ? (double)w / aspect : (double)h;
    n = scale_step(shown / 480.0 - 0.02);
    s_scale_fit = shown / 480.0;
    if (n > s_scale_limit) {
        fprintf(stderr, "[D3D11] render scale: match display, %ldx%ld: %gx, this GPU's limit (%gx would match)\n",
                w, h, s_scale_limit, n);
        return s_scale_limit;
    }
    {
        double was = s_scale;
        s_scale = n;
        fprintf(stderr, "[D3D11] render scale: match display, %ldx%ld: %.4gx (%.0f lines for %.0f)\n",
                w, h, scale_factor(), 480.0 * scale_factor(), shown);
        s_scale = was;
    }
    return n;
}

/* The ceiling saved for this GPU ([settings] AM_RENDER_SCALE_LIMIT, kept
 * with AM_RENDER_SCALE_GPU, the adapter it was found on: another GPU starts
 * from the full match again). Called once the adapter is known. */
static void scale_limit_load(const char *gpu)
{
    const char *lim = getenv("AM_RENDER_SCALE_LIMIT"), *on = getenv("AM_RENDER_SCALE_GPU");
    char *cut;
    snprintf(s_gpu_name, sizeof s_gpu_name, "%s", gpu ? gpu : "");
    if ((cut = strstr(s_gpu_name, ", Vulkan")) != NULL) *cut = 0;   /* Linux: the GPU, not the path we draw with */
    if (!lim || !*lim || !on || strcmp(on, s_gpu_name)) {
#ifndef _WIN32
        /* An Adreno 5xx draws 2x at a third of the pictures 1x gets: match display is 1x there. */
        extern int am_vk_small_gpu(void);       /* vk/am_vk.c: those GPUs */
        if (!am_vk_small_gpu()) return;
        s_scale_limit = 1.0;
        if (s_scale_match && s_scale > 1.0) InterlockedExchange(&s_want_scale, -1);
#endif
        return;
    }
    s_scale_limit = atof(lim);
    if (s_scale_limit < 1.0 || s_scale_limit >= SCALE_TOP) { s_scale_limit = SCALE_TOP; return; }
    s_scale_limit = scale_step(s_scale_limit);
    fprintf(stderr, "[D3D11] render scale: match display stays at %gx or lower on this GPU (it could not hold "
                    "60 fps above it; pick a scale in the menu to choose yourself)\n", s_scale_limit);
    if (s_scale_match && s_scale > s_scale_limit) InterlockedExchange(&s_want_scale, -1);
}

/* Match display, kept at 60 fps: while the scale is match display (never a
 * scale the player picked), a GPU that cannot hold 60 fps gets one step less,
 * and again later if needed, down to 1x. The frame rate is taken each second;
 * three seconds in a row under 55 fps lower the scale (a dip shorter than
 * that is left alone). The step is kept, and saved with the GPU's name
 * (scale_limit_load), when the next three seconds are back at 55 or clearly
 * faster (15%): a frame rate the GPU isn't holding back (the CPU, a scene the
 * game draws at 30) gets the scale back, nothing saved, and no more checks
 * this run. Each second leaves out its slowest 5% of frames, so stalls that
 * come and go don't count. Time while the Esc or F1 menu is up, and any gap over 250 ms (a
 * load, the window moved), start the count again. Only the first 30 minutes
 * of a run are watched (a step being judged then still finishes). The cost:
 * a timer read a frame, and a sort of about 60 numbers a second. AM_SCALE_WATCH_FPS (55) and
 * AM_SCALE_WATCH_MINUTES (30) move the line and the time, for tests. */
static void scale_limit_save(double limit)
{
    char v[16];
    snprintf(v, sizeof v, "%.10g", limit);
    if (!WritePrivateProfileStringA("settings", "AM_RENDER_SCALE_LIMIT", v, am_ini_path()) ||
        !WritePrivateProfileStringA("settings", "AM_RENDER_SCALE_GPU", s_gpu_name, am_ini_path()))
        fprintf(stderr, "[D3D11] render scale: could not save it in %s\n", am_ini_path());
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

#ifdef __ANDROID__
/* Whether a race is being driven: the game turned a pad's buttons into the car's actions within the last half second
 * (am_overrides.c, sub_000E6910). */
static int in_race(void)
{
    extern volatile unsigned g_am_race_ticks;
    static unsigned seen, idle = 1000;
    unsigned t = g_am_race_ticks;
    if (t != seen) { seen = t; idle = 0; }
    else if (idle < 1000) idle++;
    return idle < 30;
}
static int s_in_race;           /* this flip's */
#endif

static void scale_watch(void)
{
    extern int am_overlay_open(void);   /* am_overlay.c */
    enum { SECONDS = 3, MAX_FRAMES = 512 };
    static LARGE_INTEGER freq, last, start;
    static double frame_ms[MAX_FRAMES], line_fps, sec_ms, run_fps, before_fps, minutes;   /* before_fps: the rate
                                                                       that made the last step (0: none) */
    static double before_scale;
    static unsigned frames;
    static int slow, secs, off;
    LARGE_INTEGER now;
    double d, fps, kept_ms, second;
    unsigned i, trim;
#ifdef __ANDROID__
    /* Judged by races only: the opening movie's full-screen layers keep a small tablet's GPU at 40 fps, a race does
     * not. Everywhere else frames are left out instead (frame_skip). */
    s_in_race = in_race();
    if (!s_in_race) { last.QuadPart = 0; sec_ms = run_fps = 0.0; frames = 0; slow = secs = 0; return; }
#endif
    if (off || !s_scale_match || (s_scale <= 1.0 && !before_fps) || am_overlay_open()) {
        last.QuadPart = 0; sec_ms = run_fps = 0.0; frames = 0; slow = secs = 0;
        return;
    }
    if (!freq.QuadPart) {
        const char *e = getenv("AM_SCALE_WATCH_FPS");
        line_fps = e && *e ? atof(e) : 55.0;
        if (line_fps < 5.0 || line_fps > 240.0) line_fps = 55.0;
        e = getenv("AM_SCALE_WATCH_MINUTES");
        minutes = e && *e ? atof(e) : 30.0;
        if (minutes <= 0.0) minutes = 30.0;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
    }
    QueryPerformanceCounter(&now);
    if (!before_fps && (double)(now.QuadPart - start.QuadPart) > (double)freq.QuadPart * minutes * 60.0) {
        fprintf(stderr, "[D3D11] render scale: %g minutes in, match display stays at %gx this run\n",
                minutes, s_scale);
        off = 1;
        return;
    }
    d = last.QuadPart ? (double)(now.QuadPart - last.QuadPart) * 1000.0 / (double)freq.QuadPart : -1.0;
    last = now;
    if (d < 0.0) return;
    if (d > 250.0) { sec_ms = run_fps = 0.0; frames = 0; slow = secs = 0; return; }
    sec_ms += d;
    if (frames < MAX_FRAMES) frame_ms[frames++] = d;
    if (sec_ms < 1000.0) return;
    /* This second's frame rate without its slowest 5% of frames (3 at 60 fps): stalls that come and go (a
     * shader compiled, textures streamed in) are not the GPU being too slow for the scale. */
    qsort(frame_ms, frames, sizeof frame_ms[0], cmp_double);
    trim = frames / 20;
    for (kept_ms = 0.0, i = 0; i < frames - trim; i++) kept_ms += frame_ms[i];
    fps = kept_ms > 0.0 ? (frames - trim) * 1000.0 / kept_ms : 0.0;
    second = sec_ms;
    sec_ms = 0.0; frames = 0;
    if (before_fps) {   /* the seconds after a step: did it help? */
        run_fps += fps;
        if (++secs < SECONDS) return;
        fps = run_fps / SECONDS;
        run_fps = 0.0; secs = 0;
        if (fps >= line_fps || fps > before_fps * 1.15) {
            fprintf(stderr, "[D3D11] render scale: match display at %gx runs at %.0f fps (%.0f at %gx); "
                            "%gx from now on with this GPU\n",
                    s_scale, fps, before_fps, before_scale, s_scale_limit);
            scale_limit_save(s_scale_limit);
            before_fps = 0.0;
            return;
        }
        fprintf(stderr, "[D3D11] render scale: %gx was no faster (%.0f fps, %.0f at %gx): not the GPU; "
                        "back to %gx, nothing saved\n", s_scale, fps, before_fps, before_scale, before_scale);
        s_scale_limit = before_scale;
        before_fps = 0.0;
        off = 1;
        InterlockedExchange(&s_want_scale, -1);
        return;
    }
#ifndef _WIN32
    {   /* A second the drawing thread spent working, not waiting for the GPU, was slow on the CPU's side (a race's start
         * on a small tablet: the same 37 fps at 1x and 1.7x): a lower scale would not help it. */
        extern double am_vk_blocked_ms(void);
        static double last_blocked;
        double b = am_vk_blocked_ms(), share = (b - last_blocked) / (second > 0.0 ? second : 1000.0);
        last_blocked = b;
        if (share < 0.25) { slow = 0; run_fps = 0.0; return; }
    }
#endif
    if (fps >= line_fps) { slow = 0; run_fps = 0.0; return; }
    run_fps += fps;
    if (++slow < SECONDS) return;
    before_fps = run_fps / SECONDS;     /* the slow seconds' rate */
    run_fps = 0.0; slow = 0;
    before_scale = s_scale;
    s_scale_limit = scale_below(s_scale);
    fprintf(stderr, "[D3D11] render scale: match display at %gx ran at %.0f fps for %d s (under %.0f); trying %gx\n",
            s_scale, before_fps, SECONDS, line_fps, s_scale_limit);
    InterlockedExchange(&s_want_scale, -1);   /* live_apply: the match again, under the new ceiling */
}

static void hp_config(void)
{
    static int done;
    const char *e;
    if (done) return;   /* before any getenv: this runs per draw */
    done = 1;
    e = getenv("AM_ASPECT");
    {
        const char *sc = getenv("AM_RENDER_SCALE");
        s_scale_match = !sc || !*sc || !_stricmp(sc, "match") || atoi(sc) < 1;
        s_scale = scale_step(sc && *sc ? atof(sc) : 1.0);
    }
    s_aniso = opt_uint("AM_ANISO", 0, 0, 16);
    s_mips = (int)opt_uint("AM_MIPMAPS", 1, 0, 1);
    s_fullscreen = (int)opt_uint("AM_FULLSCREEN", 1, 0, 1);
    s_vsync = (LONG)opt_uint("AM_VSYNC", 1, 0, 1);
    {
        const char *f = getenv("AM_PRESENT_FILTER");
        s_present_filter = (f && !_stricmp(f, "nearest")) ? 0 : 1;
    }
    s_hp_k = shape_k(e);
    am_border_set(getenv("AM_BORDER"));
    if (s_scale_match) s_scale = match_scale();
    fprintf(stderr, "[D3D11] picture: render scale %gx%s, mipmaps %s, anisotropic %ux, present %s%s%s\n",
            s_scale, s_scale_match ? " (match display)" : "", s_mips ? "on" : "off", s_aniso,
            s_present_filter == 0 ? "nearest" : "linear",
            s_fullscreen ? ", fullscreen" : "", s_vsync ? ", vsync" : "");
}

/* For am_hud.c: the side padding of a 640-wide frame in guest pixels (the
 * distance the 4:3 columns' edges moved in from the screen's), 0 when Hor+
 * is off or this back end is not the renderer (AM_D3D11=0). */
float am_hor_pad(void)
{
    const char *e = getenv("AM_D3D11");
    if (e && e[0] == '0') return 0.0f;
    hp_config();
    return s_hp_k < 0.999f ? 320.0f * (1.0f / s_hp_k - 1.0f) : 0.0f;
}

/* The aspect the game's 4:3 projections are built at under Hor+ (the
 * screen's), or 0 when Hor+ is off or AM_WIDE_CULL=0. Called by
 * am_overrides.c's sub_001075D0 wrapper, maybe before the first draw. */
/* The menus' help box and text under Hor+: moved left this many guest pixels
 * to the centre of the background's TV picture. The game puts them 54 right
 * of centre, the box running off a 4:3 TV's right edge. They are 3D pieces
 * from the UI atlas (HELP_ATLAS) and a glyph sheet; be_draw_program sends
 * those to the CPU, and be_draw moves the ones that land in the panel's rows
 * (HELP_TOP..HELP_BOTTOM: not the cables or arrows from the same atlas, nor
 * the "main menu" label above). AM_HELP_CENTER=0 leaves them. */
#define HELP_ATLAS  0x47a411a810a348baull   /* the menus' UI parts: cables, arrows, the help panel */
#define OPT_ATLAS   0x317b7c5585021e0bull   /* HELP_ATLAS in purple: options, ranking, save/load */
#define NET_ATLAS   0x6aeb9ba11bf1a927ull   /* the online screens' parts: their green border, the lobby's help panel (ten rows lower) */
#define GARAGE_ATLAS 0x5e8b269145eb1646ull  /* garage life's parts: its blue border (menu_frame) */
#define HELP_TOP    350.0f                  /* the help panel's rows on the 448-line picture */
#define HELP_BOTTOM 440.0f
float am_d3d11_help_shift(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("AM_HELP_CENTER"); on = !(e && e[0] == '0'); }
    hp_config();
    return on && s_hp_k < 0.999f ? 54.0f : 0.0f;
}

float am_d3d11_wide_aspect(void)
{
    static int off = -1;
    if (off < 0) { const char *e = getenv("AM_WIDE_CULL"); off = e && e[0] == '0'; }
    hp_config();
    return (!off && s_hp_k < 0.999f) ? (4.0f / 3.0f) / s_hp_k : 0.0f;
}

/* A program draw's projection: s_hp_k when it was built at the wide aspect
 * (am_d3d11_wide_aspect), else 1. The position's x and y rows, less their
 * part along w, have lengths in the ratio 1 / aspect for any camera that
 * only turns and scales evenly: the game's programs write clip space (the
 * viewport is applied after), so aspect = |y| / |x|. Rows not made by one dp4
 * of v0 with a constant each, or any other aspect: 1 (squeezed as a 4:3 draw). */
static const Nv2aBatch *s_proj_b;   /* the batch s_proj_k belongs to */
static float s_proj_k = 1.0f;
static int s_scene_wide;            /* the last told perspective draw was wide (draw_proj_k) */
/* This frame, and the one before, drew some told-wide perspective draw: a
 * race does, thousands, the menus none, though the game builds its wide
 * camera there too. Only then is a draw the game projected itself wide. */
static int s_frame_wide, s_frame_wide_prev;

/* The projections' x scales (am_overrides.c, sub_001075D0): the last few
 * seen, each marked wide or 4:3.
 *
 * |y| / |x| tells a wide draw only when its world matrix scales x and y
 * alike. The cars' wheels are pieces scaled unevenly, so theirs is anything
 * (1.3 to 2.2 at 16:9) and they were squeezed off their cars. A
 * camera-facing draw (each row along one axis: x, y and w along three
 * different ones) is told by its x scale instead (|x| = sx |w|), when only
 * one kind of projection has it: the HUD's 3D tachometer, a 4:3 one's. */
#define PROJ_NOTES 8
static volatile float s_note_sx[PROJ_NOTES];
static volatile LONG s_note_kind[PROJ_NOTES];       /* 0 empty, 1 4:3, 2 wide */
static volatile LONG s_note_next;

void am_d3d11_proj_note(float sx, int wide)
{
    int i;
    for (i = 0; i < PROJ_NOTES; i++)
        if (s_note_kind[i] == (wide ? 2 : 1) && fabsf(s_note_sx[i] - sx) <= sx * 1e-5f) return;
    i = (int)(InterlockedIncrement(&s_note_next) % PROJ_NOTES);
    s_note_kind[i] = 0;
    s_note_sx[i] = sx;
    s_note_kind[i] = wide ? 2 : 1;
}

/* The projections' depth terms, the same way: q = _33 / _34 (far / (far -
 * near)) and the near plane n. A vertex the game projected itself (the
 * wheels' faces, the cars' shadows, smoke, the gauge's panels) has z =
 * zscale q (1 - n rhw) for the projection that made it, so its z and rhw name
 * it: all have near 1, but the scene's are far out (q 1.0007) and the gauge's
 * near (q 1.111) (depth_kind). */
static volatile float s_dnote_q[PROJ_NOTES], s_dnote_n[PROJ_NOTES];
static volatile LONG s_dnote_kind[PROJ_NOTES];      /* 0 empty, 1 4:3, 2 wide */
static volatile LONG s_dnote_flip[PROJ_NOTES];      /* the flip it was last built in */
static volatile LONG s_dnote_next;
static volatile LONG s_flips;                       /* frames shown (shot_maybe) */

void am_d3d11_depth_note(float q, float n, int wide)
{
    int i;
    for (i = 0; i < PROJ_NOTES; i++)
        if (s_dnote_kind[i] == (wide ? 2 : 1) && fabsf(s_dnote_q[i] - q) <= q * 1e-5f &&
            fabsf(s_dnote_n[i] - n) <= fabsf(n) * 1e-5f) { s_dnote_flip[i] = s_flips; return; }
    i = (int)(InterlockedIncrement(&s_dnote_next) % PROJ_NOTES);
    s_dnote_kind[i] = 0;
    s_dnote_q[i] = q;
    s_dnote_n[i] = n;
    s_dnote_flip[i] = s_flips;
    s_dnote_kind[i] = wide ? 2 : 1;
}

/* Which kinds of projection built in the last few frames have depth terms
 * q and n: bit 1 << 1 a 4:3 one, 1 << 2 a wide one. */
static int note_fit(float q, float n)
{
    int j, fit = 0;
    for (j = 0; j < PROJ_NOTES; j++) {
        LONG k = s_dnote_kind[j];
        if (!k || (LONG)(s_flips - s_dnote_flip[j]) > 4) continue;
        if (fabsf(s_dnote_q[j] - q) <= q * 2e-5f && fabsf(s_dnote_n[j] - n) <= n * 2e-3f) fit |= 1 << k;
    }
    return fit;
}

/* Whether some projection of that kind (1 4:3, 2 wide) has x scale sx. */
static int proj_noted(float sx, LONG kind)
{
    int i;
    for (i = 0; i < PROJ_NOTES; i++)
        if (s_note_kind[i] == kind && fabsf(s_note_sx[i] - sx) <= sx * 2e-4f) return 1;
    return 0;
}

/* A draw's clip-space aspect with its world matrix's own scale taken out.
 * The rows are x = sx r1 S, y = sy r2 S, w = r3 S: r1..r3 the camera's
 * orthonormal axes in model space, S the model's scale on each of its axes
 * (a wheel's width is not its radius). With u = 1 / S^2, the rows'
 * orthogonality gives sum x_i w_i u_i = sum y_i w_i u_i = sum x_i y_i u_i = 0,
 * so u lies along the cross product of two of those, and sy / sx is
 * sqrt(sum y_i^2 u_i / sum x_i^2 u_i). 0 when the rows leave u undecided
 * (a model turned only about one of its own axes, or not at all). *even:
 * how far the scale is from the same on every axis (largest u / smallest). */
static float solve_aspect(const float rx[3], const float ry[3], const float w[3], float *even)
{
    float A[3], B[3], C[3], c[3][3], *u = 0, best = 1e-4f, nx = 0, ny = 0, nw = 0, sx = 0, sy = 0, lo, hi;
    int i, j;
    for (i = 0; i < 3; i++) { nx += rx[i] * rx[i]; ny += ry[i] * ry[i]; nw += w[i] * w[i]; }
    nx = sqrtf(nx); ny = sqrtf(ny); nw = sqrtf(nw);
    for (i = 0; i < 3; i++) {
        A[i] = rx[i] * w[i] / (nx * nw); B[i] = ry[i] * w[i] / (ny * nw); C[i] = rx[i] * ry[i] / (nx * ny);
    }
#define AM_CROSS(o, a, b) (o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0])
    AM_CROSS(c[0], A, B); AM_CROSS(c[1], A, C); AM_CROSS(c[2], B, C);
#undef AM_CROSS
    for (j = 0; j < 3; j++) {
        float m = sqrtf(c[j][0] * c[j][0] + c[j][1] * c[j][1] + c[j][2] * c[j][2]);
        if (m > best) { best = m; u = c[j]; }
    }
    if (!u) return 0.0f;
    if (u[0] + u[1] + u[2] < 0) for (i = 0; i < 3; i++) u[i] = -u[i];
    lo = hi = u[0];
    for (i = 1; i < 3; i++) { if (u[i] < lo) lo = u[i]; if (u[i] > hi) hi = u[i]; }
    if (lo <= hi * 1e-3f) return 0.0f;
    *even = hi / lo;
    for (i = 0; i < 3; i++) { sx += rx[i] * rx[i] * u[i]; sy += ry[i] * ry[i] * u[i]; }
    return sx > 0.0f ? sqrtf(sy / sx) : 0.0f;
}

/* The one axis a row lies along (the others under 1e-4 of it), or -1. */
static int row_axis(const float r[3])
{
    int i, m = 0;
    for (i = 1; i < 3; i++) if (fabsf(r[i]) > fabsf(r[m])) m = i;
    for (i = 0; i < 3; i++) if (i != m && fabsf(r[i]) > fabsf(r[m]) * 1e-4f) return -1;
    return fabsf(r[m]) > 0.0f ? m : -1;
}

/* The capture's draw log (capture_flip): every frame's lines kept in
 * memory, the last CAP_FRAMES of them, so a press just after a glitch that
 * lasted one frame still holds it. s_cap: AM_CAPTURE=1 is on. */
#define CAP_FRAMES 120
static int s_cap;
static unsigned s_cap_draw;
static char *s_cap_buf[CAP_FRAMES];
static size_t s_cap_len[CAP_FRAMES], s_cap_size[CAP_FRAMES];
static unsigned s_cap_cur;

static void cap_printf(const char *fmt, ...)
{
    va_list ap;
    int n;
    unsigned c = s_cap_cur;
    for (;;) {
        size_t room = s_cap_size[c] - s_cap_len[c];
        va_start(ap, fmt);
        n = s_cap_buf[c] ? vsnprintf(s_cap_buf[c] + s_cap_len[c], room, fmt, ap) : -1;
        va_end(ap);
        if (n >= 0 && (size_t)n < room) { s_cap_len[c] += (size_t)n; return; }
        {
            size_t want = s_cap_size[c] ? s_cap_size[c] * 2 : 65536;
            char *nb = (char *)realloc(s_cap_buf[c], want);
            if (!nb) return;
            s_cap_buf[c] = nb;
            s_cap_size[c] = want;
        }
    }
}

static float draw_proj_k(const Nv2aSurface *s, const Nv2aProgramDraw *p)
{
    int idx[4], i, ax, ay, aw, facing = 0, sure = 0, is_wide = 0;
    float wide = am_d3d11_wide_aspect(), rx[3], ry[3], w[3], ww = 0, xw = 0, yw = 0, lx = 0, ly = 0, a, k;
    if (wide <= 0.0f || !s->width || !s->height) return 1.0f;
    if (!am_vsh_pos_consts(p->program, p->program_count, idx)) {
        if (s_cap) {
            uint32_t j;
            cap_printf("%u SKIP no-matrix verts=%u %ux%u prog=", ++s_cap_draw, p->vertex_count, s->width, s->height);
            for (j = 0; j < p->program_count && j < 40; j++)
                cap_printf("%08x%08x%08x%08x ", p->program[j][0], p->program[j][1], p->program[j][2], p->program[j][3]);
            cap_printf("\n");
        }
        return 1.0f;
    }
    for (i = 0; i < 3; i++) {
        rx[i] = p->constants[idx[0]][i]; ry[i] = p->constants[idx[1]][i]; w[i] = p->constants[idx[2]][i];
        ww += w[i] * w[i]; xw += rx[i] * w[i]; yw += ry[i] * w[i];
    }
    if (ww < 1e-20f) {                                  /* no perspective: 2D */
        if (s_cap) cap_printf("%u SKIP 2d verts=%u %ux%u\n", ++s_cap_draw, p->vertex_count, s->width, s->height);
        return 1.0f;
    }
    for (i = 0; i < 3; i++) {
        float x = rx[i] - xw / ww * w[i], y = ry[i] - yw / ww * w[i];
        lx += x * x; ly += y * y;
    }
    if (lx < 1e-20f || ly < 1e-20f) return 1.0f;
    a = sqrtf(ly / lx);   /* clip space: the rows hold no viewport */
    ax = row_axis(rx); ay = row_axis(ry); aw = row_axis(w);
    if (ax >= 0 && ay >= 0 && aw >= 0 && ax != ay && ax != aw && ay != aw) {
        float sx = sqrtf((rx[0] * rx[0] + rx[1] * rx[1] + rx[2] * rx[2]) / ww);
        int n43 = proj_noted(sx, 1), nw = proj_noted(sx, 2);
        facing = 1;
        if (n43 != nw) { sure = 1; is_wide = nw; }
    } else if (fabsf(a - wide) < wide * 0.005f) {
        sure = is_wide = 1;
    } else {
        float even = 0.0f, sa = solve_aspect(rx, ry, w, &even);
        if (sa > 0.0f) {
            facing = 3;
            a = sa;
            is_wide = fabsf(sa - wide) < wide * 0.005f;
            sure = is_wide || fabsf(sa - 4.0f / 3.0f) < 0.007f || even < 1.01f;
        }
    }
    {
        /* Its projection's depth terms say first: the z row is q times the w
         * row, less q n, whatever the world matrix (note_fit), where x and y
         * can be fooled (a wheel scaled unevenly solves to 4:3 at some angles;
         * a car's shadow, flattened onto the road, to nothing). The sky and
         * the gauges are drawn with 4:3 projections only; the cars with the
         * scene's, which is wide when the frame draws wide at all (the menus
         * build it too, and draw 4:3). Failing that, x and y; failing those,
         * the draw before: its own car. */
        int fit = 0;
        if (idx[3] >= 0) {
            float zw = 0.0f, q, n;
            for (i = 0; i < 3; i++) zw += p->constants[idx[3]][i] * w[i];
            q = zw / ww;
            if (q > 0.0f) {
                n = fabsf((q * p->constants[idx[2]][3] - p->constants[idx[3]][3]) / q);
                fit = note_fit(q, n);
            }
        }
        /* Not one whose depth says 4:3: the garage's race screen has a pulsing
         * piece that is, twice a pulse, as wide as the garage's own wide
         * camera would make it, and a frame told wide is drawn unsqueezed
         * (issue 24). */
        if (sure && is_wide && fit != 2) s_frame_wide = 1;
        if ((fit & 4) && (s_frame_wide || s_frame_wide_prev)) { sure = is_wide = 1; facing += 8; }
        else if (fit == 2) { sure = 1; is_wide = 0; facing += 8; }
    }
    if (sure) s_scene_wide = is_wide;
    else { is_wide = s_scene_wide; facing += 4; }
    k = is_wide ? s_hp_k : 1.0f;
    if (s_cap)
        cap_printf("%u %s %d %.4f %u %ux%u c=%d,%d,%d x=(%.6g %.6g %.6g %.6g) y=(%.6g %.6g %.6g %.6g) w=(%.6g %.6g %.6g %.6g)\n",
                ++s_cap_draw, is_wide ? "WIDE" : "4:3", facing, a, p->vertex_count, s->width, s->height, idx[0], idx[1], idx[2],
                rx[0], rx[1], rx[2], p->constants[idx[0]][3], ry[0], ry[1], ry[2], p->constants[idx[1]][3],
                w[0], w[1], w[2], p->constants[idx[2]][3]);
    if (s_cap && idx[3] >= 0)
        cap_printf("   z=(%.9g %.9g %.9g %.9g)\n", p->constants[idx[3]][0], p->constants[idx[3]][1],
                   p->constants[idx[3]][2], p->constants[idx[3]][3]);
    return k;
}

/* A target Hor+ widens: frame-sized and about 4:3. */
static int hp_target(uint32_t w, uint32_t h)
{
    int d = (int)(w * 3u) - (int)(h * 4u);
    if (d < 0) d = -d;
    return s_hp_k < 0.999f && w >= 512 && h >= 384 && (uint32_t)d <= w / 4u;
}

/* Guest x on t to host pixels, squeezed (sq) as the VS squeezes a batch. */
static LONG hp_host_x(const Target *t, float x, int sq)
{
    if (t->hw != t->w && sq)
        x = (x - t->w * 0.5f) * s_hp_k + t->w * 0.5f;
    return (LONG)(x * (float)t->hw / (float)t->w + 0.5f);
}

/* Guest y on t to host pixels (the render scale). */
static LONG hp_host_y(const Target *t, float y)
{
    return (LONG)(y * (float)t->hh / (float)t->h + 0.5f);
}

static unsigned s_st_regrow;

static int target_alloc(Target *t, uint32_t w, uint32_t h)
{
    D3D11_TEXTURE2D_DESC td;
    uint32_t hw = (uint32_t)((hp_target(w, h) ? (double)w / s_hp_k : (double)w) * scale_factor() + 0.5);   /* 853.33 at 16:9: 3840 at 4.5x */
    uint32_t hh = (uint32_t)(h * scale_factor() + 0.5);
    if (hw > 16384) hw = 16384;
    if (hh > 16384) hh = 16384;

    memset(&td, 0, sizeof td);
    td.Width = hw; td.Height = hh;
    td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &t->tex))) return 0;
    ID3D11Device_CreateRenderTargetView(s_dev, (ID3D11Resource *)t->tex, NULL, &t->rtv);
    ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)t->tex, NULL, &t->srv);

    td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &t->ds_tex)))
        ID3D11Device_CreateDepthStencilView(s_dev, (ID3D11Resource *)t->ds_tex, NULL, &t->dsv);
    t->w = w; t->h = h; t->hw = hw; t->hh = hh;
    return 1;
}

/* Snapshot of a target for a draw that samples its own render target. */
static ID3D11Texture2D          *s_selfcp_tex;
static ID3D11ShaderResourceView *s_selfcp_srv;
static uint32_t                  s_selfcp_w, s_selfcp_h;

static ID3D11ShaderResourceView *self_copy(Target *t)
{
    if (!s_selfcp_tex || s_selfcp_w != t->hw || s_selfcp_h != t->hh) {   /* same size: UVs line up */
        D3D11_TEXTURE2D_DESC td;
        if (s_selfcp_srv) { ID3D11ShaderResourceView_Release(s_selfcp_srv); s_selfcp_srv = NULL; }
        if (s_selfcp_tex) { ID3D11Texture2D_Release(s_selfcp_tex); s_selfcp_tex = NULL; }
        memset(&td, 0, sizeof td);
        td.Width = t->hw; td.Height = t->hh;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &s_selfcp_tex))) return NULL;
        ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)s_selfcp_tex, NULL, &s_selfcp_srv);
        s_selfcp_w = t->hw; s_selfcp_h = t->hh;
    }
    {
        D3D11_BOX box;
        box.left = 0; box.top = 0; box.front = 0;
        box.right = t->hw; box.bottom = t->hh; box.back = 1;
        ID3D11DeviceContext_CopySubresourceRegion(s_ctx, (ID3D11Resource *)s_selfcp_tex, 0, 0, 0, 0,
                                                  (ID3D11Resource *)t->tex, 0, &box);
    }
    return s_selfcp_srv;
}

/* One target per guest colour address. Its size only grows: the surface
 * size the executor reports is the clip rectangle, which a title narrows to
 * draw a panel or a sprite, and recreating the target there wiped everything
 * drawn before it (black menus). Growing copies the old pixels across. */
static Target *target_get(const Nv2aSurface *s)
{
    Target *t = target_find(s->color_va);
    uint32_t want_w = s->clip_x + s->width, want_h = s->clip_y + s->height;
    int i, victim = 0;

    if (want_w > 4096) want_w = 4096;
    if (want_h > 4096) want_h = 4096;
    if (t && want_w <= t->w && want_h <= t->h) {
        t->last_used = s_frame;
        return t;
    }
    if (t) {                                       /* grow, keeping the contents */
        Target old = *t;
        uint32_t nw = want_w > t->w ? want_w : t->w;
        uint32_t nh = want_h > t->h ? want_h : t->h;
        D3D11_BOX box;

        if (t == s_bound) { ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 0, NULL, NULL); s_bound = NULL; }
        memset(t, 0, sizeof *t);
        t->color_va = old.color_va;
        t->gpu_frame = old.gpu_frame; t->cpu_frame = old.cpu_frame;
        t->guest_hash = old.guest_hash; t->hash_frame = old.hash_frame; t->hash_init = old.hash_init;
        if (!target_alloc(t, nw, nh)) { target_free(&old); memset(t, 0, sizeof *t); return NULL; }
        box.left = 0; box.top = 0; box.front = 0;
        box.right = old.hw < t->hw ? old.hw : t->hw; box.bottom = old.hh < t->hh ? old.hh : t->hh; box.back = 1;
        ID3D11DeviceContext_CopySubresourceRegion(s_ctx, (ID3D11Resource *)t->tex, 0, 0, 0, 0,
                                                  (ID3D11Resource *)old.tex, 0, &box);
        target_free(&old);
        t->last_used = s_frame;
        s_st_regrow++;
        return t;
    }
    for (i = 0; i < MAX_TARGETS; i++) {
        if (!s_targets[i].tex) { victim = i; break; }
        if (s_targets[i].last_used < s_targets[victim].last_used) victim = i;
    }
    t = &s_targets[victim];
    if (t == s_bound) { ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 0, NULL, NULL); s_bound = NULL; }
    if (t == s_present) s_present = NULL;
    if (t == s_last_onscreen) s_last_onscreen = NULL;
    target_free(t);
    if (!target_alloc(t, want_w, want_h)) { memset(t, 0, sizeof *t); return NULL; }
    t->color_va = s->color_va;
    t->last_used = s_frame;
    return t;
}

static void bind_target(Target *t)
{
    D3D11_VIEWPORT vp;
    if (s_bound == t) return;
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &t->rtv, t->dsv);
    memset(&vp, 0, sizeof vp);
    vp.Width = (float)t->hw; vp.Height = (float)t->hh; vp.MaxDepth = 1.0f;
    ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
    s_bound = t;
}

/* The main frame buffer: the most recently used target at least 512 wide
 * (smaller ones are shadow maps, reflections and the like). */
/* Off-screen surfaces are never shown. The rule was "the last 640x480
 * surface drawn", but in races the game also renders a 640x480 off-screen
 * surface (0x822E0000) and samples it back as a texture once a frame for an
 * effect. When it happened to be drawn last before a flip, it was presented:
 * the occasional black or half-black frame. A surface the game has ever
 * sampled as a texture is off-screen; the two flip buffers never are.
 * (PCRTC_START can't tell them apart here: XDK D3D never writes it after
 * AvSetDisplayMode.) */
static void note_present_candidate(Target *t, const Nv2aSurface *s)
{
    if (t->w / (s->aa_sx ? s->aa_sx : 1) < 512) return;
    if (t->sampled) {
        static uint32_t told[8]; static int nt;
        int i, seen = 0;
        for (i = 0; i < nt; i++) if (told[i] == t->color_va) seen = 1;
        if (!seen && nt < 8) {
            told[nt++] = t->color_va;
            fprintf(stderr, "[D3D11] not presenting 0x%08X: sampled as a texture (off-screen surface)\n",
                    t->color_va);
        }
        return;
    }
    s_present = t;
    s_last_onscreen = t;
}

/* ---- Depth scale ------------------------------------------------------- */

/* Window z arrives as the title produced it: 0..65535 for a 16-bit depth
 * buffer, 0..16777215 for 24-bit. One scale for the whole run, never per
 * draw (nv2a_backend.h: rescaling per draw breaks layered depth ranges). */
static float s_zscale = 65535.0f;

/* Which projection made a draw the game projected itself, by its vertices'
 * depth (am_d3d11_depth_note): 2 wide, 1 4:3, 0 not told (no perspective
 * vertex, or one no projection fits). Only projections built in the last
 * few frames count: a race's wide camera is not the menus'. A vertex both
 * kinds fit is wide: the scene's camera is noted both before Hor+ widens it
 * and after, the gauge's only 4:3. Every vertex must say the same. */
static int depth_kind(const Nv2aBatch *b)
{
    int i, j, seen = 0, kinds = 0;
    for (i = 0; i < b->count; i++) {
        const Nv2aVertex *v = &b->vertices[i];
        int fit = 0;
        if (!(v->rhw > 0.0f) || fabsf(v->rhw - 1.0f) <= 1e-4f) continue;
        for (j = 0; j < PROJ_NOTES; j++) {
            LONG k = s_dnote_kind[j];
            float want;
            if (!k || (LONG)(s_flips - s_dnote_flip[j]) > 4) continue;
            want = s_zscale * s_dnote_q[j] * (1.0f - s_dnote_n[j] * v->rhw);
            if (fabsf(v->z - want) <= s_zscale * 1e-3f) fit |= 1 << k;
        }
        if (!fit) return 0;
        kinds |= fit & 4 ? 4 : 2;
        seen = 1;
    }
    return !seen || kinds == 6 ? 0 : kinds == 4 ? 2 : 1;
}

static void note_depth_range(const Nv2aRenderState *rs)
{
    if (rs->depth_max > 70000.0f)
        s_zscale = 16777215.0f;
}

/* ---- Textures ----------------------------------------------------------- */

/* Hor+ on the title screen. Its backdrop is 256x256 tiles with the logo
 * painted in, so it can't be stretched; but its stripes are horizontal, so
 * the outer column of each tile that meets the 4:3 picture's left or right
 * edge, drawn out to the screen's edge, continues them exactly (be_draw).
 * These are the tiles (their exact texture hashes, as the pack names them):
 * the title and its "U.S.-tuned" form. */
static int title_tile(uint64_t h)
{
    static const uint64_t tiles[] = {
        0x72629ec99534f40aull, 0xa470df8068e6de1cull, 0x2c15dffbbedb1593ull, 0xcb8435f4780cd752ull,
        0x0e78fed661b01152ull, 0xa024c0aa41d09ac4ull, 0xc8fe995a5e0e0678ull, 0x1d6dd16cbec0def0ull,
        0x875c15c919567e0dull };
    size_t i;
    for (i = 0; i < sizeof tiles / sizeof tiles[0]; i++)
        if (tiles[i] == h) return 1;
    return 0;
}
static int s_tex_title;           /* the texture tex_get just returned is a title tile */
static uint64_t s_tex_hash;       /* ... its exact hash */
static int s_tex_text;            /* ... is a glyph sheet: a 256x256 P8 texture the game keeps rewriting */

/* The game builds its menu, help and pause text from glyph sheets it fills at
 * run time with 16-pixel letters, so drawn large they were blurred and grey.
 * A sheet (glyph_sheet) is uploaded at 4x (Scale2x twice) and the pixel
 * shader's TS tightens its letters' edges; AM_TEXT_SHARP=0 leaves them as
 * they were. */
static int text_sharp(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("AM_TEXT_SHARP"); on = !(e && e[0] == '0'); }
    return on;
}

static void prompt_unbind(void) { s_bound = NULL; }

typedef struct {
    int      used;
    uint32_t offset, w, h, pitch, color, palette;
    uint32_t hash, checked_frame, last_used;
    int      dynamic;       /* changed after creation: re-checked on every draw */
    uint32_t hash_full;     /* whole-texture hash (textures <= 256 KB) */
    int      hash_full_valid;
    uint32_t part[8], changed_frame;  /* AM_TEX_SETTLE: the sparse sample in eighths; the last change seen */
    uint8_t  part_valid;
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;    /* NULL if the format could not be decoded */
    int      pack_ver;                /* am_texpack_version when it was looked up */
    int      pack;                    /* am_texpack request, -1: no replacement, -2: pack_srv made here */
    ID3D11ShaderResourceView *pack_srv;   /* the replacement, once loaded */
    int      title_edge;              /* a title-screen backdrop tile (title_tile) */
    int      text_sheet;              /* a glyph sheet (glyph_sheet) */
    uint64_t exact_hash;              /* the pack's exact hash (0: not taken) */
    int      prompts;                 /* a picture with button symbols (am_prompts_atlas) */
    int      prompt_ver;              /* prompt_srv has these symbols (am_prompts_version) */
    ID3D11ShaderResourceView *prompt_srv, *prompt_of;   /* a copy with the player's own; what it was made from */
} TexEntry;

#define MAX_TEX 512
static TexEntry s_tex[MAX_TEX];
static uint32_t *s_decode_buf;
static size_t    s_decode_cap;

static int guest_readable(uint32_t va, uint32_t len)
{
    uint64_t end = (uint64_t)va + len;
    if (va >= 0x10000u && end <= 0x04000000u) return 1;
    if (va >= 0x80000000u && end <= 0x84000000u) return 1;
    return 0;
}

/* Bytes per texel for NV097 colour formats (DXT handled separately); 4 for
 * codes not listed, which can only over-hash a little memory past the end. */
static uint32_t nv_format_bpp(uint32_t f)
{
    switch (f) {
    case 0x00: case 0x01: case 0x0B: case 0x13: case 0x19: case 0x1B: case 0x1F:
        return 1;                                     /* Y8, AY8, P8, A8 (+LU) */
    case 0x02: case 0x03: case 0x04: case 0x05: case 0x10: case 0x11: case 0x1A:
    case 0x1C: case 0x1D: case 0x20: case 0x24: case 0x25: case 0x27: case 0x28:
    case 0x29: case 0x30: case 0x31:
        return 2;                                     /* 16-bit colour/YUV/A8Y8 */
    default:
        return 4;
    }
}

/* NV097 linear colour formats (as d3d8_format_is_swizzled lists them). */
static int nv_format_linear(uint32_t f)
{
    return (f >= 0x10 && f <= 0x18) || (f >= 0x1B && f <= 0x20) ||
           (f >= 0x2E && f <= 0x31) || (f >= 0x35 && f <= 0x37) ||
           (f >= 0x3D && f <= 0x41);
}

/* Bytes the texture occupies in guest memory (level 0). */
static uint32_t tex_bytes(const Nv2aTexture *t)
{
    uint32_t blk = 0;
    if (t->color == 0x0C) blk = 8;
    else if (t->color == 0x0E || t->color == 0x0F) blk = 16;
    if (blk) return ((t->width + 3) / 4) * ((t->height + 3) / 4) * blk;
    /* Only linear (LIN_) formats use the pitch. A swizzled texture can
     * arrive with a stale pitch from an earlier linear one: the glyph sheet
     * (P8 128x128, 16 KB) came through as 2560 x 128 = 320 KB, so it was
     * treated as big, never hashed whole, and its sparse samples landed
     * mostly outside it -- new letters stayed blank. */
    if (t->pitch && nv_format_linear(t->color)) return t->pitch * t->height;
    return t->width * t->height * nv_format_bpp(t->color);
}

/* Change detection, once per frame per texture. Textures up to 256 KB are
 * hashed whole: the menu description text is written into its texture by the
 * CPU a glyph at a time, and a sparse sample (256 bytes + 64 dwords, the
 * first version) missed most of the glyphs written after the first upload --
 * those letters never appeared. Bigger textures (track, car) rarely change
 * after loading and keep a sparse sample of 1,024 points. */
#define TEX_FULL_HASH_MAX (256u * 1024u)
/* On phones and tablets (AM_TEX_SETTLE) these reads were a third of the GPU
 * thread and much of the memory traffic of a race, so there:
 *  - a texture that changed once is hashed whole every frame only until it
 *    has stood still for SETTLE_FRAMES; most "changed" because another
 *    course or car was loaded over an old one. Text sheets and small
 *    textures, which do change a little at a time, stay as they were.
 *  - the sparse sample of a texture over 32 KB is taken an eighth at a time:
 *    128 points over its whole length each frame, another 128 the next. A
 *    texture replaced by another shows at once; a small change within eight
 *    frames, or at the periodic whole hash. */
#if defined(__ANDROID__)
#define AM_TEX_SETTLE 1
#else
#define AM_TEX_SETTLE 0
#endif
#define SETTLE_FRAMES 120
#define SETTLE_MIN (32u * 1024u)

/* The sparse sample's eighth `ph`. */
static uint32_t tex_hash_part(const Nv2aTexture *t, uint32_t ph)
{
    uint32_t len = tex_bytes(t), i, step = (len / 128) & ~63u;
    uint64_t h = 1469598103934665603ull;
    const uint8_t *base;
    if (!guest_readable(t->offset, len)) return 0;
    base = (const uint8_t *)xbox_GetMemoryOffset() + t->offset + (size_t)ph * ((step / 8) & ~7u);
    for (i = 0; i < 128; i++) { h ^= *(const uint64_t *)(base + (size_t)i * step); h *= 1099511628211ull; }
    if (t->palette && guest_readable(t->palette, 1024)) {
        const uint64_t *pal = (const uint64_t *)((const uint8_t *)xbox_GetMemoryOffset() + t->palette);
        for (i = 0; i < 128; i++) { h ^= pal[i]; h *= 1099511628211ull; }
    }
    return (uint32_t)(h ^ (h >> 32)) ^ len;
}

#if defined(__aarch64__) && defined(__linux__)
/* A whole texture's sum with the processor's CRC instruction: several times the bytes for the work on a small core.
 * Four side by side, so that none waits for the last. Only compared within one run. */
#include <sys/auxv.h>
#include <arm_acle.h>
static int s_has_crc = -1;
__attribute__((target("crc"))) static uint64_t crc_sum(const uint64_t *q, uint32_t n)
{
    uint32_t a = 0x243F6A88u, b = 0x85A308D3u, c = 0x13198A2Eu, d = 0x03707344u, i;
    uint64_t h;
    for (i = 0; i + 4 <= n; i += 4) {
        a = __crc32cd(a, q[i]);     b = __crc32cd(b, q[i + 1]);
        c = __crc32cd(c, q[i + 2]); d = __crc32cd(d, q[i + 3]);
    }
    for (; i < n; i++) a = __crc32cd(a, q[i]);
    h = ((uint64_t)a << 32 | b) * 1099511628211ull; h ^= h >> 29;
    h = (h ^ ((uint64_t)c << 32 | d)) * 1099511628211ull;
    return h ^ h >> 29;
}
#endif

static uint32_t tex_hash(const Nv2aTexture *t, int full)
{
    uint32_t len = tex_bytes(t), i;
    uint64_t h = 1469598103934665603ull;
    const uint8_t *base;

    if (len < 8) len = 8;
    if (!guest_readable(t->offset, len)) return 0;
    base = (const uint8_t *)xbox_GetMemoryOffset() + t->offset;
    if (full == 2 || (full && len <= TEX_FULL_HASH_MAX)) {   /* 2: whole, any size */
        const uint64_t *q = (const uint64_t *)base;
        uint32_t n = len / 8;
#if defined(__aarch64__) && defined(__linux__)
        if (s_has_crc < 0) s_has_crc = (getauxval(AT_HWCAP) >> 7 & 1) != 0;      /* HWCAP_CRC32 */
        if (s_has_crc) { h = crc_sum(q, n); goto summed; }
#endif
        /* four sums side by side: one alone waits for each multiply */
        uint64_t h1 = h + 1, h2 = h + 2, h3 = h + 3;
        for (i = 0; i + 4 <= n; i += 4) {
            h  = (h  ^ q[i])     * 1099511628211ull;
            h1 = (h1 ^ q[i + 1]) * 1099511628211ull;
            h2 = (h2 ^ q[i + 2]) * 1099511628211ull;
            h3 = (h3 ^ q[i + 3]) * 1099511628211ull;
        }
        for (; i < n; i++) { h ^= q[i]; h *= 1099511628211ull; }
        h = (h ^ (h1 ^ h1 >> 29)) * 1099511628211ull;
        h = (h ^ (h2 ^ h2 >> 29)) * 1099511628211ull;
        h = (h ^ (h3 ^ h3 >> 29)) * 1099511628211ull;
    } else {
        uint32_t step = (len / 1024) & ~7u;
        for (i = 0; i < 1024; i++) { h ^= *(const uint64_t *)(base + (size_t)i * step); h *= 1099511628211ull; }
    }
#if defined(__aarch64__) && defined(__linux__)
summed:
#endif
    if (t->palette && guest_readable(t->palette, 1024)) {
        const uint64_t *pal = (const uint64_t *)((const uint8_t *)xbox_GetMemoryOffset() + t->palette);
        for (i = 0; i < 128; i++) { h ^= pal[i]; h *= 1099511628211ull; }
    }
    return (uint32_t)(h ^ (h >> 32)) ^ len;
}

static void tex_release(TexEntry *e)
{
    if (e->srv) { ID3D11ShaderResourceView_Release(e->srv); e->srv = NULL; }
    if (e->tex) { ID3D11Texture2D_Release(e->tex); e->tex = NULL; }
    if (e->pack_srv) { ID3D11ShaderResourceView_Release(e->pack_srv); e->pack_srv = NULL; }
    if (e->prompt_srv) { ID3D11ShaderResourceView_Release(e->prompt_srv); e->prompt_srv = NULL; }
    e->prompt_of = NULL; e->prompts = 0;
    e->pack = -1;
}

/* A picture with the button symbols of what the player holds (am_prompts.c) in place of the Xbox controller's: src,
 * the game's or the hi-res pack's, copied at 4x on the GPU, then the symbols written over their places. Made in the
 * middle of a draw's setup (tex_get), which binds everything again after. */
static void prompt_put(void *ctx, int x, int y, int w, int h, const uint32_t *px)
{
    D3D11_BOX b;
    b.left = (UINT)x; b.top = (UINT)y; b.front = 0;
    b.right = (UINT)(x + w); b.bottom = (UINT)(y + h); b.back = 1;
    ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)ctx, 0, &b, px, (UINT)w * 4, 0);
}

static ID3D11ShaderResourceView *prompt_srv(TexEntry *e, ID3D11ShaderResourceView *src)
{
    static ID3D11PixelShader *copy;
    static int failed;
    D3D11_TEXTURE2D_DESC td;
    D3D11_VIEWPORT vp;
    ID3D11Texture2D *tex = NULL;
    ID3D11ShaderResourceView *srv = NULL, *none = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    int ver = am_prompts_version();
    if (!ver || !src || failed) return src;
    if (e->prompt_srv && e->prompt_ver == ver && e->prompt_of == src) return e->prompt_srv;
    if (!copy) {
        ID3DBlob *b = compile("copy_ps", "ps_5_0");
        if (b) {
            ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &copy);
            ID3D10Blob_Release(b);
        }
        if (!copy) { failed = 1; return src; }
    }
    memset(&td, 0, sizeof td);
    td.Width = e->w * AM_PROMPT_SCALE; td.Height = e->h * AM_PROMPT_SCALE;
    td.MipLevels = 0; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (FAILED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &tex))) return src;
    if (FAILED(ID3D11Device_CreateRenderTargetView(s_dev, (ID3D11Resource *)tex, NULL, &rtv)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)tex, NULL, &srv))) {
        if (rtv) ID3D11RenderTargetView_Release(rtv);
        ID3D11Texture2D_Release(tex);
        return src;
    }
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &rtv, NULL);
    prompt_unbind();
    memset(&vp, 0, sizeof vp);
    vp.Width = (float)td.Width; vp.Height = (float)td.Height; vp.MaxDepth = 1.0f;
    ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(s_ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(s_ctx, s_blit_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(s_ctx, copy, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &src);
    ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 1, &s_blit_sampler);
    ID3D11DeviceContext_RSSetState(s_ctx, s_rs);
    ID3D11DeviceContext_OMSetBlendState(s_ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, NULL, 0);
    ID3D11DeviceContext_Draw(s_ctx, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &none);
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 0, NULL, NULL);
    e->prompt_ver = am_prompts_each(e->prompts, prompt_put, tex);
    ID3D11DeviceContext_GenerateMips(s_ctx, srv);
    ID3D11RenderTargetView_Release(rtv);
    ID3D11Texture2D_Release(tex);
    if (e->prompt_srv) ID3D11ShaderResourceView_Release(e->prompt_srv);
    e->prompt_srv = srv;
    e->prompt_of = src;
    return srv;
}

/* What a draw samples: the hi-res replacement once it has loaded (and the
 * pack is on), else the game's own texture. */
static ID3D11ShaderResourceView *tex_srv_plain(TexEntry *e)
{
    if (e->pack == -2 && e->pack_srv) return e->pack_srv;   /* the player's song names (am_music_title.c) */
    if (e->pack >= 0 && am_texpack_active()) {
        if (!e->pack_srv) e->pack_srv = am_texpack_srv(e->pack);
        if (e->pack_srv) return e->pack_srv;
    }
    return e->srv;
}

static ID3D11ShaderResourceView *tex_srv(TexEntry *e)
{
    ID3D11ShaderResourceView *srv = tex_srv_plain(e);
    return e->prompts ? prompt_srv(e, srv) : srv;
}

/* The select BGM screen's name sheet with the player's song names drawn in (am_music.c): made here from the
 * game's own sheet, larger, with a full mip chain; drawn instead of the game's, the hi-res pack's too. */
static void music_titles(TexEntry *e, uint64_t h, uint64_t hi, uint32_t w, uint32_t hh)
{
    D3D11_TEXTURE2D_DESC td;
    ID3D11Texture2D *tex = NULL;
    ID3D11ShaderResourceView *srv = NULL;
    int scale = 1;
    uint32_t *sheet = am_music_title_sheet(h, hi, s_decode_buf, w, hh, &scale);
    if (!sheet) return;
    memset(&td, 0, sizeof td);
    td.Width = w * scale; td.Height = hh * scale;
    td.MipLevels = 0; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &tex))) {
        ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)tex, 0, NULL, sheet, td.Width * 4, 0);
        if (SUCCEEDED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)tex, NULL, &srv)))
            ID3D11DeviceContext_GenerateMips(s_ctx, srv);
        ID3D11Texture2D_Release(tex);
    }
    free(sheet);
    if (!srv) return;
    if (e->pack_srv) ID3D11ShaderResourceView_Release(e->pack_srv);
    e->pack_srv = srv;
    e->pack = -2;
}

/* Fast whole-texture decode for the formats this game uses: P8 swizzled
 * (0x0B, nearly every texture) and 32-bit ARGB, linear (0x12) or swizzled
 * (0x06/0x07). The generic path decodes through the executor's per-texel
 * sampler -- a function call, a format switch and a Morton deposit per
 * texel, 1-4 ms per texture -- and the pre-race camera pan, where ~100 new
 * textures appear within a few seconds, dropped to ~40 fps on it. This walks
 * the swizzle with the masked-increment trick (as xbox_unswizzle_rect does)
 * and returns the same values the sampler would. 0: not handled here. */
static int is_pow2(uint32_t v) { return v && !(v & (v - 1)); }

static void swz_masks(uint32_t w, uint32_t h, uint32_t *mx, uint32_t *my)
{
    uint32_t x = 0, y = 0, bit = 1, mb = 1;
    while (bit < w || bit < h) {
        if (bit < w) { x |= mb; mb <<= 1; }
        if (bit < h) { y |= mb; mb <<= 1; }
        bit <<= 1;
    }
    *mx = x; *my = y;
}

static int fast_decode(const Nv2aTexture *t, uint32_t *out)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    uint32_t w = t->width, h = t->height, x, y, mx, my, oy = 0;

    switch (t->color) {
    case 0x0B: {                                     /* SZ_I8_A8R8G8B8 */
        const uint8_t *src;
        const uint32_t *pal;
        if (!is_pow2(w) || !is_pow2(h) || !t->palette) return 0;
        if (!guest_readable(t->offset, w * h) || !guest_readable(t->palette, 1024)) return 0;
        src = mem + t->offset;
        pal = (const uint32_t *)(mem + t->palette);
        swz_masks(w, h, &mx, &my);
        for (y = 0; y < h; y++) {
            uint32_t ox = 0, *row = out + (size_t)y * w;
            for (x = 0; x < w; x++) {
                row[x] = pal[src[oy + ox]];
                ox = (ox - mx) & mx;
            }
            oy = (oy - my) & my;
        }
        return 1;
    }
    case 0x06: case 0x07: {                          /* SZ_A8R8G8B8 / SZ_X8R8G8B8 */
        const uint32_t *src;
        uint32_t or_mask = t->color == 0x07 ? 0xFF000000u : 0;
        if (!is_pow2(w) || !is_pow2(h)) return 0;
        if (!guest_readable(t->offset, w * h * 4)) return 0;
        src = (const uint32_t *)(mem + t->offset);
        swz_masks(w, h, &mx, &my);
        for (y = 0; y < h; y++) {
            uint32_t ox = 0, *row = out + (size_t)y * w;
            for (x = 0; x < w; x++) {
                row[x] = src[oy + ox] | or_mask;
                ox = (ox - mx) & mx;
            }
            oy = (oy - my) & my;
        }
        return 1;
    }
    case 0x12: case 0x1E: {                          /* LIN_A8R8G8B8 / LIN_X8R8G8B8 */
        uint32_t or_mask = t->color == 0x1E ? 0xFF000000u : 0;
        if (!t->pitch || t->pitch < w * 4) return 0;
        if (!guest_readable(t->offset, t->pitch * h)) return 0;
        for (y = 0; y < h; y++) {
            const uint32_t *src = (const uint32_t *)(mem + t->offset + (size_t)y * t->pitch);
            uint32_t *row = out + (size_t)y * w;
            if (!or_mask) memcpy(row, src, (size_t)w * 4);
            else for (x = 0; x < w; x++) row[x] = src[x] | or_mask;
        }
        return 1;
    }
    }
    return 0;
}

/* A glyph sheet (s_tex_text): 256x256 P8 like much of the 2D art, but its
 * letters are a few colours (fill, outline, shade) on clear black, and most
 * of it is clear. Art has many colours. */
static int glyph_sheet(const uint32_t *px, size_t n)
{
    uint32_t cols[9];
    size_t i, clear = 0;
    int nc = 0, k;
    for (i = 0; i < n; i++) {
        uint32_t c = px[i];
        if (!(c >> 24)) { if (c) return 0; clear++; continue; }
        for (k = 0; k < nc && cols[k] != c; k++) ;
        if (k == nc) { if (nc == 9) return 0; cols[nc++] = c; }
    }
    return clear * 2 > n && nc > 0;
}

/* Scale2x (EPX): twice the size, a pixel's corners taking a neighbour's
 * colour where two neighbours agree, so few-colour letters keep hard edges
 * and their diagonals round off instead of stair-stepping. */
static void scale2x(const uint32_t *src, uint32_t *dst, int w, int h)
{
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            uint32_t E = src[y * w + x];
            uint32_t B = y > 0 ? src[(y - 1) * w + x] : E, H = y < h - 1 ? src[(y + 1) * w + x] : E;
            uint32_t D = x > 0 ? src[y * w + x - 1] : E, F = x < w - 1 ? src[y * w + x + 1] : E;
            uint32_t *o = dst + (size_t)(2 * y) * (2 * w) + 2 * x;
            if (B != H && D != F) {
                o[0]         = D == B ? D : E;
                o[1]         = B == F ? F : E;
                o[2 * w]     = D == H ? D : E;
                o[2 * w + 1] = H == F ? F : E;
            } else
                o[0] = o[1] = o[2 * w] = o[2 * w + 1] = E;
        }
}

static void tex_upload_impl(TexEntry *e, const Nv2aTexture *t);
static void tex_upload(TexEntry *e, const Nv2aTexture *t)
{
    LARGE_INTEGER a, b, f;
    double ms;
    QueryPerformanceCounter(&a);
    tex_upload_impl(e, t);
    QueryPerformanceCounter(&b);
    QueryPerformanceFrequency(&f);
    ms = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart;
    s_st_uploads++;
    s_st_upload_ms += ms;
    if (ms > s_st_upload_max_ms) s_st_upload_max_ms = ms;
}
static void tex_upload_impl(TexEntry *e, const Nv2aTexture *t)
{
    D3D11_TEXTURE2D_DESC td;
    D3D11_SUBRESOURCE_DATA sd;
    size_t need = (size_t)t->width * t->height;

    tex_release(e);
    e->pack_ver = am_texpack_version();
    if (need > s_decode_cap) {
        free(s_decode_buf);
        s_decode_buf = (uint32_t *)malloc(need * 4);
        s_decode_cap = s_decode_buf ? need : 0;
        if (!s_decode_buf) return;
    }
    if (!fast_decode(t, s_decode_buf) && !nv2a_backend_decode_texture(t, s_decode_buf)) {
        /* Once per format code: what the back end cannot show. */
        static uint32_t told[64]; static int ntold;
        int k, seen = 0;
        for (k = 0; k < ntold; k++) if (told[k] == t->color) seen = 1;
        if (!seen && ntold < 64) {
            told[ntold++] = t->color;
            fprintf(stderr, "[D3D11] texture decode failed: format 0x%02X %ux%u"
                    " pitch %u offset 0x%08X palette 0x%08X\n", t->color,
                    t->width, t->height, t->pitch, t->offset, t->palette);
        }
        return;
    }

    e->text_sheet = t->width == 256 && t->height == 256 && t->color == 0x0B &&
                    glyph_sheet(s_decode_buf, need);

    /* The texture's pack hashes: exact (texels + palette) and, for a
     * palettised one, image-only (texels). AM_TEX_DUMP saves a new texture
     * once (not one the game keeps rewriting: glyph sheets, CPU-fed frames);
     * a hi-res pack (am_texpack.c) starts loading its replacement. */
    if ((am_texdump_on() || am_texpack_installed() || s_hp_k < 0.999f || am_music_named() ||
         (t->width == t->height && (t->width == 256 || t->width == 128) && t->color == 0x0B))   /* the menus' atlases: the network labels, the button symbols */
        && !s_tex_force_full) {
        uint32_t len = tex_bytes(t);
        int pal = t->color == 0x0B && t->palette && guest_readable(t->palette, 1024);
        if (guest_readable(t->offset, len)) {
            const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
            uint64_t h = am_texdump_hash(mem + t->offset, len, pal ? mem + t->palette : NULL);
            uint64_t hi = pal ? am_texdump_hash(mem + t->offset, len, NULL) : 0;
            if (am_texdump_on() && !e->dynamic)
                am_texdump_add(h, hi, s_decode_buf, t->width, t->height, t->color, t->levels, s_frame);
            if (am_texpack_installed())
                e->pack = am_texpack_request(h, hi, t->width, t->height, pal ? mem + t->palette : NULL);
            e->title_edge = title_tile(h);
            e->exact_hash = h;
            e->prompts = am_prompts_atlas(h);
            if (am_music_named() && t->color == 0x0B)
                music_titles(e, h, hi, t->width, t->height);
        }
    }

    memset(&td, 0, sizeof td);
    td.Width = t->width; td.Height = t->height;
    td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;   /* 0xAARRGGBB little-endian */
    td.SampleDesc.Count = 1;
    /* AM_MIPMAPS: a texture the game gave mip levels (so it is meant to be
     * minified: road, walls, scenery) gets a full chain made on the GPU from
     * level 0, which is what the mip filter and AM_ANISO need. Single-level
     * textures (2D art, the HUD, fonts) stay exactly as they were. */
    if (s_mips && t->levels > 1 && t->width >= 8 && t->height >= 8) {
        td.MipLevels = 0;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &e->tex))) {
            ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)e->tex, 0, NULL,
                                                  s_decode_buf, t->width * 4, 0);
            if (SUCCEEDED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)e->tex,
                                                                NULL, &e->srv)))
                ID3D11DeviceContext_GenerateMips(s_ctx, e->srv);
            return;
        }
        td.MipLevels = 1; td.MiscFlags = 0;   /* fall back to one level */
    }
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    sd.pSysMem = s_decode_buf;
    sd.SysMemPitch = t->width * 4;
    sd.SysMemSlicePitch = 0;
    if (e->text_sheet && text_sharp()) {       /* a glyph sheet: its letters at 4x (Scale2x twice) */
        static uint32_t s2[512 * 512], s4[1024 * 1024];
        scale2x(s_decode_buf, s2, 256, 256);
        scale2x(s2, s4, 512, 512);
        td.Width = td.Height = 1024;
        sd.pSysMem = s4;
        sd.SysMemPitch = 1024 * 4;
    }
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, &sd, &e->tex)))
        ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)e->tex, NULL, &e->srv);
}

static ID3D11ShaderResourceView *tex_get(const Nv2aTexture *t)
{
    static uint16_t s_tex_hint[1024];
    uint16_t *hint;
    TexEntry *e = NULL;
    int i, free_slot = -1, lru = 0;

    s_tex_title = 0;
    s_tex_text = 0;
    s_tex_hash = 0;

    if (!t->width || !t->height || t->width > 4096 || t->height > 4096)
        return NULL;
    /* where it was last time, before the whole table */
    hint = &s_tex_hint[((t->offset >> 7) ^ (t->palette >> 6) ^ t->width) & 1023u];
    {
        TexEntry *c = &s_tex[*hint];
        if (c->used && c->offset == t->offset && c->w == t->width && c->h == t->height
            && c->color == t->color && c->pitch == t->pitch && c->palette == t->palette) e = c;
    }
    for (i = 0; !e && i < MAX_TEX; i++) {
        TexEntry *c = &s_tex[i];
        if (!c->used) { if (free_slot < 0) free_slot = i; continue; }
        if (c->offset == t->offset && c->w == t->width && c->h == t->height
            && c->color == t->color && c->pitch == t->pitch
            && c->palette == t->palette) { e = c; break; }
        if (c->last_used < s_tex[lru].last_used || !s_tex[lru].used) lru = i;
    }
    if (e) {
        /* Dynamic textures (the game rewrote them after the first upload --
         * text it renders a string at a time, often several strings through
         * one texture in a frame) are hashed whole on every draw. The rest
         * get a sparse hash once a frame and a whole one every 32 frames,
         * staggered by slot, so a static menu doesn't pay to re-hash every
         * background every frame (menus fell from 60 to 40 fps when it did). */
        int slot = (int)(e - s_tex);
        *hint = (uint16_t)slot;
        /* Text is drawn from a glyph sheet the game fills in as it needs
         * letters. The sheet is bigger than TEX_FULL_HASH_MAX, so it only
         * ever got the sparse check, which steps over a newly drawn letter:
         * the letter stayed blank until the menu was re-entered. Now the
         * periodic check hashes the whole texture whatever its size, and a
         * texture that has changed once (dynamic) is hashed whole every
         * frame -- every draw if it is small. CPU-fed render targets
         * (s_tex_force_full) are checked whole on every draw. */
        int big = tex_bytes(t) > TEX_FULL_HASH_MAX;
        int recheck = s_tex_force_full || (e->dynamic && !big) || e->checked_frame != s_frame;
        if (e->pack_ver != am_texpack_version()) tex_upload(e, t);   /* a hi-res pack has just been installed */
        if (recheck) {
            int full = s_tex_force_full || e->dynamic || ((s_frame + (uint32_t)slot) & 31u) == 0;
            uint32_t h;
            int parts = AM_TEX_SETTLE && tex_bytes(t) > SETTLE_MIN && !e->text_sheet;
            uint32_t ph = (s_frame + (uint32_t)slot) & 7u;
            e->checked_frame = s_frame;
            if (!full && parts) {
                h = tex_hash_part(t, ph);
                if (!(e->part_valid >> ph & 1)) { e->part[ph] = h; e->part_valid |= (uint8_t)(1u << ph); }
                if (h == e->part[ph]) goto same;
                e->part_valid = 0;
            }
            h = tex_hash(t, full ? 2 : 0);
            if (full) {
                if (h == e->hash_full && parts && e->dynamic && s_frame - e->changed_frame > SETTLE_FRAMES)
                    e->dynamic = 0;
                if (h != e->hash_full) {
                    e->changed_frame = s_frame;
                    e->part_valid = 0;
                    if (e->hash_full_valid && !e->dynamic) {
                        static int told;
                        e->dynamic = 1;
                        if (told++ < 40)
                            fprintf(stderr, "[D3D11] dynamic texture 0x%08X %ux%u fmt 0x%02X pitch %u (%u bytes)\n",
                                    t->offset, t->width, t->height, t->color, t->pitch, tex_bytes(t));
                    }
                    e->hash_full = h; e->hash_full_valid = 1;
                    tex_upload(e, t);
                    e->hash = tex_hash(t, 0);
                }
            } else if (h != e->hash || parts) {
                e->changed_frame = s_frame;
                e->hash = h;
                e->dynamic = 1;
                tex_upload(e, t);
                e->hash_full = tex_hash(t, 2); e->hash_full_valid = 1;
            }
        }
same:
        e->last_used = s_frame;
        s_tex_title = e->title_edge;
        s_tex_text = e->text_sheet;
        s_tex_hash = e->exact_hash;
        return tex_srv(e);
    }
    e = &s_tex[free_slot >= 0 ? free_slot : lru];
    if (free_slot < 0) s_st_evicts++;
    tex_release(e);
    memset(e, 0, sizeof *e);
    e->used = 1;
    e->offset = t->offset; e->w = t->width; e->h = t->height;
    e->color = t->color; e->pitch = t->pitch; e->palette = t->palette;
    e->hash = tex_hash(t, 0);
    e->hash_full = tex_hash(t, 2); e->hash_full_valid = 1;
    e->checked_frame = e->last_used = s_frame;
    tex_upload(e, t);
    s_tex_title = e->title_edge;
    s_tex_text = e->text_sheet;
    s_tex_hash = e->exact_hash;
    return tex_srv(e);
}

/* ---- State objects (small caches) --------------------------------------- */

static D3D11_BLEND map_blend(uint32_t f)
{
    switch (f) {
    case 0:      return D3D11_BLEND_ZERO;
    case 1:      return D3D11_BLEND_ONE;
    case 0x300:  return D3D11_BLEND_SRC_COLOR;
    case 0x301:  return D3D11_BLEND_INV_SRC_COLOR;
    case 0x302:  return D3D11_BLEND_SRC_ALPHA;
    case 0x303:  return D3D11_BLEND_INV_SRC_ALPHA;
    case 0x304:  return D3D11_BLEND_DEST_ALPHA;
    case 0x305:  return D3D11_BLEND_INV_DEST_ALPHA;
    case 0x306:  return D3D11_BLEND_DEST_COLOR;
    case 0x307:  return D3D11_BLEND_INV_DEST_COLOR;
    case 0x308:  return D3D11_BLEND_SRC_ALPHA_SAT;
    case 0x8001: case 0x8003: return D3D11_BLEND_BLEND_FACTOR;
    case 0x8002: case 0x8004: return D3D11_BLEND_INV_BLEND_FACTOR;
    default:     return D3D11_BLEND_ONE;
    }
}

static D3D11_BLEND_OP map_blend_op(uint32_t e)
{
    switch (e) {
    case 0x800A: return D3D11_BLEND_OP_SUBTRACT;
    case 0x800B: return D3D11_BLEND_OP_REV_SUBTRACT;
    case 0x8007: return D3D11_BLEND_OP_MIN;
    case 0x8008: return D3D11_BLEND_OP_MAX;
    default:     return D3D11_BLEND_OP_ADD;
    }
}

static D3D11_COMPARISON_FUNC map_cmp(uint32_t f)
{
    if (f >= 0x200 && f <= 0x207)
        return (D3D11_COMPARISON_FUNC)(f - 0x200 + 1);   /* NEVER..ALWAYS line up */
    return D3D11_COMPARISON_ALWAYS;
}

static D3D11_STENCIL_OP map_stencil_op(uint32_t o)
{
    switch (o) {
    case 0:      return D3D11_STENCIL_OP_ZERO;
    case 0x1E01: return D3D11_STENCIL_OP_REPLACE;
    case 0x1E02: return D3D11_STENCIL_OP_INCR_SAT;
    case 0x1E03: return D3D11_STENCIL_OP_DECR_SAT;
    case 0x150A: return D3D11_STENCIL_OP_INVERT;
    case 0x8507: return D3D11_STENCIL_OP_INCR;
    case 0x8508: return D3D11_STENCIL_OP_DECR;
    default:     return D3D11_STENCIL_OP_KEEP;
    }
}

static UINT8 map_color_mask(uint32_t m)
{
    UINT8 r = 0;
    if (m & 0x00010000) r |= D3D11_COLOR_WRITE_ENABLE_RED;
    if (m & 0x00000100) r |= D3D11_COLOR_WRITE_ENABLE_GREEN;
    if (m & 0x00000001) r |= D3D11_COLOR_WRITE_ENABLE_BLUE;
    if (m & 0x01000000) r |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
    return r;
}

typedef struct { uint32_t en, src, dst, eq, mask; ID3D11BlendState *st; } BlendKey;
static BlendKey s_blends[128]; static int s_nblends;

static ID3D11BlendState *blend_state(const Nv2aRenderState *rs)
{
    D3D11_BLEND_DESC bd;
    uint32_t en = rs->blend_enable ? 1 : 0;
    UINT8 mask = map_color_mask(rs->color_mask);
    int i;

    for (i = 0; i < s_nblends; i++) {
        BlendKey *k = &s_blends[i];
        if (k->en == en && k->mask == mask
            && (!en || (k->src == rs->blend_src && k->dst == rs->blend_dst && k->eq == rs->blend_eq)))
            return k->st;
    }
    memset(&bd, 0, sizeof bd);
    bd.RenderTarget[0].BlendEnable = en;
    bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = map_blend(rs->blend_src);
    bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = map_blend(rs->blend_dst);
    /* Colour factors are not valid for the alpha channel in D3D11. */
    {
        D3D11_BLEND *a[2] = { &bd.RenderTarget[0].SrcBlendAlpha, &bd.RenderTarget[0].DestBlendAlpha };
        int j;
        for (j = 0; j < 2; j++) {
            if (*a[j] == D3D11_BLEND_SRC_COLOR) *a[j] = D3D11_BLEND_SRC_ALPHA;
            else if (*a[j] == D3D11_BLEND_INV_SRC_COLOR) *a[j] = D3D11_BLEND_INV_SRC_ALPHA;
            else if (*a[j] == D3D11_BLEND_DEST_COLOR) *a[j] = D3D11_BLEND_DEST_ALPHA;
            else if (*a[j] == D3D11_BLEND_INV_DEST_COLOR) *a[j] = D3D11_BLEND_INV_DEST_ALPHA;
        }
    }
    bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = map_blend_op(rs->blend_eq);
    bd.RenderTarget[0].RenderTargetWriteMask = mask;
    if (s_nblends == 128) { ID3D11BlendState_Release(s_blends[0].st); memmove(s_blends, s_blends + 1, sizeof s_blends[0] * 127); s_nblends--; }
    {
        BlendKey *k = &s_blends[s_nblends];
        k->en = en; k->src = rs->blend_src; k->dst = rs->blend_dst; k->eq = rs->blend_eq; k->mask = mask;
        if (FAILED(ID3D11Device_CreateBlendState(s_dev, &bd, &k->st))) return NULL;
        s_nblends++;
        return k->st;
    }
}

typedef struct {
    uint32_t dt, df, dw, se, sf, srm, swm, sfail, szf, szp;
    ID3D11DepthStencilState *st;
} DepthKey;
static DepthKey s_depths[128]; static int s_ndepths;

static ID3D11DepthStencilState *depth_state(const Nv2aRenderState *rs, int has_depth)
{
    D3D11_DEPTH_STENCIL_DESC dd;
    DepthKey k;
    int i;

    memset(&k, 0, sizeof k);
    k.dt = has_depth && rs->depth_test_enable;
    k.df = rs->depth_func; k.dw = has_depth && rs->depth_write;
    k.se = has_depth && rs->stencil_enable;
    if (k.se) {
        k.sf = rs->stencil_func; k.srm = rs->stencil_func_mask & 0xFF; k.swm = rs->stencil_write_mask & 0xFF;
        k.sfail = rs->stencil_fail; k.szf = rs->stencil_zfail; k.szp = rs->stencil_zpass;
    }
    for (i = 0; i < s_ndepths; i++)
        if (!memcmp(&s_depths[i], &k, offsetof(DepthKey, st)))
            return s_depths[i].st;

    memset(&dd, 0, sizeof dd);
    /* Depth writes on the NV2A happen even with the test off (D3D's ZENABLE
     * off but ZWRITEENABLE on); emulate with an always-pass test. */
    dd.DepthEnable = k.dt || k.dw;
    dd.DepthFunc = k.dt ? map_cmp(k.df) : D3D11_COMPARISON_ALWAYS;
    dd.DepthWriteMask = k.dw ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.StencilEnable = k.se;
    dd.StencilReadMask = (UINT8)k.srm; dd.StencilWriteMask = (UINT8)k.swm;
    dd.FrontFace.StencilFunc = map_cmp(k.sf);
    dd.FrontFace.StencilFailOp = map_stencil_op(k.sfail);
    dd.FrontFace.StencilDepthFailOp = map_stencil_op(k.szf);
    dd.FrontFace.StencilPassOp = map_stencil_op(k.szp);
    dd.BackFace = dd.FrontFace;
    if (s_ndepths == 128) { ID3D11DepthStencilState_Release(s_depths[0].st); memmove(s_depths, s_depths + 1, sizeof s_depths[0] * 127); s_ndepths--; }
    k.st = NULL;
    if (FAILED(ID3D11Device_CreateDepthStencilState(s_dev, &dd, &k.st))) return NULL;
    s_depths[s_ndepths++] = k;
    return k.st;
}

typedef struct { uint32_t u, v, linear; ID3D11SamplerState *st; } SampKey;
static SampKey s_samps[32]; static int s_nsamps;

static D3D11_TEXTURE_ADDRESS_MODE map_addr(uint32_t a)
{
    switch (a) {
    case 1:  return D3D11_TEXTURE_ADDRESS_WRAP;
    case 2:  return D3D11_TEXTURE_ADDRESS_MIRROR;
    case 4:  return D3D11_TEXTURE_ADDRESS_BORDER;
    default: return D3D11_TEXTURE_ADDRESS_CLAMP;
    }
}

static ID3D11SamplerState *sampler(const Nv2aTexture *t)
{
    D3D11_SAMPLER_DESC sd;
    uint32_t linear = ((t->filter >> 24) & 0xFF) != 1;   /* MAG: 1 = nearest */
    int i;

    for (i = 0; i < s_nsamps; i++)
        if (s_samps[i].u == t->addr_u && s_samps[i].v == t->addr_v && s_samps[i].linear == linear)
            return s_samps[i].st;
    if (s_nsamps == 32) return s_blit_sampler;
    memset(&sd, 0, sizeof sd);
    sd.Filter = linear ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (linear && s_aniso >= 2) {             /* AM_ANISO: only where the game filters */
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
        sd.MaxAnisotropy = s_aniso;
    }
    sd.AddressU = map_addr(t->addr_u);
    sd.AddressV = map_addr(t->addr_v);
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    s_samps[s_nsamps].u = t->addr_u; s_samps[s_nsamps].v = t->addr_v; s_samps[s_nsamps].linear = linear;
    if (FAILED(ID3D11Device_CreateSamplerState(s_dev, &sd, &s_samps[s_nsamps].st))) return s_blit_sampler;
    return s_samps[s_nsamps++].st;
}

/* ---- Back-end callbacks -------------------------------------------------- */

static void be_draw(const Nv2aSurface *s, const Nv2aBatch *b);

static void be_clear(const Nv2aSurface *s, const Nv2aRenderState *rs,
                     uint32_t flags, uint32_t argb, uint32_t zstencil)
{
    Target *t;
    int full;
    if (!init() || !s->color_va || !s->width || !s->height) return;
    t = target_get(s);
    if (!t) return;
    note_depth_range(rs);
    full = (s->clear_x1 <= s->clear_x0 || s->clear_y1 <= s->clear_y0)   /* not given */
        || (s->clear_x0 == 0 && s->clear_y0 == 0
            && s->clear_x1 >= t->w && s->clear_y1 >= t->h);
    if (skip_clear(t, full && (flags & 0xF0) == 0xF0)) return;
    note_present_candidate(t, s);
    if (flags & 0xF0) {
        float c[4];
        c[0] = ((argb >> 16) & 0xFF) / 255.0f;
        c[1] = ((argb >> 8) & 0xFF) / 255.0f;
        c[2] = (argb & 0xFF) / 255.0f;
        c[3] = ((argb >> 24) & 0xFF) / 255.0f;
        if (!full && s_ctx1) {
            D3D11_RECT r;
            r.left = hp_host_x(t, (float)s->clear_x0, 1); r.top = hp_host_y(t, (float)s->clear_y0);
            r.right = hp_host_x(t, (float)s->clear_x1, 1); r.bottom = hp_host_y(t, (float)s->clear_y1);
            ID3D11DeviceContext1_ClearView(s_ctx1, (ID3D11View *)t->rtv, c, &r, 1);
        } else
            ID3D11DeviceContext_ClearRenderTargetView(s_ctx, t->rtv, c);
    }
    /* D3D11 has no rect clear for depth/stencil: a partial one is drawn as a
     * quad over the clear rectangle that writes only depth (and stencil),
     * test ALWAYS, colour writes off. Skipping it left stale depth in the
     * menu text box and glyphs failed the depth test (missing letters). */
    if ((flags & 0x3) && t->dsv && !full) {
        Nv2aSurface qs = *s;
        Nv2aRenderState q;
        Nv2aVertex v[6];
        Nv2aBatch qb;
        float depth = s_zscale > 70000.0f ? (float)(zstencil >> 8) / 16777215.0f
                                          : (float)(zstencil & 0xFFFF) / 65535.0f;
        float x0 = (float)s->clear_x0, y0 = (float)s->clear_y0;
        float x1 = (float)s->clear_x1, y1 = (float)s->clear_y1;
        int k;

        memset(&q, 0, sizeof q);
        q.depth_test_enable = 1; q.depth_func = 0x207;      /* GL_ALWAYS */
        q.depth_write = (flags & 0x1) ? 1 : 0;
        q.color_mask = 0;                                    /* no colour */
        q.zeta_va = rs->zeta_va ? rs->zeta_va : 1;
        q.depth_min = rs->depth_min; q.depth_max = rs->depth_max;
        q.blend_src = 1; q.blend_dst = 0; q.blend_eq = 0x8006;
        if (flags & 0x2) {
            q.stencil_enable = 1; q.stencil_func = 0x207; q.stencil_ref = zstencil & 0xFF;
            q.stencil_func_mask = 0xFF; q.stencil_write_mask = 0xFF;
            q.stencil_fail = q.stencil_zfail = q.stencil_zpass = 0x1E01;   /* REPLACE */
        }
        qs.clip_x = s->clear_x0; qs.clip_y = s->clear_y0;
        qs.width = s->clear_x1 - s->clear_x0; qs.height = s->clear_y1 - s->clear_y0;
        memset(v, 0, sizeof v);
        v[0].x = x0; v[0].y = y0; v[1].x = x1; v[1].y = y0; v[2].x = x0; v[2].y = y1;
        v[3].x = x1; v[3].y = y0; v[4].x = x1; v[4].y = y1; v[5].x = x0; v[5].y = y1;
        for (k = 0; k < 6; k++) { v[k].z = depth * s_zscale; v[k].rhw = 1.0f; v[k].fog = 1.0f; }
        qb.vertices = v; qb.count = 6; qb.texture = NULL; qb.state = &q; qb.combiner = NULL; qb.fog_color = 0;
        be_draw(&qs, &qb);
    }
    if ((flags & 0x3) && t->dsv && full) {
        UINT f = 0;
        float depth;
        if (flags & 0x1) f |= D3D11_CLEAR_DEPTH;
        if (flags & 0x2) f |= D3D11_CLEAR_STENCIL;
        depth = s_zscale > 70000.0f ? (float)(zstencil >> 8) / 16777215.0f
                                    : (float)(zstencil & 0xFFFF) / 65535.0f;
        ID3D11DeviceContext_ClearDepthStencilView(s_ctx, t->dsv, f, depth, (UINT8)(zstencil & 0xFF));
    }
}

/* Whether a triangle faces the camera, from projected screen positions
 * (y down) and the game's front-face winding. */
static int facing(const Nv2aVertex *v, const Nv2aRenderState *rs)
{
    float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
    int cw = area > 0.0f;                     /* clockwise on screen */
    return (rs->front_face == 0x900) ? cw : !cw;   /* GL_CW 0x900, GL_CCW 0x901 */
}

/* Front-facing test from projected screen positions (y down). */
static int culled(const Nv2aVertex *v, const Nv2aRenderState *rs)
{
    float area;
    int front;
    if (!rs->cull_enable) return 0;
    area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
    if (area == 0.0f) return 1;
    front = facing(v, rs);
    switch (rs->cull_face) {
    case 0x404: return front;                 /* GL_FRONT */
    case 0x408: return 1;                     /* GL_FRONT_AND_BACK */
    default:    return !front;                /* GL_BACK */
    }
}

/* Everything a draw sets before its vertices: target, texture, combiners,
 * scissor, blend, depth and the constants. Shared by be_draw (vertices the
 * executor transformed) and be_draw_program (the vertex program on the GPU,
 * b->vertices NULL). Returns the target, or NULL to draw nothing. */
/* AM_TEXQ=0: texture coordinate 0's q is ignored again (for comparing). */
static int texq_off(void)
{
    static int off = -1;
    if (off < 0) { const char *e = getenv("AM_TEXQ"); off = e && e[0] == '0'; }
    return off;
}

static Target *draw_setup(const Nv2aSurface *s, const Nv2aBatch *b)
{
    Target *t;
    s_tex_title = 0;
    s_tex_text = 0;
    s_tex_hash = 0;
    const Nv2aRenderState *rs = b->state;
    ID3D11ShaderResourceView *srv = NULL;
    ID3D11SamplerState *samp = s_blit_sampler;
    D3D11_MAPPED_SUBRESOURCE m;
    Consts c;
    float bf[4];
    UINT stride = sizeof(Nv2aVertex), offset = 0;
    uint32_t i;
    int dk = 0;                         /* depth_kind's verdict, when asked */
    int gpu_rt = 0, squeeze = 0;

    t = target_get(s);
    if (!t) return NULL;
    t->gpu_frame = s_frame;
    t->draws_since_flip++;
    note_depth_range(rs);
    note_present_candidate(t, s);

    memset(&c, 0, sizeof c);
    c.rt_w = (float)t->w; c.rt_h = (float)t->h;
    c.zscale = s_zscale;
    c.tex_w = c.tex_h = 1.0f;
    c.hp_pad1 = texq_off() ? 1.0f : 0.0f;   /* AM_TEXQ=0: projected texture coordinates not divided */
    c.alpha_func = rs->alpha_test_enable ? (float)((int)rs->alpha_func - 0x200) : -1.0f;
    if (c.alpha_func < -0.5f || c.alpha_func > 7.5f) c.alpha_func = -1.0f;
    c.alpha_ref = (float)(rs->alpha_ref & 0xFF);

    s_st_draws++;
    if (b->texture) {
        Target *rt = target_find(b->texture->offset);     /* render-to-texture */
        s_st_texreq++;
        if (rt && !rt->sampled) {
            rt->sampled = 1;
            if (s_present == rt) s_present = s_last_onscreen;   /* back to the flip buffer */
        }
        if (rt) {   /* once per surface: what the game samples from a render target */
            static uint32_t seen[32]; static int ns;
            int q, f = 0;
            for (q = 0; q < ns; q++) if (seen[q] == b->texture->offset) f = 1;
            if (!f && ns < 32) {
                seen[ns++] = b->texture->offset;
                fprintf(stderr, "[D3D11] rtt source 0x%08X tex %ux%u fmt 0x%02X pitch %u, target %ux%u%s\n",
                        b->texture->offset, b->texture->width, b->texture->height, b->texture->color,
                        b->texture->pitch, rt->w, rt->h, rt == t ? " (self)" : "");
            }
        }
        if (rt && target_cpu_newer(rt, b->texture)) {
            s_tex_force_full = 1;   /* CPU-fed surface: small edits, check it whole */
            srv = tex_get(b->texture); s_st_rtt_guest++;
            s_tex_force_full = 0;
        }
        /* Hor+: the GPU's own copy of a target is as wide as the frame it
         * came from; a CPU-fed one (above) holds 4:3 guest pixels. */
        else if (rt && rt != t) { srv = rt->srv; s_st_rtt++; gpu_rt = rt->hw != rt->w; }
        else if (rt) {
            /* The draw reads the surface it is drawing into (a menu effect
             * that shrinks the screen into a corner, or feedback). D3D11
             * can't bind one texture as both, so the draw went untextured:
             * a flicker in that corner. Read from a snapshot instead. */
            srv = self_copy(rt);
            s_st_rtt_self++;
            gpu_rt = rt->hw != rt->w;
        }
        else srv = tex_get(b->texture);
        if (srv) s_st_texok++;
        if (srv) {
            c.textured = 1.0f;
            c.hp_pad0 = s_tex_text && text_sharp() ? 1.0f : 0.0f;   /* a glyph sheet: crisp letters (TS) */
            c.tex_w = (float)(b->texture->width ? b->texture->width : 1);
            c.tex_h = (float)(b->texture->height ? b->texture->height : 1);
            samp = sampler(b->texture);
        }
    }

    /* Hor+: squeeze everything drawn into a widened target, except a flat
     * full-width pass that is untextured or reads a wide GPU target (see
     * hp_config). Few vertices only: a full-screen pass is a quad or two. */
    c.hp_k = 1.0f;
    if (t->hw != t->w) {
        squeeze = 1;
        /* A textured quad whose corners all read one texel is a solid fill
         * too (the intro and title fades are drawn so). */
        int solid = !b->texture || gpu_rt;
        if (!solid && b->vertices && b->count <= 24) {
            solid = 1;
            for (i = 1; i < b->count && solid; i++)
                if (b->vertices[i].u != b->vertices[0].u || b->vertices[i].v != b->vertices[0].v) solid = 0;
        }
        if (b->vertices && b->count <= 24 && solid) {
            float lo = b->vertices[0].x, hi = lo;
            float z0 = b->vertices[0].z, w0 = b->vertices[0].rhw;
            int flat = 1;
            for (i = 1; i < b->count; i++) {
                const Nv2aVertex *v = &b->vertices[i];
                if (v->x < lo) lo = v->x;
                if (v->x > hi) hi = v->x;
                if (v->z != z0 || v->rhw != w0) { flat = 0; break; }
            }
            if (flat && lo <= (float)s->clip_x + 1.0f
                     && hi >= (float)(s->clip_x + s->width) - 1.0f
                     && s->clip_x == 0 && s->width >= t->w)
                squeeze = 0;
        }
        if (squeeze) { c.hp_k = s_hp_k; c.hp_cx = t->w * 0.5f; }
    }
    if (s_proj_b == b) {                /* made with a wide projection (draw_proj_k) */
        if (t->hw != t->w) { if (c.hp_k != 1.0f) c.hp_k = 1.0f; }
        else { c.hp_k = 1.0f / s_proj_k; c.hp_cx = t->w * 0.5f; }
    } else if (s_hp_k != 1.0f && b->vertices && b->count && (dk = depth_kind(b)) != 0) {
        if (dk == 2 && (s_frame_wide || s_frame_wide_prev)) {   /* the scene's projection, wide (depth_kind) */
            if (t->hw != t->w) c.hp_k = 1.0f;
            else { c.hp_k = 1.0f / s_hp_k; c.hp_cx = t->w * 0.5f; }
        }
    } else if (s_scene_wide && (s_frame_wide || s_frame_wide_prev) && s_hp_k != 1.0f && b->vertices && b->count) {
        /* Vertices the game projected itself whose depth no recent projection
         * fits (the wheels' faces, the cars' shadows, smoke): perspective ones
         * went through the scene's projection, wide like the draws around
         * them, so they are not squeezed either. The HUD's flat art has rhw exactly 1 on every
         * vertex; a perspective draw has some other (under 1, or over it or
         * negative close to and behind the camera: a car just in front). */
        int persp = 0;
        for (i = 0; i < b->count && !persp; i++)
            if (fabsf(b->vertices[i].rhw - 1.0f) > 1e-4f) persp = 1;
        if (persp) {
            if (t->hw != t->w) c.hp_k = 1.0f;
            else { c.hp_k = 1.0f / s_hp_k; c.hp_cx = t->w * 0.5f; }
        }
    }
    if (s_cap && b->vertices && b->count) {   /* the capture: where this draw lands, and its squeeze */
        float xl = b->vertices[0].x, xh = xl, yl = b->vertices[0].y, yh = yl;
        int lo = 0, hi = 0;
        for (i = 1; i < b->count; i++) {
            const Nv2aVertex *v = &b->vertices[i];
            if (v->x < xl) xl = v->x;
            if (v->x > xh) xh = v->x;
            if (v->y < yl) yl = v->y;
            if (v->y > yh) yh = v->y;
            if (v->rhw < b->vertices[lo].rhw) lo = i;
            if (v->rhw > b->vertices[hi].rhw) hi = i;
        }
        cap_printf("%u CPU hp_k=%.4f depth=%d scene=%d verts=%u %ux%u x=%.1f..%.1f y=%.1f..%.1f rhw=%.9g..%.9g z=%.9g..%.9g tex=%ux%u blend=%d ztest=%d func=%u\n",
                ++s_cap_draw, c.hp_k, dk, s_scene_wide, b->count, s->width, s->height, xl, xh, yl, yh,
                b->vertices[lo].rhw, b->vertices[hi].rhw, b->vertices[lo].z, b->vertices[hi].z,
                b->texture ? b->texture->width : 0, b->texture ? b->texture->height : 0,
                b->state->blend_enable, b->state->depth_test_enable, (unsigned)b->state->depth_func);
    }
    bind_target(t);
    ID3D11DeviceContext_IASetInputLayout(s_ctx, s_layout);
    ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetVertexBuffers(s_ctx, 0, 1, &s_vb, &stride, &offset);
    ID3D11DeviceContext_VSSetShader(s_ctx, s_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(s_ctx, s_ps, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(s_ctx, 0, 1, &s_cb);
    ID3D11DeviceContext_PSSetConstantBuffers(s_ctx, 0, 1, &s_cb);
    {
        /* Combiner program: re-uploaded only when it changes. */
        RcConsts rc;
        const Nv2aBackendCombiner *bc = b->combiner;
        int k;

        memset(&rc, 0, sizeof rc);
        if (bc) {
            /* Each distinct program once (up to 48): what the game asks of
             * the combiners, and whether this back end can run it yet. */
            static uint32_t seen[48]; static int nseen;
            uint32_t h = 2166136261u; int q, dup = 0;
            const uint32_t *w = (const uint32_t *)bc;
            for (q = 0; q < (int)(sizeof *bc / 4); q++) { h ^= w[q]; h *= 16777619u; }
            for (q = 0; q < nseen; q++) if (seen[q] == h) dup = 1;
            if (!dup && nseen < 48) {
                uint32_t st, n = bc->control & 0xFF;
                seen[nseen++] = h;
                fprintf(stderr, "[RC] prog %08X %s: stages %u control %08X stage_prog %08X final %08X %08X fc %08X %08X\n",
                        h, rc_supported(bc) ? "ok" : "FALLBACK", n, bc->control, bc->stage_program,
                        bc->final0, bc->final1, bc->final_c0, bc->final_c1);
                for (st = 0; st < n && st < 8; st++)
                    fprintf(stderr, "[RC]   %u: cI %08X aI %08X cO %08X aO %08X f0 %08X f1 %08X\n", st,
                            bc->color_icw[st], bc->alpha_icw[st], bc->color_ocw[st], bc->alpha_ocw[st],
                            bc->factor0[st], bc->factor1[st]);
            }
        }
        if (bc && s_rc_enabled && !rc_supported(bc)) {
            s_st_rc_skip++;
            bc = NULL;
        }
        if (bc && s_rc_enabled) {
            for (k = 0; k < 8; k++) {
                rc.st[k][0] = bc->color_icw[k]; rc.st[k][1] = bc->alpha_icw[k];
                rc.st[k][2] = bc->color_ocw[k]; rc.st[k][3] = bc->alpha_ocw[k];
                unpack_argb(bc->factor0[k], rc.f0[k]);
                unpack_argb(bc->factor1[k], rc.f1[k]);
            }
            rc.fin[0] = bc->final0; rc.fin[1] = bc->final1;
            rc.fin[2] = bc->control; rc.fin[3] = bc->stage_program;
            unpack_argb(bc->final_c0, rc.fc0);
            unpack_argb(bc->final_c1, rc.fc1);
            unpack_argb(b->fog_color, rc.fog);
            rc.on[0] = 1;
            s_st_rc++;
        }
        if (!s_rc_last_valid || memcmp(&rc, &s_rc_last, sizeof rc)) {
            D3D11_MAPPED_SUBRESOURCE rm;
            if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_rc_cb, 0,
                                                  D3D11_MAP_WRITE_DISCARD, 0, &rm))) {
                memcpy(rm.pData, &rc, sizeof rc);
                ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_rc_cb, 0);
                s_rc_last = rc; s_rc_last_valid = 1;
            }
        }
        ID3D11DeviceContext_PSSetConstantBuffers(s_ctx, 1, 1, &s_rc_cb);
        {
            uint32_t state = !ps_variants() ? 0
                : 1u | (c.alpha_func > 6.5f ? 0u : (uint32_t)((int)c.alpha_func + 1)) << 4 | (c.textured > 0.5f ? 0x100u : 0)
                  | (c.hp_pad0 > 0.5f ? 0x200u : 0) | (rc.on[0] ? 0x400u : 0);
            ID3D11PixelShader *sp = rc.on[0] || state
                                  ? rc_ps_for((const uint32_t (*)[4])rc.st, rc.fin, state) : NULL;
#ifndef _WIN32
            if (!sp) {              /* a GPU that must not run the generic one: nothing until its own is ready */
                extern int am_vk_no_generic(void);      /* vk/am_vk.c */
                if (am_vk_no_generic()) return 0;
            }
#endif
            ID3D11DeviceContext_PSSetShader(s_ctx, sp ? sp : s_ps, NULL, 0);
        }
    }
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &srv);
    ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 1, &samp);
    {
        D3D11_RECT sc;
        int whole = s->clip_x == 0 && s->width >= t->w;   /* Hor+: the whole wide target */
        sc.left = whole ? 0 : hp_host_x(t, (float)s->clip_x, squeeze);
        sc.right = whole ? (LONG)t->hw : hp_host_x(t, (float)(s->clip_x + s->width), squeeze);
        sc.top = hp_host_y(t, (float)s->clip_y); sc.bottom = hp_host_y(t, (float)(s->clip_y + s->height));
        ID3D11DeviceContext_RSSetScissorRects(s_ctx, 1, &sc);
        ID3D11DeviceContext_RSSetState(s_ctx, s_rs_scissor);
    }

    bf[0] = ((rs->blend_color >> 16) & 0xFF) / 255.0f;
    bf[1] = ((rs->blend_color >> 8) & 0xFF) / 255.0f;
    bf[2] = (rs->blend_color & 0xFF) / 255.0f;
    bf[3] = ((rs->blend_color >> 24) & 0xFF) / 255.0f;
    if (rs->blend_src == 0x8003 || rs->blend_src == 0x8004 || rs->blend_dst == 0x8003 || rs->blend_dst == 0x8004)
        bf[0] = bf[1] = bf[2] = bf[3];        /* CONSTANT_ALPHA: alpha in every channel */
    ID3D11DeviceContext_OMSetBlendState(s_ctx, blend_state(rs), bf, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, depth_state(rs, t->dsv != NULL && rs->zeta_va != 0),
                                               rs->stencil_ref & 0xFF);

    if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, &c, sizeof c);
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_cb, 0);
    }
    return t;
}

/* Hor+ on the title screen (title_tile): a backdrop tile in the outer column
 * (the backdrop sits inside the 4:3 picture, x 59..582) is drawn again from
 * its outer edge out to the screen's, its texture coordinates held on the
 * tile's outer column (1.5 texels in, clear of the far side the sampler
 * wraps to), so the horizontal stripes run on to the edge of a wide screen.
 * Positions are the guest's, before the squeeze: the screen's left edge is
 * cx - cx / k. */
static int s_title_ext;
static uint32_t s_sides_frame;    /* the last frame with a menu's backdrop out to a wide screen's edges */

static void title_extend(const Nv2aSurface *s, const Nv2aBatch *b)
{
    Target *t = target_get(s);
    Nv2aVertex v[24];
    float lo, hi, cx;
    uint32_t i, k;
    int side;
    if (s_title_ext || !t || t->hw == t->w || !b->vertices || b->count > 24 || s_hp_k >= 0.999f) return;
    lo = hi = b->vertices[0].x;
    for (i = 1; i < b->count; i++) {
        if (b->vertices[i].x < lo) lo = b->vertices[i].x;
        if (b->vertices[i].x > hi) hi = b->vertices[i].x;
    }
    cx = t->w * 0.5f;
    for (side = 0; side < 2; side++) {
        float edge = side == 0 ? lo : hi, out = side == 0 ? cx - cx / s_hp_k : cx + cx / s_hp_k, inward = 0;
        Nv2aBatch q;
        int ok = 1;
        /* the backdrop's outer columns (it sits inside the 4:3 picture) */
        if (side == 0 ? lo > t->w * 0.25f : hi < t->w * 0.75f) continue;
        for (i = 0; i < b->count; i++) {                 /* which way the texture runs inward */
            if (fabsf(b->vertices[i].x - edge) < 0.5f) continue;
            for (k = 0; k < b->count; k++)
                if (fabsf(b->vertices[k].x - edge) < 0.5f && fabsf(b->vertices[k].y - b->vertices[i].y) < 0.5f) {
                    if (b->vertices[i].u != b->vertices[k].u)
                        inward = b->vertices[i].u > b->vertices[k].u ? 1.5f : -1.5f;
                    break;
                }
            if (inward != 0) break;
        }
        if (inward == 0) continue;
        for (i = 0; i < b->count && ok; i++) {
            v[i] = b->vertices[i];
            if (fabsf(v[i].x - edge) < 0.5f) { v[i].x = out; v[i].u += inward; continue; }
            ok = 0;          /* the inner vertex: a texel over the edge (its outer column blends with the far side), with the edge's u */
            for (k = 0; k < b->count; k++)
                if (fabsf(b->vertices[k].x - edge) < 0.5f && fabsf(b->vertices[k].y - v[i].y) < 0.5f) {
                    v[i].x = edge + (side == 0 ? 1.5f : -1.5f); v[i].u = b->vertices[k].u + inward; ok = 1;
                    break;
                }
        }
        if (!ok) continue;
        q = *b;
        q.vertices = v;
        s_title_ext = 1;
        be_draw(s, &q);
        s_title_ext = 0;
    }
}

/* Hor+ on the menus: the coloured background round each menu's TV picture
 * (blue menus, green online screens) is drawn from the menus' atlases as
 * flat meshes a little wider than the 4:3 picture (x -70..711), so on a wide
 * screen they stopped short of the edges and the striped layer under them
 * showed at the sides. Found by shape: a flat, textured piece of up to
 * MENU_FRAME_MAX vertices that overscans the picture on both sides and covers
 * its whole height. be_draw moves its outermost vertices (left and right
 * column) out to the screen's edges, which stretches only the plain border
 * there; the TV and everything on it stay where the game puts them. */
#define MENU_FRAME_MAX 512
#define MENU_FRAME_EDGE 1.0f      /* how near a vertex is to the outermost column to be on it */
static int menu_frame(const Nv2aSurface *s, const Nv2aBatch *b)
{
    float xlo, xhi, ylo, yhi;
    uint32_t i;
    if (s_title_ext || s_hp_k >= 0.999f || s->height != 448 || !b->texture || !b->vertices || b->count < 6 ||
        b->count > MENU_FRAME_MAX)
        return 0;
    xlo = xhi = b->vertices[0].x;
    ylo = yhi = b->vertices[0].y;
    for (i = 1; i < b->count; i++) {
        const Nv2aVertex *v = &b->vertices[i];
        if (fabsf(v->rhw - b->vertices[0].rhw) > b->vertices[0].rhw * 0.05f) return 0;
        if (v->x < xlo) xlo = v->x;
        if (v->x > xhi) xhi = v->x;
        if (v->y < ylo) ylo = v->y;
        if (v->y > yhi) yhi = v->y;
    }
    if (!(xlo < -30.0f && xhi > 670.0f && xlo > -200.0f && xhi < 840.0f && ylo <= 10.0f && yhi >= 438.0f))
        return 0;
    {   /* straight sides: each outermost column runs most of the screen's height */
        float l0 = 1e9f, l1 = -1e9f, r0 = 1e9f, r1 = -1e9f;
        for (i = 0; i < b->count; i++) {
            const Nv2aVertex *v = &b->vertices[i];
            if (v->x - xlo < MENU_FRAME_EDGE) { if (v->y < l0) l0 = v->y; if (v->y > l1) l1 = v->y; }
            if (xhi - v->x < MENU_FRAME_EDGE) { if (v->y < r0) r0 = v->y; if (v->y > r1) r1 = v->y; }
        }
        if (!(l1 - l0 >= 300.0f && r1 - r0 >= 300.0f)) return 0;
        s_sides_frame = s_frame;
        return 1;
    }
}

/* The whole screen. The game's picture is 448 lines: it draws a frame
 * off-screen, then copies rows 0..448 of it to rows 16..464 of the 480-line
 * front buffer, so every screen has a 16-line band at the top and bottom (a
 * TV's overscan hid them). That copy is zoomed 480/448 about the centre (and
 * one guest pixel more), so the picture fills the screen's height with its
 * aspect kept:
 *  - every frame at every screen shape: menus, the title, races. From 1.43:1
 *    (16:10, 16:9) the zoom cuts only Hor+ side; narrower (4:3) it cuts
 *    about 21 of the game's 640 columns a side, as a TV's overscan did. The
 *    race HUD moves in by what the zoom cuts (am_hor_crop, am_hud.c).
 *    AM_FILL=0 leaves them as the game copies them (black bands);
 *  - a movie's at any aspect (the intro, VJ & theater): a 320x448 texture
 *    drawn over the whole 640x448 picture.
 * Positions are the guest's. */
static uint32_t s_movie_frame;
#define FILL_ZOOM (480.0f / 448.0f * (1.0f + 1.0f / 240.0f))

static int screen_fill(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("AM_FILL"); on = !(e && e[0] == '0'); }
    hp_config();
    return on;
}

/* For am_hud.c: what the zoom cuts from each side, in guest pixels of the
 * 640-wide frame's measure (0 when frames are not zoomed). */
float am_hor_crop(void)
{
    return screen_fill() ? (320.0f / s_hp_k) * (1.0f - 1.0f / FILL_ZOOM) : 0.0f;
}

static int frame_zoom(const Nv2aSurface *s, const Nv2aBatch *b)
{
    static int busy;
    float xlo, xhi, ylo, yhi;
    uint32_t i;
    if (busy || !b->texture || !b->vertices || b->count > 24) return 0;
    xlo = xhi = b->vertices[0].x; ylo = yhi = b->vertices[0].y;
    for (i = 1; i < b->count; i++) {
        const Nv2aVertex *v = &b->vertices[i];
        if (v->x < xlo) xlo = v->x;
        if (v->x > xhi) xhi = v->x;
        if (v->y < ylo) ylo = v->y;
        if (v->y > yhi) yhi = v->y;
    }
    if (b->texture->width == 320 && b->texture->height == 448) {     /* a movie frame */
        if (xlo <= 0.5f && xhi >= 638.0f && ylo <= 0.5f && yhi >= 446.0f) s_movie_frame = s_frame;
        return 0;
    }
    if ((s_movie_frame == s_frame || screen_fill()) && b->texture->width == 640 && b->texture->height == 480 &&
        s->height == 480 && xlo <= 1.0f && xhi >= 639.0f && ylo > 15.0f && ylo < 17.0f && yhi > 463.0f && yhi < 465.0f) {
        Nv2aVertex v[24];
        Nv2aBatch q = *b;
        Nv2aTexture tex = *b->texture;
        /* FILL_ZOOM goes a guest pixel past each edge: the picture's outer
         * rows can be ragged (a sliver of black at the top or bottom) */
        const float z = FILL_ZOOM, cx = 320.0f, cy = 240.0f;
        for (i = 0; i < b->count; i++) {
            v[i] = b->vertices[i];
            v[i].x = cx + (v[i].x - cx) * z;
            v[i].y = cy + (v[i].y - cy) * z;
        }
        q.vertices = v;
        /* The game copies pixel for pixel, so unfiltered; zoomed like that,
         * every 14th row and column came out twice: notches in the outlines
         * that look like interlacing (issue 22) */
        tex.filter = (tex.filter & 0x00FFFFFFu) | 0x02000000u;
        q.texture = &tex;
        busy = 1;
        be_draw(s, &q);
        busy = 0;
        return 1;
    }
    return 0;
}

/* The menus' header labels ("main menu", "network", "options"...): the main
 * menu draws "network" from here in place of its "Xbox Live" (netmenu_label).
 * The texture's description is kept as the game draws from it. */
#define HEADER_ATLAS 0x8ddd68a6acd1b46aull
static Nv2aTexture s_header_tex;
static int s_header_ok;

static void header_seen(const Nv2aTexture *t)
{
    if (s_tex_hash == HEADER_ATLAS && t) { s_header_tex = *t; s_header_ok = 1; }
}

/* The main menu's network level (am_netmenu.c): its two labels are the
 * Japanese release's "broadband" and "dial-up" cells of the menu label atlas
 * (128x32 texels each at u 128..256, v 96..128 and 128..160). "Broadband" is
 * drawn from the "Xbox Live" cell beside it; "dial-up" as "system link", one
 * quad a letter, the letters the atlas's own labels have (the 'y' from "sound
 * type"). The positions are the hi-res pack's pixels (4 to a texel), from its
 * ink; the pack is the same atlas scaled, so both draw alike. */
#define LABEL_ATLAS   0xd266c388a9754f2aull
#define CELL_W        128.0f
#define CELL_H        32.0f

typedef struct { int col, row; float x0, x1; } LabelGlyph;   /* source cell, ink in pack pixels */

static const LabelGlyph k_glyph_s = { 0, 5, 52, 87 }, k_glyph_y = { 1, 7, 337, 376 }, k_glyph_t = { 0, 7, 38, 66 },
                        k_glyph_e = { 0, 7, 168, 204 }, k_glyph_m = { 0, 7, 102, 161 }, k_glyph_l = { 0, 0, 352, 365 },
                        k_glyph_i = { 0, 0, 382, 395 }, k_glyph_n = { 0, 5, 120, 156 }, k_glyph_k = { 0, 7, 436, 474 };

static int netmenu_labels_on(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv("AM_NETWORK_MENU"); v = !(e && e[0] == '0'); }
    return v;
}

/* A vertex at (a, b) across the quad: a along u, b along v. */
static Nv2aVertex quad_at(const Nv2aVertex *tl, const Nv2aVertex *tr, const Nv2aVertex *bl, const Nv2aVertex *br,
                          float a, float bb)
{
    Nv2aVertex r = *tl;
#define LERP4(f) ((tl->f + (tr->f - tl->f) * a) + ((bl->f + (br->f - bl->f) * a) - (tl->f + (tr->f - tl->f) * a)) * bb)
    r.x = LERP4(x); r.y = LERP4(y); r.z = LERP4(z); r.rhw = LERP4(rhw); r.fog = LERP4(fog);
#undef LERP4
    return r;
}

static void be_draw(const Nv2aSurface *s, const Nv2aBatch *b);

/* System Link's quick match: "create game: (X)" beside the game's own
 * "cancel: (B)" (am_lan.c: X there hosts at once). The prompts' atlas
 * (PROMPT_ATLAS) has the words in one font ("ok exit next yes", "cancel :
 * back no"), the button icons in a row (A at u 1..31, B 33..63, X 65..95,
 * v 65..95), and in a smaller cut of the same face "fromject" and "message",
 * where the 'r', 'g' and 'm' come from, scaled up by the x-heights' ratio.
 * Drawn when the game draws "cancel" (u 1..88, v 225..255, black): the text
 * where the sign-in screen has "ok:", the X where it has the A. Positions are
 * the hi-res pack's pixels (4 a texel), measured from its ink. */
#define PROMPT_ATLAS 0x2d5ef188299c9976ull
int am_lan_quick_match_shown(void);

typedef struct { float x0, x1, base, scale, below; } PromptGlyph;   /* ink columns, baseline, scale, room below */

static int prompt_create(const Nv2aSurface *s, const Nv2aBatch *b)
{
    static int busy;
    static const float S = 55.0f / 36.0f;               /* the label font's x-height / the small cut's */
    static const PromptGlyph c = { 8, 48, 987, 1, 26 }, r = { 290, 310, 187, 55.0f / 36.0f, 3 },
                             e = { 226, 268, 987, 1, 26 }, a = { 62, 103, 987, 1, 26 }, t = { 394, 426, 859, 1, 26 },
                             g = { 214, 242, 747, 55.0f / 36.0f, 26 }, m = { 356, 401, 187, 55.0f / 36.0f, 3 },
                             colon = { 408, 422, 987, 1, 26 };
    static const PromptGlyph *const word[] = { &c, &r, &e, &a, &t, &e, NULL, &g, &a, &m, &e, &colon };
    const float up = 87.0f, gap = 14.0f, space = 34.0f, pad = 2.0f;    /* pack pixels */
    const Nv2aVertex *q = b->vertices;
    Nv2aVertex v[6 * 13];
    Nv2aBatch out = *b;
    float k, y0, y1, ylo_v, width = 0.0f, x;
    uint32_t n = 0, i;
    (void)S;
    if (busy || s_tex_hash != PROMPT_ATLAS || !q || b->count < 6 || !am_lan_quick_match_shown()) return 0;
    /* the "cancel" quad: TL, BL, TR, TR, BL, BR */
    if (q[0].u > 1.5f || q[2].u < 87.5f || q[2].u > 88.5f || q[0].v < 224.5f || q[0].v > 225.5f || q[0].diffuse != 0xFF000000u)
        return 0;
    k = (q[2].x - q[0].x) / (q[2].u - q[0].u);         /* screen pixels a texel */
    y0 = q[0].y; y1 = q[1].y; ylo_v = q[0].v;           /* v 225 at y0, 255 at y1 */
    for (i = 0; i < 12; i++)
        width += word[i] ? (word[i]->x1 - word[i]->x0 + 2 * pad) * word[i]->scale - 2 * pad + (i ? gap : 0) : space - gap;
    x = 252.8f - 6.0f - width / 4.0f * k;               /* ends where the A would start */
    for (i = 0; i < 12; i++) {
        const PromptGlyph *p = word[i];
        float w, top_src, bot_src, sy0, sy1;
        if (!p) { x += (space - gap) / 4.0f * k; continue; }
        if (i) x += gap / 4.0f * k;
        w = (p->x1 - p->x0 + 2 * pad) * p->scale / 4.0f * k;
        top_src = p->base - up / p->scale;               /* the cancel row: baseline 987, v 225 = 900 */
        bot_src = p->base + p->below / (p->below > 3 ? p->scale : 1.0f);
        sy0 = y0 + ((987.0f - up) / 4.0f - ylo_v) * (y1 - y0) / 30.0f;
        sy1 = sy0 + (bot_src - top_src) * p->scale / 4.0f * (y1 - y0) / 30.0f;
        {
            Nv2aVertex tl = q[0], bl = q[1], tr = q[2], br = q[5];
            tl.x = bl.x = x - pad / 4.0f * k; tr.x = br.x = tl.x + w;
            tl.y = tr.y = sy0; bl.y = br.y = sy1;
            tl.u = bl.u = (p->x0 - pad) / 4.0f; tr.u = br.u = (p->x1 + pad) / 4.0f;
            tl.v = tr.v = top_src / 4.0f; bl.v = br.v = bot_src / 4.0f;
            v[n++] = tl; v[n++] = bl; v[n++] = tr; v[n++] = tr; v[n++] = bl; v[n++] = br;
        }
        x += w - 2 * pad / 4.0f * k;
    }
    {   /* the X: where the sign-in screen's A is, white */
        Nv2aVertex tl = q[0], bl = q[1], tr = q[2], br = q[5];
        tl.diffuse = bl.diffuse = tr.diffuse = br.diffuse = 0xFFFFFFFFu;
        tl.x = bl.x = 252.8f; tr.x = br.x = 278.3f;
        tl.y = tr.y = 395.8f; bl.y = br.y = 419.6f;
        tl.u = bl.u = 65.0f; tr.u = br.u = 95.0f;
        tl.v = tr.v = 65.0f; bl.v = br.v = 95.0f;
        v[n++] = tl; v[n++] = bl; v[n++] = tr; v[n++] = tr; v[n++] = bl; v[n++] = br;
    }
    out.vertices = v;
    out.count = n;
    busy = 1; be_draw(s, &out); busy = 0;
    return 0;                                           /* and the game's own "cancel" as well */
}

static int netmenu_label(const Nv2aSurface *s, const Nv2aBatch *b)
{
    static int busy;
    const Nv2aVertex *tl = NULL, *tr = NULL, *bl = NULL, *br = NULL;
    float ulo, uhi, vlo, vhi;
    uint32_t i;
    if (busy || s_tex_hash != LABEL_ATLAS || !b->vertices || b->count != 6 || !netmenu_labels_on()) return 0;
    ulo = uhi = b->vertices[0].u; vlo = vhi = b->vertices[0].v;
    for (i = 1; i < 6; i++) {
        const Nv2aVertex *v = &b->vertices[i];
        if (v->u < ulo) ulo = v->u;
        if (v->u > uhi) uhi = v->u;
        if (v->v < vlo) vlo = v->v;
        if (v->v > vhi) vhi = v->v;
    }
    if (uhi <= CELL_W && vlo >= 3 * CELL_H && vhi <= 4 * CELL_H && s_header_ok) {
        /* the main menu's "Xbox Live" (its cell, u 0..128, v 96..128): "network",
         * the header labels' word (HEADER_ATLAS), scaled to the labels' x-height
         * (48 pack pixels against 66) on their baseline (91 down the cell), centred */
        const float k = 48.0f / 66.0f, sx0 = 2.0f, sx1 = 489.0f, sy0 = 388.0f, sy1 = 490.0f, base = 483.0f;
        const float w = (sx1 - sx0) * k, cx0 = (4.0f * CELL_W - w) / 2.0f;
        const float cy0 = 91.0f - (base - sy0) * k, cy1 = 91.0f + (sy1 - base) * k;
        Nv2aVertex v[6], q00, q10, q01, q11;
        Nv2aBatch q = *b;
        const Nv2aVertex *tl2 = NULL, *tr2 = NULL, *bl2 = NULL, *br2 = NULL;
        float a0, a1, b0, b1;
        for (i = 0; i < 6; i++) {
            const Nv2aVertex *vv = &b->vertices[i];
            int left = vv->u < (ulo + uhi) / 2, top = vv->v < (vlo + vhi) / 2;
            if (left && top) tl2 = vv; else if (!left && top) tr2 = vv; else if (left) bl2 = vv; else br2 = vv;
        }
        if (!tl2 || !tr2 || !bl2 || !br2) return 0;
        a0 = (cx0 / 4.0f - ulo) / (uhi - ulo); a1 = ((cx0 + w) / 4.0f - ulo) / (uhi - ulo);
        b0 = (3 * CELL_H + cy0 / 4.0f - vlo) / (vhi - vlo); b1 = (3 * CELL_H + cy1 / 4.0f - vlo) / (vhi - vlo);
        q00 = quad_at(tl2, tr2, bl2, br2, a0, b0); q10 = quad_at(tl2, tr2, bl2, br2, a1, b0);
        q01 = quad_at(tl2, tr2, bl2, br2, a0, b1); q11 = quad_at(tl2, tr2, bl2, br2, a1, b1);
        q00.u = q01.u = sx0 / 4.0f; q10.u = q11.u = sx1 / 4.0f;
        q00.v = q10.v = sy0 / 4.0f; q01.v = q11.v = sy1 / 4.0f;
        v[0] = q10; v[1] = q00; v[2] = q11; v[3] = q11; v[4] = q00; v[5] = q01;   /* the game's winding */
        q.vertices = v;
        q.count = 6;
        q.texture = &s_header_tex;
        busy = 1; be_draw(s, &q); busy = 0;
        return 1;
    }
    if (ulo < CELL_W || uhi > 2 * CELL_W || vlo < 3 * CELL_H || vhi > 5 * CELL_H || vhi - vlo > CELL_H) return 0;
    for (i = 0; i < 6; i++) {
        const Nv2aVertex *v = &b->vertices[i];
        int left = v->u < (ulo + uhi) / 2, top = v->v < (vlo + vhi) / 2;
        if (left && top) tl = v; else if (!left && top) tr = v; else if (left) bl = v; else br = v;
    }
    if (!tl || !tr || !bl || !br) return 0;
    if (vlo < 4 * CELL_H) {                         /* broadband: the "Xbox Live" cell beside it */
        Nv2aVertex v[6];
        Nv2aBatch q = *b;
        for (i = 0; i < 6; i++) { v[i] = b->vertices[i]; v[i].u -= CELL_W; }
        q.vertices = v;
        busy = 1; be_draw(s, &q); busy = 0;
        return 1;
    } else {                                        /* dial-up: "system link", a quad a letter */
        static const LabelGlyph *const word[] = { &k_glyph_s, &k_glyph_y, &k_glyph_s, &k_glyph_t, &k_glyph_e, &k_glyph_m,
                                                  NULL, &k_glyph_l, &k_glyph_i, &k_glyph_n, &k_glyph_k };
        const float gap = 11.0f, space = 44.0f, pad = 2.0f;     /* pack pixels */
        Nv2aVertex v[6 * 11];
        Nv2aBatch q = *b;
        float width = 0.0f, x;
        uint32_t n = 0, k;
        for (k = 0; k < 11; k++) {
            if (!word[k]) { width += space - gap; continue; }
            width += word[k]->x1 - word[k]->x0 + (k ? gap : 0.0f);
        }
        x = (4.0f * CELL_W - width) / 2;
        for (k = 0; k < 11; k++) {
            const LabelGlyph *g = word[k];
            float d0, d1, a0, a1, su0, su1, sv0;
            if (!g) { x += space - gap; continue; }
            if (k && word[k - 1]) x += gap;
            d0 = (x - pad) / 4.0f; d1 = (x + g->x1 - g->x0 + pad) / 4.0f;     /* in the cell, texels */
            x += g->x1 - g->x0;
            a0 = (CELL_W + d0 - ulo) / (uhi - ulo); a1 = (CELL_W + d1 - ulo) / (uhi - ulo);
            su0 = g->col * CELL_W + (g->x0 - pad) / 4.0f; su1 = g->col * CELL_W + (g->x1 + pad) / 4.0f;
            sv0 = g->row * CELL_H + (vlo - 4 * CELL_H);
            {
                Nv2aVertex c00 = quad_at(tl, tr, bl, br, a0, 0), c10 = quad_at(tl, tr, bl, br, a1, 0);
                Nv2aVertex c01 = quad_at(tl, tr, bl, br, a0, 1), c11 = quad_at(tl, tr, bl, br, a1, 1);
                c00.u = c01.u = su0; c10.u = c11.u = su1;
                c00.v = c10.v = sv0; c01.v = c11.v = sv0 + (vhi - vlo);
                v[n++] = c10; v[n++] = c00; v[n++] = c11;     /* the game's winding: TR, TL, BR; BR, TL, BL */
                v[n++] = c11; v[n++] = c00; v[n++] = c01;
            }
        }
        q.vertices = v;
        q.count = n;
        busy = 1; be_draw(s, &q); busy = 0;
        return 1;
    }
}

static void be_draw(const Nv2aSurface *s, const Nv2aBatch *b)
{
    const Nv2aRenderState *rs = b->state;
    D3D11_MAPPED_SUBRESOURCE m;
    uint32_t i;
    int title, poster, side;
    float help = 0.0f;

    if (!init() || !b->count || !s->color_va || !s->width || !s->height) return;
    if (frame_zoom(s, b)) return;
    if (!draw_setup(s, b)) return;
    header_seen(b->texture);
    if (netmenu_label(s, b)) return;
    prompt_create(s, b);
    title = s_tex_title;
    if (!title && menu_frame(s, b)) {   /* the menus' coloured border, on to the screen's edges */
        static Nv2aVertex fv[MENU_FRAME_MAX];
        static Nv2aBatch fq;
        Target *ft = target_get(s);
        float flo = b->vertices[0].x, fhi = flo, fcx = ft ? ft->w * 0.5f : 320.0f;
        for (i = 1; i < b->count; i++) {
            if (b->vertices[i].x < flo) flo = b->vertices[i].x;
            if (b->vertices[i].x > fhi) fhi = b->vertices[i].x;
        }
        for (i = 0; i < b->count; i++) {
            fv[i] = b->vertices[i];
            if (fv[i].x - flo < MENU_FRAME_EDGE) fv[i].x = fcx - fcx / s_hp_k;
            else if (fhi - fv[i].x < MENU_FRAME_EDGE) fv[i].x = fcx + fcx / s_hp_k;
        }
        fq = *b;
        fq.vertices = fv;
        b = &fq;
    }
    if ((s_tex_text || s_tex_hash == HELP_ATLAS || s_tex_hash == OPT_ATLAS || s_tex_hash == NET_ATLAS ||
         (b->texture && b->texture->width == 640 && b->texture->height == 480)) && b->vertices && s->height == 448) {   /* help_piece */
        float xlo = b->vertices[0].x, xhi = xlo, lo = b->vertices[0].y, hi = lo;
        for (i = 1; i < b->count; i++) {
            if (b->vertices[i].x < xlo) xlo = b->vertices[i].x;
            if (b->vertices[i].x > xhi) xhi = b->vertices[i].x;
            if (b->vertices[i].y < lo) lo = b->vertices[i].y;
            if (b->vertices[i].y > hi) hi = b->vertices[i].y;
        }
        /* Text moves only on a frame with the help panel: the keyboard (garage
         * life's names, System Link's) has its letters in the same rows from a
         * glyph sheet, with no panel, and they belong where the game puts them. */
        static uint32_t panel_frame;
        /* The lobby's panel is the online atlas's one wide piece in these rows
         * (its other parts there, the buttons' arrows, stay). The online car
         * select's countdown sits in a box of three flat quads at the panel's
         * left end (a 640x480 texture), its digits from a glyph sheet: box and
         * digits move with the panel, or the digits leave the box. */
        int panel = s_tex_hash == HELP_ATLAS || s_tex_hash == OPT_ATLAS || (s_tex_hash == NET_ATLAS && xhi - xlo > 400.0f);
        int box = !s_tex_text && b->texture && b->texture->width == 640 && xhi <= 120.0f;
        if (lo >= HELP_TOP && hi <= HELP_BOTTOM) {
            if (panel) panel_frame = s_frame;
            if (panel || ((s_tex_text || box) && s_frame - panel_frame <= 2)) help = am_d3d11_help_shift();
        }
    }

    /* Copy surviving triangles into the ring buffer and draw, in chunks.
     * Each pass consumes at least one triangle, so this always ends. A
     * poster (poster_tex) goes twice: its printed side nudged forward, then
     * its other side as the game has it, so a sign's back stays its grey
     * backing. The printed side is the one the game's winding calls back
     * (facing() 0). */
    poster = poster_tex(s_tex_hash) && s_rs_scissor_poster;
    for (side = poster ? 1 : -1; side >= (poster ? 0 : -1); side--) {
    if (poster) ID3D11DeviceContext_RSSetState(s_ctx, side ? s_rs_scissor_poster : s_rs_scissor);
    i = 0;
    while (i + 2 < b->count) {
        D3D11_MAP mode = D3D11_MAP_WRITE_NO_OVERWRITE;
        uint32_t room, n = 0, first;
        Nv2aVertex *dst;

        if (s_vb_pos + 3 > VB_VERTS || s_vb_pos == 0) {
            s_vb_pos = 0;
            mode = D3D11_MAP_WRITE_DISCARD;
        }
        room = VB_VERTS - s_vb_pos;
        if (FAILED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_vb, 0, mode, 0, &m))) return;
        dst = (Nv2aVertex *)m.pData + s_vb_pos;
        for (; i + 2 < b->count && n + 3 <= room; i += 3) {
            if (culled(&b->vertices[i], rs)) continue;
            if (side >= 0 && facing(&b->vertices[i], rs) == side) continue;
            memcpy(dst + n, &b->vertices[i], 3 * sizeof(Nv2aVertex));
            if (help != 0.0f) { dst[n].x -= help; dst[n + 1].x -= help; dst[n + 2].x -= help; }
            if (title && b->texture) {   /* a title tile's outer column, half a texel in: no wrap from its far side */
                float tw = (float)b->texture->width; int q;
                for (q = 0; q < 3; q++) {
                    if (dst[n + q].u < 0.5f) dst[n + q].u = 0.5f;
                    if (dst[n + q].u > tw - 0.5f) dst[n + q].u = tw - 0.5f;
                }
            }
            n += 3;
        }
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_vb, 0);
        first = s_vb_pos;
        s_vb_pos += n;
        if (n) ID3D11DeviceContext_Draw(s_ctx, n, first);
    }
    }
    if (poster) ID3D11DeviceContext_RSSetState(s_ctx, s_rs_scissor);
    if (title) title_extend(s, b);
}

/* ---- Vertex programs on the GPU ------------------------------------------
 *
 * The executor hands over a program batch untransformed (nv2a_backend.h,
 * Nv2aProgramDraw): the program, c[0..191], each distinct vertex's inputs
 * and a triangle list. The program is translated to an HLSL vertex shader
 * once (am_vsh_hlsl.c) and runs per vertex on the GPU; its output is the
 * pixel shaders' input, so combiners, fog and alpha test are unchanged.
 * The CPU interpreter, the near-plane clipper and the per-triangle cull
 * (be_draw's culled()) are replaced by the shader, two clip distances and
 * the rasteriser's cull. AM_GPU_VSH=0 (or RECOMP_GPU_VSH=0) keeps every
 * batch on the CPU. */
#define VIN_ROWS (1u << 20)        /* input ring, float4 rows (16 MB) */
#define VIB_IDX  (1u << 20)        /* index ring (4 MB) */
#define MAX_VSH  256

typedef struct {
    uint32_t in_base, in_n; float aa[2];
    uint32_t fog_en, fog_mode; float fog_p[2];
    float tsc[2]; uint32_t near_on; float z_near;
} VshParams;
typedef char vsh_params_is_48[(sizeof(VshParams) == 48) ? 1 : -1];

typedef struct { uint64_t h; uint32_t count, mask; ID3D11VertexShader *volatile vs; volatile LONG state; } VshEntry;
static VshEntry s_vsh[MAX_VSH];
static int s_vsh_n;
static int s_vsh_ready = -1;       /* -1 not tried, 0 off, 1 on */
static ID3D11Buffer *s_vin, *s_vib, *s_vc_cb, *s_vp_cb;
#define VIN_PARTS 16
static ID3D11ShaderResourceView *s_vin_srv[VIN_PARTS];   /* the ring in sections of s_vin_part rows: small Mali GPUs */
static UINT s_vin_part = VIN_ROWS;                       /* read only 65536 of a view, the rest comes back as zeros */
static UINT s_vin_pos, s_vib_pos;
static float s_vc_last[192][4];
static int s_vc_valid;
static ID3D11RasterizerState *s_rs_cull[3][2];   /* [none, front, back][front ccw] */
static ID3D11RasterizerState *s_rs_cull_poster[3][2];   /* the same with POSTER_BIAS */
static volatile LONG s_st_vsh_compiled;
static unsigned s_st_vsh_failed;

static int vsh_init(void)
{
    D3D11_BUFFER_DESC bd;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv;
    D3D11_FEATURE_DATA_D3D11_OPTIONS opt;
    const char *e;

    if (s_vsh_ready >= 0) return s_vsh_ready;
    s_vsh_ready = 0;
    e = getenv("AM_GPU_VSH");
    if (e && e[0] == '0') return 0;
    /* The input ring is a dynamic buffer read through a shader view, written
     * with NO_OVERWRITE between draws: that needs this D3D11.1 option. */
    memset(&opt, 0, sizeof opt);
    if (FAILED(ID3D11Device_CheckFeatureSupport(s_dev, D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof opt))
            || !opt.MapNoOverwriteOnDynamicBufferSRV) {
        fprintf(stderr, "[D3D11] vertex programs stay on the CPU (no MapNoOverwriteOnDynamicBufferSRV)\n");
        return 0;
    }
#ifndef _WIN32
    {
        extern int am_vk_clip_distance(void);       /* vk/am_vk.c */
        am_vsh_no_clip_distance = !am_vk_clip_distance();
        if (am_vsh_no_clip_distance)
            fprintf(stderr, "[D3D11] no clip distances on this GPU: the near cut is the depth clipping\n");
    }
    {
        extern uint32_t am_vk_texel_elements(void);
        while (s_vin_part > VIN_ROWS / VIN_PARTS && s_vin_part > am_vk_texel_elements()) s_vin_part /= 2;
        if (s_vin_part != VIN_ROWS)
            fprintf(stderr, "[D3D11] vertex input in sections of %u rows (this GPU reads %u)\n", s_vin_part,
                    am_vk_texel_elements());
    }
#endif
    memset(&bd, 0, sizeof bd);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    bd.ByteWidth = VIN_ROWS * 16;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &bd, NULL, &s_vin))) return 0;
    memset(&sv, 0, sizeof sv);
    sv.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sv.Buffer.NumElements = s_vin_part;
    for (sv.Buffer.FirstElement = 0; sv.Buffer.FirstElement < VIN_ROWS; sv.Buffer.FirstElement += s_vin_part)
        if (FAILED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)s_vin, &sv,
                                                         &s_vin_srv[sv.Buffer.FirstElement / s_vin_part]))) return 0;
    bd.ByteWidth = VIB_IDX * 4;
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &bd, NULL, &s_vib))) return 0;
    bd.ByteWidth = 192 * 16;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &bd, NULL, &s_vc_cb))) return 0;
    bd.ByteWidth = sizeof(VshParams);
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &bd, NULL, &s_vp_cb))) return 0;
    {
        int cm, ccw;
        for (cm = 0; cm < 3; cm++)
            for (ccw = 0; ccw < 2; ccw++) {
                D3D11_RASTERIZER_DESC rd;
                memset(&rd, 0, sizeof rd);
                rd.FillMode = D3D11_FILL_SOLID;
                rd.CullMode = cm == 0 ? D3D11_CULL_NONE : cm == 1 ? D3D11_CULL_FRONT : D3D11_CULL_BACK;
                rd.FrontCounterClockwise = ccw ? TRUE : FALSE;
                /* Off: depth is clamped to the viewport per pixel, not clipped.
                 * The program shader leaves z unclamped (am_vsh_hlsl.c) so the
                 * near-plane cut interpolates true depth; the clip distances
                 * do the clipping. */
                rd.DepthClipEnable = am_vsh_no_clip_distance ? TRUE : FALSE;
                rd.ScissorEnable = TRUE;
                if (FAILED(ID3D11Device_CreateRasterizerState(s_dev, &rd, &s_rs_cull[cm][ccw]))) return 0;
                rd.DepthBias = POSTER_BIAS;
                if (FAILED(ID3D11Device_CreateRasterizerState(s_dev, &rd, &s_rs_cull_poster[cm][ccw]))) return 0;
            }
    }
    s_vsh_ready = 1;
    fprintf(stderr, "[D3D11] vertex programs run on the GPU (AM_GPU_VSH=0 keeps them on the CPU)\n");
    return 1;
}

static ID3D11VertexShader *vsh_for(const Nv2aProgramDraw *p)
{
    uint64_t h = 1469598103934665603ull;
    const uint8_t *w = (const uint8_t *)p->program;
    size_t k, nb = (size_t)p->program_count * 16;
    static char src[262144];
    char *copy;
    VshEntry *e;
    int i;
    /* Asked for every draw: a quick sum first, eight bytes a step, for the ones known. */
    static struct { uint64_t q; uint32_t count, mask; int at; } known[256];
    uint64_t q = 0x9E3779B97F4A7C15ull;
    unsigned slot;

    for (k = 0; k < nb; k += 8) { uint64_t x; memcpy(&x, w + k, 8); q = (q ^ x) * 0xFF51AFD7ED558CCDull; q ^= q >> 32; }
    slot = (unsigned)(q >> 20) & 255u;
    if (known[slot].q == q && known[slot].count == p->program_count && known[slot].mask == p->input_mask && nb) {
        e = &s_vsh[known[slot].at];
        return e->state == SH_READY ? e->vs : NULL;
    }
    for (k = 0; k < nb; k++) { h ^= w[k]; h *= 1099511628211ull; }
    for (i = 0; i < s_vsh_n; i++)
        if (s_vsh[i].h == h && s_vsh[i].count == p->program_count && s_vsh[i].mask == p->input_mask) {
            known[slot].q = q; known[slot].count = p->program_count; known[slot].mask = p->input_mask; known[slot].at = i;
            return s_vsh[i].state == SH_READY ? s_vsh[i].vs : NULL;
        }
    if (s_vsh_n >= MAX_VSH) return NULL;
    e = &s_vsh[s_vsh_n++];
    memset(e, 0, sizeof *e);
    e->h = h; e->count = p->program_count; e->mask = p->input_mask; e->state = SH_FAILED;
    k = am_vsh_to_hlsl(p->program, p->program_count, p->input_mask, src, sizeof src);
    if (!k || !(copy = (char *)malloc(k + 1))) { s_st_vsh_failed++; return NULL; }
    memcpy(copy, src, k); copy[k] = 0;
    e->state = SH_PENDING;
    shader_compile(copy, k, "am_vsh", "main", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL1,
                   0, (void *volatile *)&e->vs, &e->state, &s_st_vsh_compiled);
    return e->state == SH_READY ? e->vs : NULL;
}

static int be_draw_program(const Nv2aSurface *s, const Nv2aBatch *b, const Nv2aProgramDraw *p)
{
    const Nv2aRenderState *rs = b->state;
    ID3D11VertexShader *vs;
    D3D11_MAPPED_SUBRESOURCE m;
    VshParams vp;
    Target *t;
    uint32_t nin = 0, rows, k;
    int cm, ccw;

    /* Hor+: a draw made with a wide projection is not squeezed (draw_setup),
     * on the GPU here or on the CPU if this returns 0. */
    s_proj_k = s->width ? draw_proj_k(s, p) : 1.0f;
    if (s_cap) cap_printf("   state: tex=%016llx %ux%u blend=%d %x %x ztest=%d func=%x zwrite=%d\n", b->texture ? (unsigned long long)b->texture->offset : 0ull,
                          b->texture ? b->texture->width : 0, b->texture ? b->texture->height : 0, (int)b->state->blend_enable, b->state->blend_src,
                          b->state->blend_dst, (int)b->state->depth_test_enable, b->state->depth_func, (int)b->state->depth_write);
    s_proj_b = s_proj_k != 1.0f ? b : NULL;
    /* the menus' help panel (help_piece) and their coloured border
     * (menu_frame) go to the CPU, where be_draw sees where they land */
    if (b->texture && b->texture->width == 256 && b->texture->height == 256 && b->texture->color == 0x0B &&
        s->height == 448 && p->vertex_count <= MENU_FRAME_MAX && am_d3d11_help_shift() != 0.0f && init()) {
        tex_get(b->texture);
        if (s_tex_hash == HELP_ATLAS || s_tex_hash == OPT_ATLAS || s_tex_hash == NET_ATLAS ||
            s_tex_hash == GARAGE_ATLAS || (p->vertex_count <= 64 && s_tex_text)) {
            return 0;
        }
    }
    if (b->texture && b->texture->width == 256 && b->texture->height == 256 && b->texture->color == 0x0B &&
        p->vertex_count <= 12 && netmenu_labels_on() && init()) {
        tex_get(b->texture);
        header_seen(b->texture);
        if (s_tex_hash == LABEL_ATLAS || (s_tex_hash == PROMPT_ATLAS && am_lan_quick_match_shown())) return 0;
    }
    if (!init() || !s->color_va || !s->width || !s->height || !vsh_init()) return 0;
    if (am_vsh_no_clip_distance && (!p->near_z || p->z_near != 0.0f)) return 0;     /* not the plane it clips at */
    for (k = 0; k < 16; k++) nin += (p->input_mask >> k) & 1;
    rows = p->vertex_count * nin;
    if (!rows || rows > s_vin_part || p->index_count > VIB_IDX) return 0;
    /* Hor+: a flat full-width pass is drawn unsqueezed (draw_setup), which
     * needs its positions; a pass that small is cheap on the CPU. So is the
     * game's final copy to the 480-line screen, which frame_zoom zooms (a
     * 4:3 screen has no widened target to send it there). */
    t = target_get(s);
    if (!t || (t->hw != t->w && p->index_count <= 24)) return 0;
    if (p->index_count <= 24 && s->height == 480 && b->texture && b->texture->width == 640 &&
        b->texture->height == 480 && screen_fill())
        return 0;
    if (!(vs = vsh_for(p))) return 0;

    if (rs->cull_enable && rs->cull_face == 0x408) return 1;   /* FRONT_AND_BACK: nothing */
    cm = !rs->cull_enable ? 0 : rs->cull_face == 0x404 ? 1 : 2;
    ccw = rs->front_face != 0x900;                              /* GL_CW 0x900 */

    if (!draw_setup(s, b)) return 1;
    s_st_gpu_vsh++;

    /* Inputs and indices into their rings. */
    if (s_vin_pos % s_vin_part + rows > s_vin_part) s_vin_pos += s_vin_part - s_vin_pos % s_vin_part;   /* the next section */
    if (s_vin_pos + rows > VIN_ROWS) s_vin_pos = 0;
    if (FAILED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_vin, 0,
                                       s_vin_pos ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m)))
        return 1;
    memcpy((float (*)[4])m.pData + s_vin_pos, p->inputs, (size_t)rows * 16);
    ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_vin, 0);
    if (s_vib_pos + p->index_count > VIB_IDX) s_vib_pos = 0;
    if (FAILED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_vib, 0,
                                       s_vib_pos ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m)))
        return 1;
    memcpy((uint32_t *)m.pData + s_vib_pos, p->indices, (size_t)p->index_count * 4);
    ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_vib, 0);

    if (!s_vc_valid || memcmp(s_vc_last, p->constants, sizeof s_vc_last)) {
        if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_vc_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, p->constants, sizeof s_vc_last);
            ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_vc_cb, 0);
            memcpy(s_vc_last, p->constants, sizeof s_vc_last);
            s_vc_valid = 1;
        }
    }
    memset(&vp, 0, sizeof vp);
    vp.in_base = s_vin_pos % s_vin_part; vp.in_n = nin;
    vp.aa[0] = p->aa[0]; vp.aa[1] = p->aa[1];
    vp.fog_en = p->fog_enable; vp.fog_mode = p->fog_mode;
    vp.fog_p[0] = p->fog_param[0]; vp.fog_p[1] = p->fog_param[1];
    vp.tsc[0] = p->tex_scale[0]; vp.tsc[1] = p->tex_scale[1];
    vp.near_on = p->near_z; vp.z_near = p->z_near;
    if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_vp_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, &vp, sizeof vp);
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_vp_cb, 0);
    }

    {
        ID3D11Buffer *cbs[2];
        cbs[0] = s_vc_cb; cbs[1] = s_vp_cb;
        ID3D11DeviceContext_IASetInputLayout(s_ctx, NULL);
        ID3D11DeviceContext_IASetIndexBuffer(s_ctx, s_vib, DXGI_FORMAT_R32_UINT, 0);
        ID3D11DeviceContext_VSSetShader(s_ctx, vs, NULL, 0);
        ID3D11DeviceContext_VSSetConstantBuffers(s_ctx, 2, 2, cbs);
        ID3D11DeviceContext_VSSetShaderResources(s_ctx, 0, 1, &s_vin_srv[s_vin_pos / s_vin_part]);
        if (poster_tex(s_tex_hash) && cm == 0) {
            /* a two-sided poster: the printed side (back by the game's
             * winding) nudged forward, the other side (the sign's grey back)
             * as the game has it (be_draw) */
            ID3D11DeviceContext_RSSetState(s_ctx, s_rs_cull_poster[1][ccw]);
            ID3D11DeviceContext_DrawIndexed(s_ctx, p->index_count, s_vib_pos, 0);
            ID3D11DeviceContext_RSSetState(s_ctx, s_rs_cull[2][ccw]);
        } else
            ID3D11DeviceContext_RSSetState(s_ctx, poster_tex(s_tex_hash) ? s_rs_cull_poster[cm][ccw] : s_rs_cull[cm][ccw]);
        ID3D11DeviceContext_DrawIndexed(s_ctx, p->index_count, s_vib_pos, 0);
    }
    s_vin_pos += rows;
    s_vib_pos += p->index_count;
    return 1;
}

/* The presented frame (host size, so wide under Hor+) as a top-down 32-bit
 * BMP. Written to file.tmp first and moved over file, so a reader never sees
 * half of one. */
static void save_bmp(Target *t, const char *file)
{
    static ID3D11Texture2D *stage;
    static UINT sw, sh;
    D3D11_MAPPED_SUBRESOURCE m;
    if (!t) return;
    if (!stage || sw != t->hw || sh != t->hh) {
        D3D11_TEXTURE2D_DESC td;
        if (stage) { ID3D11Texture2D_Release(stage); stage = NULL; }
        memset(&td, 0, sizeof td);
        td.Width = t->hw; td.Height = t->hh; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &stage))) { stage = NULL; return; }
        sw = t->hw; sh = t->hh;
    }
    ID3D11DeviceContext_CopyResource(s_ctx, (ID3D11Resource *)stage, (ID3D11Resource *)t->tex);
    if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)stage, 0, D3D11_MAP_READ, 0, &m))) {
        char tmp[MAX_PATH];
        FILE *f;
        snprintf(tmp, sizeof tmp, "%s.tmp", file);
        if ((f = fopen(tmp, "wb")) != NULL) {
            uint32_t row = sw * 4, size = 54 + row * sh, y;
            unsigned char h[54];
            memset(h, 0, sizeof h);
            h[0] = 'B'; h[1] = 'M';
            memcpy(h + 2, &size, 4);
            h[10] = 54; h[14] = 40;
            memcpy(h + 18, &sw, 4);
            { int32_t neg = -(int32_t)sh; memcpy(h + 22, &neg, 4); }   /* top-down */
            h[26] = 1; h[28] = 32;
            fwrite(h, 1, 54, f);
            for (y = 0; y < sh; y++)
                fwrite((unsigned char *)m.pData + (size_t)y * m.RowPitch, 1, row, f);
            fclose(f);
            MoveFileExA(tmp, file, MOVEFILE_REPLACE_EXISTING);
        }
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)stage, 0);
    }
}

/* Debug: AM_CAPTURE=1 makes the Delete key (with the game's window in
 * front) or RB on the first controller (which the game then no longer
 * sees) save into captures\ next to the exe: cap_NNN.txt, the draw log of the last
 * CAP_FRAMES frames (every perspective draw with its matrix rows and the
 * widescreen verdict draw_proj_k gave it, every draw projected on the CPU with
 * where it lands, its depth and its squeeze), oldest first, and cap_NNN.bmp,
 * the last of those frames as shown. The game's log is flushed too. */
#include <xinput.h>
#ifdef AM_INPUT_SDL3
extern DWORD sdl3pad_get_state(DWORD port, XINPUT_STATE *st);
#define CAP_PAD_GET sdl3pad_get_state
#else
#define CAP_PAD_GET XInputGetState
#endif
extern volatile WORD g_xbox_pad_hidden;   /* xinput_device.c: buttons the game does not see */
static void capture_flip(Target *t)
{
    static int on = -1, was_down;
    static unsigned num, frame;
    static char dir[MAX_PATH];
    int down;
    if (on < 0) {
        const char *e = getenv("AM_CAPTURE");
        on = e && e[0] == '1';
        if (on) {
            char *slash;
            GetModuleFileNameA(NULL, dir, sizeof dir);
            if ((slash = strrchr(dir, '\\')) != NULL) *slash = 0;
            strncat(dir, "\\captures", sizeof dir - strlen(dir) - 1);
            s_cap = 1;
            g_xbox_pad_hidden |= XINPUT_GAMEPAD_RIGHT_SHOULDER;   /* RB is the capture's, not the game's */
            s_cap_len[s_cap_cur] = 0;
            cap_printf("## frame %u\n", frame);
        }
    }
    if (!on) return;
    cap_printf("# end of frame %u: %u draws\n", frame, s_cap_draw);
#ifdef _WIN32
    {
        HWND fg = GetForegroundWindow();
        DWORD pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &pid);
        down = pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_DELETE) & 0x8000);
    }
#else
    down = s_win && SDL_GetKeyboardFocus() == s_win && SDL_GetKeyboardState(NULL)[SDL_SCANCODE_DELETE];
#endif
    {   /* or RB on the first controller */
        XINPUT_STATE st;
        memset(&st, 0, sizeof st);
        if (CAP_PAD_GET(0, &st) == ERROR_SUCCESS && (st.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER)) down = 1;
    }
    {   /* or AM_CAPTURE_REQ=<file>: the file appearing (it is deleted), for a remote test run */
        static const char *req = (const char *)-1;
        if (req == (const char *)-1) req = getenv("AM_CAPTURE_REQ");
        if (req && *req && GetFileAttributesA(req) != INVALID_FILE_ATTRIBUTES && DeleteFileA(req)) down = 1;
    }
    if (down && !was_down) {
        char base[MAX_PATH], txt[MAX_PATH], bmp[MAX_PATH];
        WIN32_FIND_DATAA fd;
        HANDLE h;
        FILE *f;
        unsigned k;
        CreateDirectoryA(dir, NULL);
        do {                            /* the first number not used yet */
            snprintf(base, sizeof base, "%s\\cap_%03u", dir, ++num);
            snprintf(txt, sizeof txt, "%s.txt", base);
            h = FindFirstFileA(txt, &fd);
            if (h != INVALID_HANDLE_VALUE) FindClose(h);
        } while (h != INVALID_HANDLE_VALUE);
        if ((f = fopen(txt, "wb")) != NULL) {
            fprintf(f, "# capture: wide aspect %.4f, hor+ k %.4f, shown %ux%u; the last %u frames, the screenshot is the last\n",
                    am_d3d11_wide_aspect(), s_hp_k, t ? t->hw : 0, t ? t->hh : 0, CAP_FRAMES);
            fprintf(f, "# program draws: n verdict facing(0 general, 1 camera-facing, 3 solved; +4 copied from the draw before, +8 told by depth) a verts surface consts x y w, then its z row\n");
            fprintf(f, "# CPU draws: n CPU hp_k (1 = not squeezed) scene(copied verdict) verts surface x y rhw(lo..hi) z(at those) tex\n");
            fprintf(f, "# zscale %.9g\n", s_zscale);
            for (k = 0; k < PROJ_NOTES; k++)
                fprintf(f, "# projection note %u: sx %.9g kind %ld | depth q %.9g near %.9g kind %ld built %ld frames ago\n", k,
                        s_note_sx[k], (long)s_note_kind[k], s_dnote_q[k], s_dnote_n[k], (long)s_dnote_kind[k],
                        (long)(s_flips - s_dnote_flip[k]));
            for (k = 1; k <= CAP_FRAMES; k++) {
                unsigned c = (s_cap_cur + k) % CAP_FRAMES;
                if (s_cap_buf[c] && s_cap_len[c]) fwrite(s_cap_buf[c], 1, s_cap_len[c], f);
            }
            fclose(f);
        }
        snprintf(bmp, sizeof bmp, "%s.bmp", base);
        save_bmp(t, bmp);
        fprintf(stderr, "[CAPTURE] %s.bmp / .txt\n", base);
        fflush(stderr);
    }
    was_down = down;
    s_cap_cur = (s_cap_cur + 1) % CAP_FRAMES;
    s_cap_len[s_cap_cur] = 0;
    s_cap_draw = 0;
    cap_printf("## frame %u\n", ++frame);
}

/* Debug: AM_SHOT_DIR=<dir> writes the presented frame to <dir>\latest.bmp
 * every AM_SHOT_EVERY flips (default 30), for checking a run without looking
 * at the window. AM_SHOT_KEEP=1 also keeps each as shot_<flip>.bmp. Off
 * unless set. */
static void shot_maybe(Target *t)
{
    static int every = -1, keep;
    static char dir[MAX_PATH], keepf[MAX_PATH];
    static unsigned n;
    char file[MAX_PATH];
    InterlockedIncrement(&s_flips);
    s_frame_wide_prev = s_frame_wide;
    s_frame_wide = 0;
    capture_flip(t);
    am_wheel_frame();
    if (every < 0) {
        const char *d = getenv("AM_SHOT_DIR"), *e = getenv("AM_SHOT_EVERY"), *k = getenv("AM_SHOT_KEEP");
        every = 0;
        keep = k && k[0] == '1' && !k[1];
        if (k && !keep && k[0] && k[0] != '0') snprintf(keepf, sizeof keepf, "%s", k);   /* a file: keep while it exists */
        if (d && *d) {
            CreateDirectoryA(d, NULL);
            snprintf(dir, sizeof dir, "%s", d);
            every = e ? atoi(e) : 30;
            if (every < 1) every = 1;
        }
    }
    if (!every || !t || ++n % (unsigned)every) return;
    snprintf(file, sizeof file, "%s\\latest.bmp", dir);
    save_bmp(t, file);
    if (keep || (keepf[0] && GetFileAttributesA(keepf) != INVALID_FILE_ATTRIBUTES)) {
        char kept[MAX_PATH];
        snprintf(kept, sizeof kept, "%s\\shot_%06u.bmp", dir, n);
        CopyFileA(file, kept, FALSE);
    }
}

/* AM_PACE_LOG=1: frame pacing each second on stderr. The flip intervals in
 * host time, and from the swap chain's statistics the display's refreshes,
 * how many of our frames reached the screen, and how many refreshes showed
 * no new frame (a repeat: the stutter a 60 fps game shows on a 60 Hz
 * display). */
static int s_pace_on;                  /* AM_PACE_LOG, once the first flip has read it */
static LONGLONG s_pace_busy;           /* QPC ticks inside the back end since the last flip */
static unsigned s_pace_draws;

static void pace_log(void)
{
    static int on = -1;
    static LARGE_INTEGER freq, last;
    static unsigned issued, hist[6];
    static UINT pc0, rc0;
    static LONGLONG q0;
    static DWORD t0;
    static unsigned up0, vc0;
    static double upms0;
    LARGE_INTEGER now;
    DXGI_FRAME_STATISTICS st;

    if (on < 0) {
        const char *e = getenv("AM_PACE_LOG");
        on = e && e[0] && e[0] != '0';
        QueryPerformanceFrequency(&freq);
        s_pace_on = on;
    }
    if (!on) return;
    QueryPerformanceCounter(&now);
    if (last.QuadPart) {
        double ms = (double)(now.QuadPart - last.QuadPart) * 1000.0 / (double)freq.QuadPart;
        hist[ms < 14.0 ? 0 : ms < 19.0 ? 1 : ms < 24.0 ? 2 : ms < 30.0 ? 3 : ms < 40.0 ? 4 : 5]++;
        if (ms >= 60.0) {   /* AM_HITCH_PROFILE (am_profiler.c) */
            extern void am_hitch_report(LONGLONG from, LONGLONG to, double ms);
            am_hitch_report(last.QuadPart, now.QuadPart, ms);
        }
        if (ms >= 30.0)     /* a hitch: what this frame did besides drawing */
            fprintf(stderr, "[PACE] hitch %.1f ms at t=%lu ms: %u draws, %.1f ms drawing, %u tex uploads (%.1f ms), %u programs compiled\n",
                    ms, (unsigned long)GetTickCount(), s_pace_draws,
                    (double)s_pace_busy * 1000.0 / (double)freq.QuadPart,
                    s_st_uploads - up0, s_st_upload_ms - upms0, (unsigned)s_st_vsh_compiled - vc0);
        if (ms >= 30.0 && s_adapter3) {   /* near the budget, Windows moves memory about */
            DXGI_QUERY_VIDEO_MEMORY_INFO lo, nl;
            if (SUCCEEDED(IDXGIAdapter3_QueryVideoMemoryInfo(s_adapter3, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &lo)) &&
                SUCCEEDED(IDXGIAdapter3_QueryVideoMemoryInfo(s_adapter3, 0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nl)))
                fprintf(stderr, "[PACE]   video memory: local %u of %u MB budget, shared %u of %u MB\n",
                        (unsigned)(lo.CurrentUsage >> 20), (unsigned)(lo.Budget >> 20),
                        (unsigned)(nl.CurrentUsage >> 20), (unsigned)(nl.Budget >> 20));
        }
    }
    up0 = s_st_uploads; upms0 = s_st_upload_ms; vc0 = (unsigned)s_st_vsh_compiled;
    s_pace_busy = 0; s_pace_draws = 0;
    last = now;
    issued++;
    if (!t0) t0 = GetTickCount();
    if (GetTickCount() - t0 < 1000) return;
    t0 = GetTickCount();
    memset(&st, 0, sizeof st);
    if (SUCCEEDED(IDXGISwapChain_GetFrameStatistics(s_swap, &st)) && st.SyncRefreshCount) {
        if (rc0) {
            UINT refreshes = st.SyncRefreshCount - rc0, shown = st.PresentCount - pc0;
            double hz = st.SyncQPCTime.QuadPart > q0
                ? refreshes * (double)freq.QuadPart / (double)(st.SyncQPCTime.QuadPart - q0) : 0.0;
            fprintf(stderr, "[PACE] display %.3f Hz: %u refreshes, %u frames shown, %d repeats, %d dropped;"
                    " flips %u (ms <14 %u, 14-19 %u, 19-24 %u, 24-30 %u, 30-40 %u, >40 %u)\n",
                    hz, refreshes, shown, (int)refreshes - (int)shown, (int)issued - (int)shown,
                    issued, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5]);
        }
        rc0 = st.SyncRefreshCount; pc0 = st.PresentCount; q0 = st.SyncQPCTime.QuadPart;
    } else
        fprintf(stderr, "[PACE] no frame statistics; flips %u (ms <14 %u, 14-19 %u, 19-24 %u, 24-30 %u, 30-40 %u, >40 %u)\n",
                issued, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5]);
    issued = 0;
    memset(hist, 0, sizeof hist);
}

/* Render scale and Hor+ set every render target's host size: each is made
 * again at its new size, its picture stretched across (the blit the flip
 * uses), so what the game drew once and keeps sampling (menu art) stays.
 * Texture filtering is in the samplers: they are made again as used. */
static void live_apply(void)
{
    LONG want_scale = InterlockedExchange(&s_want_scale, 0), want_aniso = InterlockedExchange(&s_want_aniso, -1);
    int shape = InterlockedExchange(&s_want_shape, 0) != 0, i;
    if (want_aniso >= 0 && (unsigned)want_aniso != s_aniso) {
        for (i = 0; i < s_nsamps; i++) if (s_samps[i].st) ID3D11SamplerState_Release(s_samps[i].st);
        s_nsamps = 0;
        s_aniso = (unsigned)want_aniso;
        fprintf(stderr, "[D3D11] texture filtering: anisotropic %ux\n", s_aniso);
    }
    if (want_scale) s_scale_match = want_scale < 0;
    if (shape) {
        if (s_want_k == s_hp_k) shape = 0;
        else s_hp_k = s_want_k;
    }
    if (s_scale_match && (want_scale || shape)) want_scale = (LONG)(match_scale() * 10.0 + 0.5);   /* the shape changes the fit */
    if ((!want_scale || want_scale == (LONG)(s_scale * 10.0 + 0.5)) && !shape) return;
    if (want_scale) s_scale = want_scale / 10.0;
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 0, NULL, NULL);
    s_bound = NULL;
    for (i = 0; i < MAX_TARGETS; i++) {
        Target *t = &s_targets[i], old = *t;
        D3D11_VIEWPORT vp;
        ID3D11ShaderResourceView *none = NULL;
        if (!old.tex) continue;
        memset(t, 0, sizeof *t);
        if (!target_alloc(t, old.w, old.h)) { memset(t, 0, sizeof *t); target_free(&old); continue; }
        t->color_va = old.color_va; t->last_used = old.last_used;
        t->gpu_frame = old.gpu_frame; t->cpu_frame = old.cpu_frame;
        t->guest_hash = old.guest_hash; t->hash_frame = old.hash_frame; t->hash_init = old.hash_init;
        t->draws_since_flip = old.draws_since_flip; t->sampled = old.sampled;
        ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &t->rtv, NULL);
        memset(&vp, 0, sizeof vp);
        vp.Width = (float)t->hw; vp.Height = (float)t->hh; vp.MaxDepth = 1.0f;
        ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
        ID3D11DeviceContext_IASetInputLayout(s_ctx, NULL);
        ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11DeviceContext_VSSetShader(s_ctx, s_blit_vs, NULL, 0);
        ID3D11DeviceContext_PSSetShader(s_ctx, s_blit_ps, NULL, 0);
        ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &old.srv);
        ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 1, &s_blit_sampler);
        ID3D11DeviceContext_RSSetState(s_ctx, s_rs);
        ID3D11DeviceContext_OMSetBlendState(s_ctx, NULL, NULL, 0xFFFFFFFF);
        ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, NULL, 0);
        ID3D11DeviceContext_Draw(s_ctx, 3, 0);
        ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &none);
        ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 0, NULL, NULL);
        target_free(&old);
    }
    fprintf(stderr, "[D3D11] render scale %gx, Hor+ %.3f: the render targets made again\n", s_scale, 1.0f / s_hp_k);
}

static void show_frame(int again);

/* The blit's vertex shader for the window. On Android the window's images can lie turned (am_vk.turn). */
static ID3D11VertexShader *window_vs(void)
{
#ifdef __ANDROID__
    extern int am11_window_turn(void);
    static ID3D11VertexShader *vs[4];
    static const char *const turn[4] = { "", "#define BLIT_TURN(p) float2((p).y, -(p).x)\n",
        "#define BLIT_TURN(p) float2(-(p).x, -(p).y)\n", "#define BLIT_TURN(p) float2(-(p).y, (p).x)\n" };
    int t = am11_window_turn() / 90;
    if (t > 0 && t < 4) {
        if (!vs[t]) {
            char pre[1024];
            ID3DBlob *b;
            snprintf(pre, sizeof pre, "%s%s", turn[t], s_generic_prefix);
            if ((b = compile_src(pre, "blit_vs", "vs_5_0"))) {
                ID3D11Device_CreateVertexShader(s_dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &vs[t]);
                ID3D10Blob_Release(b);
            }
        }
        if (vs[t]) return vs[t];
    }
#endif
    return s_blit_vs;
}
static void fps_count(void);
static void overlay_draw(int w, int h);

#ifdef _WIN32
/* The game steps once a frame shown, 60 a second: on a monitor that refreshes
 * less often (a 4K TV at 30 Hz) vsync would run the whole game slow, at half
 * speed there. Interval 0 alone does not help, nor does a third buffer: the
 * compositor still holds Present to the refresh. So there a frame the screen
 * has no room for is dropped (DO_NOT_WAIT), and the game goes on; no tearing.
 * AM_DISPLAY_HZ=<n> stands in for the monitor's rate (testing). */
static int s_slow_screen;

static void slow_screen_check(void)
{
    static UINT was;
    const char *e = getenv("AM_DISPLAY_HZ");
    MONITORINFOEXA mi;
    DEVMODEA dm;
    UINT hz = 0;
    if (!InterlockedExchange(&s_hz_stale, 0)) return;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    if (e && *e) hz = (UINT)atoi(e);
    else if (GetMonitorInfoA(MonitorFromWindow(s_hwnd, MONITOR_DEFAULTTOPRIMARY), (MONITORINFO *)&mi) &&
             EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm))
        hz = dm.dmDisplayFrequency;                      /* 0 or 1: "the default", not known; 59 is 59.94 */
    if (hz == was) return;
    was = hz;
    s_slow_screen = hz > 1 && hz < 59;
    fprintf(stderr, "[D3D11] monitor: %u Hz%s\n", hz,
            s_slow_screen ? ", slower than the game's 60: frames it has no room for are dropped" : "");
}
#else
#define s_slow_screen 0
#define slow_screen_check() ((void)0)
#endif

/* The resize the window asked for, before drawing into it. */
static void resize_now(void)
{
    slow_screen_check();
    if (!s_resize_pending) return;
    s_resize_pending = 0;
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 0, NULL, NULL);
    s_bound = NULL;
    if (s_back_rtv) { ID3D11RenderTargetView_Release(s_back_rtv); s_back_rtv = NULL; }
    IDXGISwapChain_ResizeBuffers(s_swap, 0, 0, 0, DXGI_FORMAT_UNKNOWN,
                                 s_tearing ? 2048u : 0u);
    make_back_rtv();
}

#ifndef _WIN32
static double skip_clock(clockid_t c)
{
    struct timespec ts;
    clock_gettime(c, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}
#endif

/* At every flip: whether the next frame is drawn. */
volatile unsigned am_steps, am_drawn;       /* the game's steps and the pictures drawn, for the log (am_android.c) */

static void frame_skip(void)
{
#ifndef _WIN32
    extern int am_overlay_open(void);
    extern double am_vk_blocked_ms(void);           /* vk/am_vk.c */
    extern void xbox_VblankCredit(uint32_t event, int on);
    static int mode = -1, on, slow, light, age, left, many, room = 6, room2 = 4;
    static double run, last_cpu, last_blk, start, cost, before, off_until, off_at, one_at;
    static unsigned flips, drawn;
    double now = skip_clock(CLOCK_MONOTONIC), cpu = skip_clock(CLOCK_THREAD_CPUTIME_ID), blk = am_vk_blocked_ms(), fps;
    int i, was = s_skip_now;

    for (i = 0; i < MAX_TARGETS; i++) {
        Target *t = &s_targets[i];
        if (t->clears_since_flip || t->draws_since_flip) t->fresh_run = t->fresh ? t->fresh_run + 1 : 0;
        t->clears_since_flip = 0; t->fresh = t->skipping = 0;
    }
    if (mode < 0) {
        const char *e = getenv("AM_FRAMESKIP");
#ifdef __ANDROID__
        mode = 2;
#else
        mode = 0;
#endif
        if (e && *e) mode = e[0] == '0' ? 0 : e[0] == '1' ? 1 : 2;
    }
    if (!mode) return;
    if (!was) {                                     /* what a drawn frame costs this thread */
        cost += cpu - last_cpu;
        /* the GPU's share, unless a lower render scale can still help it (scale_watch) */
#ifdef __ANDROID__
        if (!s_scale_match || s_scale < 1.5 || !s_in_race) cost += blk - last_blk;
#else
        if (!s_scale_match || s_scale <= 1.0) cost += blk - last_blk;
#endif
        drawn++;
    }
    last_cpu = cpu; last_blk = blk;
    flips++;
    if (am_overlay_open() || now - start > 1500.0) {   /* the menu, a pause, loading: start over */
        if (on) xbox_VblankCredit(0x0021F98Cu, 0);
        s_skip_now = on = slow = light = left = many = 0;
        start = now; flips = drawn = 0; cost = 0.0;
        return;
    }
    if (now - start >= 500.0) {
        double each = drawn ? cost / drawn : 0.0;
        fps = flips * 1000.0 / (now - start);
        if (mode == 1) on = 1;
        else if (!on) {
            slow = fps < 56.0 && each > 15.0 && now >= off_until ? slow + 1 : 0;
            if (slow >= (off_at > 0.0 && now - off_at < 20000.0 ? 1 : 2)) {
                on = 1; slow = light = age = many = 0; before = fps; run = 0.0;
                /* Needed again soon after it was turned off (room only because of it, or a race whose easy stretches
                 * are short): longer each time. */
                room = off_at > 0.0 && now - off_at < 20000.0 ? (room < 48 ? room * 2 : room) : 6;
                fprintf(stderr, "[D3D11] frame skip on: %.0f fps, a frame takes %.1f ms to draw\n", fps, each);
            }
        } else {
            /* Did it help? Asked once, in the first two seconds: later the scene is another one. */
            light = each < 13.5 ? light + 1 : 0;
            if (++age >= 2 && age <= 4) run += fps;
            /* Still short of the game's speed with every second frame left out: two of three, until there is room. */
            if (on == 1 && age > 4) {
                many = fps < 56.0 ? many + 1 : 0;
                if (many >= 2) {
                    room2 = one_at > 0.0 && now - one_at < 4000.0 ? (room2 < 64 ? room2 * 2 : room2) : 4;
                    on = 2; many = 0; fprintf(stderr, "[D3D11] frame skip: two of three, %.0f fps\n", fps);
                }
            } else if (on == 2) {
                many = each < 19.0 ? many + 1 : 0;
                if (many >= room2) { on = 1; many = 0; one_at = now; fprintf(stderr, "[D3D11] frame skip: every second, %.0f fps\n", fps); }
            }
            if (light >= room || (age == 4 && run / 3.0 < before * 1.05)) {
                on = 0;
                fprintf(stderr, "[D3D11] frame skip off: %.0f fps, a frame takes %.1f ms to draw%s\n", fps, each,
                        light >= room ? "" : ", it did not help");
                if (light < room) off_until = now + 8000.0;
                off_at = now;
                slow = light = 0;
            }
        }
        start = now; flips = drawn = 0; cost = 0.0;
    }
    left = was ? left + 1 : 0;
    s_skip_now = on && left < on;
    xbox_VblankCredit(0x0021F98Cu, on != 0);     /* the game's steps are counted, not each held to the next vblank (its event) */
#endif
}

static void be_flip(void)
{
    int i;
    if (!init()) return;
    {
        extern void am_hitch_flip_thread(void);
        am_hitch_flip_thread();
    }
    pump();
    live_apply();
    scale_watch();
#ifndef _WIN32
    if (s_away) return;
#endif
#ifdef __ANDROID__
    { extern void am_android_threads(void); am_android_threads(); }   /* which cores for the other threads */
#endif
    resize_now();
    if (!s_back_rtv) return;
    i = s_skip_now;
    am_steps++; am_drawn += !i;
    frame_skip();
    if (i && (!s_present || !s_present->draws_since_flip)) {      /* left out: the last picture stays */
        for (i = 0; i < MAX_TARGETS; i++) s_targets[i].draws_since_flip = 0;
        s_frame++;
        return;
    }

    /* A flip whose surface got no draws since the last flip would show a
     * cleared, empty frame: the occasional one-frame black flash seen in
     * races. Keep the previous image on screen instead (skip this Present). */
    if (s_present && !s_present->draws_since_flip && s_shown_once) {
        int i;
        s_st_held++;
        for (i = 0; i < MAX_TARGETS; i++) s_targets[i].draws_since_flip = 0;
        s_frame++;
        return;
    }
    show_frame(0);
    pace_log();
    am_texpack_frame();                       /* hi-res pack: a new frame's upload budget */
    {
        int i;
        for (i = 0; i < MAX_TARGETS; i++) s_targets[i].draws_since_flip = 0;
    }
    s_frame++;
    fps_count();
}

/* The border's strips, those before the game's picture or those over it (the
 * window's shaders and states are set). */
static void border_draw(const AmBorderStrip *b, int n, int over)
{
    int i;
    for (i = 0; i < n; i++) {
        D3D11_VIEWPORT v;
        if (b[i].over != over) continue;
        memset(&v, 0, sizeof v);
        v.TopLeftX = b[i].x; v.TopLeftY = b[i].y; v.Width = b[i].w; v.Height = b[i].h; v.MaxDepth = 1.0f;
        ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &v);
        ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &b[i].srv);
        ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 1, &s_blit_sampler);
        ID3D11DeviceContext_Draw(s_ctx, 3, 0);
    }
}

/* The frame (s_present) scaled into the window, the menu over it, presented.
 * again: the same frame once more (the game paused under the menu). */
static void show_frame(int again)
{
    static int movie;                         /* a movie is on screen, 4:3 with black beside it on a wide shape */
    RECT cr;
    D3D11_VIEWPORT vp;
    float black[4] = { 0, 0, 0, 1 };
    ID3D11ShaderResourceView *none = NULL;
    AmBorderStrip b[AM_BORDER_STRIPS];
    int nb = 0;

#ifdef _WIN32
    GetClientRect(s_hwnd, &cr);
#else
    {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(s_win, &pw, &ph);
        cr.left = cr.top = 0; cr.right = pw; cr.bottom = ph;
        s_pix_w = pw; s_pix_h = ph;
    }
#endif
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &s_back_rtv, NULL);
    s_bound = NULL;
    ID3D11DeviceContext_ClearRenderTargetView(s_ctx, s_back_rtv, black);

    if (s_present && cr.right > 0 && cr.bottom > 0) {
        /* AM_AA=smaa: the frame anti-aliased at its own size (am_smaa.c),
         * then scaled to the window like the plain one. */
        ID3D11ShaderResourceView *shown = am_smaa_apply(s_dev, s_ctx, s_present->srv, s_present->hw, s_present->hh);
        if (shown) {
            ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &s_back_rtv, NULL);
            s_bound = NULL;
        } else
            shown = s_present->srv;
        s_shown_once = 1;
        /* Fit the frame's own aspect: 4:3, or wider under Hor+ (the host
         * texture is hw/w wider than the 4:3 guest frame). */
        float ar = (4.0f / 3.0f) * ((float)s_present->hw / (float)s_present->w) / ((float)s_present->hh / (float)s_present->h);
        float W = (float)cr.right, H = (float)cr.bottom, w = W, h = W / ar;
        if (h > H) { h = H; w = H * ar; }
        memset(&vp, 0, sizeof vp);
        vp.TopLeftX = (W - w) * 0.5f; vp.TopLeftY = (H - h) * 0.5f;
        vp.Width = w; vp.Height = h; vp.MaxDepth = 1.0f;
        ID3D11DeviceContext_IASetInputLayout(s_ctx, NULL);
        ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11DeviceContext_VSSetShader(s_ctx, window_vs(), NULL, 0);
        ID3D11DeviceContext_PSSetShader(s_ctx, s_blit_ps, NULL, 0);
        ID3D11DeviceContext_RSSetState(s_ctx, s_rs);
        ID3D11DeviceContext_OMSetBlendState(s_ctx, NULL, NULL, 0xFFFFFFFF);
        ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, NULL, 0);
        /* AM_BORDER: a picture in the black spaces, the game's over its edges (am_border.c) */
        if (!again) movie = s_movie_frame == s_frame && s_sides_frame != s_frame;
        nb = am_border_strips(s_dev, cr.right, cr.bottom, vp.TopLeftX, vp.TopLeftY, w, h,
                              s_hp_k < 0.999f ? h * (4.0f / 3.0f) * FILL_ZOOM : 0.0f, movie, b);
        border_draw(b, nb, 0);
        ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
        ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &shown);
        ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 1,
            s_present_filter == 1 || !s_point_sampler ? &s_blit_sampler : &s_point_sampler);
        ID3D11DeviceContext_Draw(s_ctx, 3, 0);
        border_draw(b, nb, 1);
        ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &none);
        if (again) ;
        else if (shown != s_present->srv) {      /* the screenshot is what was shown */
            ID3D11Resource *res = NULL;
            Target shot = *s_present;
            ID3D11ShaderResourceView_GetResource(shown, &res);
            shot.tex = (ID3D11Texture2D *)res;
            shot_maybe(&shot);
            if (res) ID3D11Resource_Release(res);
        } else
            shot_maybe(s_present);
    }
    overlay_draw(cr.right, cr.bottom);
    if (s_slow_screen)                        /* slower than the game: don't wait for it */
        IDXGISwapChain_Present(s_swap, 0, 8u /* DXGI_PRESENT_DO_NOT_WAIT */);
    else if (s_vsync)                         /* AM_VSYNC: on the monitor's refresh */
        IDXGISwapChain_Present(s_swap, 1, 0);
    else
        IDXGISwapChain_Present(s_swap, 0, s_tearing ? 0x200u /* DXGI_PRESENT_ALLOW_TEARING */ : 0u);
}

/* The window title's frame rate, and the periodic statistics. */
static void fps_count(void)
{
    static DWORD fps_t0;
    static unsigned fps_frames;
    fps_frames++;
    if (!fps_t0) fps_t0 = GetTickCount();
    if (GetTickCount() - fps_t0 >= 1000) {
        char title[96];
#ifdef _WIN32
        snprintf(title, sizeof title, "Auto Modellista [D3D11] | FPS: %.1f",
#else
        snprintf(title, sizeof title, "Auto Modellista [Vulkan] | FPS: %.1f",
#endif
                 fps_frames * 1000.0 / (GetTickCount() - fps_t0));
        {
            LARGE_INTEGER a, z, f;
            QueryPerformanceCounter(&a);
#ifdef _WIN32
            SetWindowTextA(s_hwnd, title);
#elif !defined(__ANDROID__)
            SDL_SetWindowTitle(s_win, title);
#endif
            QueryPerformanceCounter(&z); QueryPerformanceFrequency(&f);
            if (s_pace_on && (z.QuadPart - a.QuadPart) * 1000 > f.QuadPart * 4)
                fprintf(stderr, "[PACE] window title took %.1f ms\n",
                        (double)(z.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart);
        }
        {   /* AM_FPS_LOG=1: the window title's rate on stderr each second, for
             * benchmarks over a fixed stretch (docs/PERFORMANCE.md) */
            static int on = -1;
            if (on < 0) { const char *e = getenv("AM_FPS_LOG"); on = e && e[0] && e[0] != '0'; }
            if (on)
                fprintf(stderr, "[FPS] %.1f\n", fps_frames * 1000.0 / (GetTickCount() - fps_t0));
        }
        {
            static int stats = -1; static unsigned tick;
            if (stats < 0) { const char *e = getenv("RECOMP_D3D11_STATS"); stats = !(e && e[0] == '0'); }
            if (stats && ++tick % 5 == 0) {
                int i, nt = 0;
                for (i = 0; i < MAX_TARGETS; i++) if (s_targets[i].tex) nt++;
                fprintf(stderr, "[D3D11] %u draws on the GPU's vertex path (%u programs compiled, %u failed)\n",
                        s_st_gpu_vsh, s_st_vsh_compiled, s_st_vsh_failed);
                s_st_gpu_vsh = 0;
                fprintf(stderr, "[D3D11] %u draws (%u combiner, %u fallback), textured %u/%u (rtt %u, self %u, guest %u), %u regrows,"
                        " %d targets, present 0x%08X %ux%u, %u empty flips held,"
                        " %u tex uploads (%.0f ms total, worst %.1f ms), %u evictions\n",
                        s_st_draws, s_st_rc, s_st_rc_skip, s_st_texok, s_st_texreq, s_st_rtt, s_st_rtt_self, s_st_rtt_guest, s_st_regrow, nt,
                        s_present ? s_present->color_va : 0,
                        s_present ? s_present->w : 0, s_present ? s_present->h : 0, s_st_held,
                        s_st_uploads, s_st_upload_ms, s_st_upload_max_ms, s_st_evicts);
                am_texdump_report();
                am_texpack_report();
                s_st_uploads = s_st_evicts = 0; s_st_upload_ms = s_st_upload_max_ms = 0.0;
                s_st_draws = s_st_texreq = s_st_texok = s_st_rtt = s_st_rtt_self = s_st_rtt_guest = s_st_regrow = s_st_rc = s_st_rc_skip = s_st_held = 0;
            }
        }
        fps_t0 = GetTickCount();
        fps_frames = 0;
    }
}

#ifdef _WIN32
static void overlay_draw(int w, int h) { (void)w; (void)h; }   /* the menu is a window of its own */
#else
/* ---- Linux: the Esc and F1 menus' picture over the frame (am_overlay.c) ---- */
static pthread_mutex_t s_ov_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned int *s_ov_px;
static int s_ov_w, s_ov_h, s_ov_tw, s_ov_th;
static ID3D11Texture2D *s_ov_tex;
static ID3D11ShaderResourceView *s_ov_srv;
static ID3D11BlendState *s_ov_blend;
static ID3D11PixelShader *s_ov_ps;

/* The menu's thread: a new picture (premultiplied 0xAARRGGBB), or NULL: none. */
void am_d3d11_overlay_set(const unsigned int *px, int w, int h)
{
    pthread_mutex_lock(&s_ov_lock);
    if (!px || w <= 0 || h <= 0) s_ov_on = 0;
    else {
        if (w * h != s_ov_w * s_ov_h || !s_ov_px) {
            free(s_ov_px);
            s_ov_px = (unsigned int *)malloc((size_t)w * h * 4);
        }
        if (s_ov_px) {
            memcpy(s_ov_px, px, (size_t)w * h * 4);
            s_ov_w = w; s_ov_h = h;
            s_ov_on = 1;
        }
    }
    s_ov_new = 1;
    pthread_mutex_unlock(&s_ov_lock);
}

#ifdef __ANDROID__
#include "android/am_touch.h"
/* The on-screen controls, each a small picture of its own: a whole screen of blending would cost battery. The overlay's
 * shader and blending are set. */
static void touch_draw(const AmTouchPiece *p, int n)
{
    static ID3D11ShaderResourceView *srv[AM_TOUCH_IDS][AM_TP_LOOKS];
    static int size[AM_TOUCH_IDS][AM_TP_LOOKS];
    ID3D11ShaderResourceView *none = NULL;
    int i;
    for (i = 0; i < n; i++) {
        int id = p[i].id, dn = p[i].look, z = (int)p[i].w;
        D3D11_VIEWPORT vp;
        if (z < 8) continue;
        if (size[id][dn] != z) {
            D3D11_TEXTURE2D_DESC td;
            D3D11_SUBRESOURCE_DATA sd;
            ID3D11Texture2D *t = NULL;
            unsigned int *px = (unsigned int *)malloc((size_t)z * z * 4);
            if (!px) continue;
            am_touch_picture(id, dn, px, z);
            if (srv[id][dn]) { ID3D11ShaderResourceView_Release(srv[id][dn]); srv[id][dn] = NULL; }
            memset(&td, 0, sizeof td); memset(&sd, 0, sizeof sd);
            td.Width = td.Height = (UINT)z; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            sd.pSysMem = px; sd.SysMemPitch = (UINT)z * 4;
            if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, &sd, &t))) {
                ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)t, NULL, &srv[id][dn]);
                ID3D11Texture2D_Release(t);
            }
            size[id][dn] = z;
            free(px);
        }
        if (!srv[id][dn]) continue;
        memset(&vp, 0, sizeof vp);
        vp.TopLeftX = p[i].x; vp.TopLeftY = p[i].y; vp.Width = p[i].w; vp.Height = p[i].h; vp.MaxDepth = 1.0f;
        ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
        ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &srv[id][dn]);
        ID3D11DeviceContext_Draw(s_ctx, 3, 0);
        ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &none);
    }
}
#endif

static void overlay_draw(int w, int h)
{
    int on, touch = 0;
    D3D11_VIEWPORT vp;
    ID3D11ShaderResourceView *none = NULL;
#ifdef __ANDROID__
    AmTouchPiece piece[AM_TOUCH_IDS];
    extern int am_overlay_open(void);
    if (!am_overlay_open() || am_touch_editing()) touch = am_touch_pieces(piece, AM_TOUCH_IDS, w, h);
#endif
    if (!s_ov_on && !s_ov_new && !touch) return;
    if (!s_ov_ps) {
        ID3DBlob *b = compile("ov_ps", "ps_5_0");
        D3D11_BLEND_DESC bd;
        if (b) {
            ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &s_ov_ps);
            ID3D10Blob_Release(b);
        }
        memset(&bd, 0, sizeof bd);
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ID3D11Device_CreateBlendState(s_dev, &bd, &s_ov_blend);
        if (!s_ov_ps || !s_ov_blend) { fprintf(stderr, "[MENU] cannot draw the menu over the game\n"); s_ov_on = 0; return; }
    }
    pthread_mutex_lock(&s_ov_lock);
    on = s_ov_on;
    if (s_ov_new && on) {
        if (!s_ov_tex || s_ov_tw != s_ov_w || s_ov_th != s_ov_h) {
            D3D11_TEXTURE2D_DESC td;
            if (s_ov_srv) { ID3D11ShaderResourceView_Release(s_ov_srv); s_ov_srv = NULL; }
            if (s_ov_tex) { ID3D11Texture2D_Release(s_ov_tex); s_ov_tex = NULL; }
            memset(&td, 0, sizeof td);
            td.Width = (UINT)s_ov_w; td.Height = (UINT)s_ov_h; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &s_ov_tex)))
                ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)s_ov_tex, NULL, &s_ov_srv);
            s_ov_tw = s_ov_w; s_ov_th = s_ov_h;
        }
        if (s_ov_tex)
            ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)s_ov_tex, 0, NULL, s_ov_px,
                                                  (UINT)s_ov_w * 4, 0);
    }
    s_ov_new = 0;
    pthread_mutex_unlock(&s_ov_lock);
    on = on && s_ov_srv;
    if ((!on && !touch) || w <= 0 || h <= 0) return;
    memset(&vp, 0, sizeof vp);
    vp.Width = (float)w; vp.Height = (float)h; vp.MaxDepth = 1.0f;
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &s_back_rtv, NULL);
    s_bound = NULL;
    ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(s_ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(s_ctx, window_vs(), NULL, 0);
    ID3D11DeviceContext_PSSetShader(s_ctx, s_ov_ps, NULL, 0);
    ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 1, s_point_sampler ? &s_point_sampler : &s_blit_sampler);
    ID3D11DeviceContext_RSSetState(s_ctx, s_rs);
    ID3D11DeviceContext_OMSetBlendState(s_ctx, s_ov_blend, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, NULL, 0);
    if (on) {
        ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &s_ov_srv);
        ID3D11DeviceContext_Draw(s_ctx, 3, 0);
    }
#ifdef __ANDROID__
    touch_draw(piece, touch);
#endif
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &none);
    ID3D11DeviceContext_OMSetBlendState(s_ctx, NULL, NULL, 0xFFFFFFFF);
}

static void present_again(void)
{
    if (!s_ready) return;
    resize_now();
    if (!s_back_rtv) return;
    show_frame(1);
}
#endif

/* With AM_PACE_LOG, the time the back end spends on each frame's draws. */
static void be_draw_timed(const Nv2aSurface *s, const Nv2aBatch *b)
{
    LARGE_INTEGER a, z;
    if (!s_pace_on) { be_draw(s, b); return; }
    QueryPerformanceCounter(&a); be_draw(s, b); QueryPerformanceCounter(&z);
    s_pace_busy += z.QuadPart - a.QuadPart; s_pace_draws++;
}

static int be_draw_program_timed(const Nv2aSurface *s, const Nv2aBatch *b, const Nv2aProgramDraw *p)
{
    LARGE_INTEGER a, z;
    int r;
    if (!s_pace_on) return be_draw_program(s, b, p);
    QueryPerformanceCounter(&a); r = be_draw_program(s, b, p); QueryPerformanceCounter(&z);
    s_pace_busy += z.QuadPart - a.QuadPart; if (r) s_pace_draws++;
    return r;
}

static const Nv2aBackend s_backend = { be_clear, be_draw_timed, be_flip };

void am_d3d11_register(void)
{
    nv2a_backend_register(&s_backend);
    nv2a_backend_register_program(be_draw_program_timed);
    nv2a_backend_register_skip(skip_batch);
    fprintf(stderr, "[D3D11] back end registered (AM_D3D11=1)\n");
}
