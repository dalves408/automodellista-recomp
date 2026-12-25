/*
 * am_smaa.c - SMAA 1x anti-aliasing on the presented frame (AM_AA=smaa).
 *
 * SMAA (Jimenez et al., external/smaa, MIT licence) in its three passes:
 * colour edge detection, blending weights (with the precomputed area and
 * search textures), neighbourhood blending. It runs once per flip on the
 * frame the back end is about to present, at the size it was drawn (the
 * render scale included), before it is scaled to the window. The game's own
 * reads of its frames (frame copies, render-to-texture) see the unfiltered
 * frame, as the Xbox did.
 *
 * AM_AA=smaa (or smaa_ultra) is the Ultra preset: edge threshold 0.05, 32
 * search steps, 16 diagonal steps, corner rounding 25. smaa_high is the High
 * preset (0.1, 16, 8, 25), cheaper on a slow GPU.
 *
 * The shaders compile on a pool thread at the first flip; frames are shown
 * unfiltered until they are ready (about a second), so the flip never waits.
 */
#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../external/smaa/Textures/AreaTex.h"
#include "../external/smaa/Textures/SearchTex.h"
#include "smaa_hlsl.h"                  /* s_smaa_hlsl: external/smaa/SMAA.hlsl, made by CMake */

#include "am_smaa.h"

/* What SMAA.hlsl needs from us (SMAA_CUSTOM_SL: our own registers, so the
 * passes' bindings do not depend on which samplers each one uses), and the
 * three passes' entry points around its functions. */
static const char s_prefix[] =
    "cbuffer SmaaCB : register(b0) { float4 SMAA_RT_METRICS; };\n"
    "SamplerState LinearSampler : register(s0);\n"
    "SamplerState PointSampler : register(s1);\n"
    "#define SMAA_CUSTOM_SL 1\n"
    "#define SMAATexture2D(tex) Texture2D tex\n"
    "#define SMAATexturePass2D(tex) tex\n"
    "#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(LinearSampler, coord, 0)\n"
    "#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(PointSampler, coord, 0)\n"
    "#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(LinearSampler, coord, 0, offset)\n"
    "#define SMAASample(tex, coord) tex.Sample(LinearSampler, coord)\n"
    "#define SMAASamplePoint(tex, coord) tex.Sample(PointSampler, coord)\n"
    "#define SMAASampleOffset(tex, coord, offset) tex.Sample(LinearSampler, coord, offset)\n"
    "#define SMAA_FLATTEN [flatten]\n"
    "#define SMAA_BRANCH [branch]\n"
    "#define SMAAGather(tex, coord) tex.Gather(LinearSampler, coord, 0)\n";

static const char s_passes[] =
    "\n"
    "Texture2D t0 : register(t0);\n"
    "Texture2D t1 : register(t1);\n"
    "Texture2D t2 : register(t2);\n"
    "void fs_tri(uint id, out float4 pos, out float2 uv) {\n"
    "  uv = float2((id << 1) & 2, id & 2);\n"
    "  pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }\n"
    "struct VE { float4 pos : SV_Position; float2 uv : TEXCOORD0;\n"
    "            float4 o0 : TEXCOORD1; float4 o1 : TEXCOORD2; float4 o2 : TEXCOORD3; };\n"
    "VE edge_vs(uint id : SV_VertexID) {\n"
    "  VE o; float4 off[3]; fs_tri(id, o.pos, o.uv);\n"
    "  SMAAEdgeDetectionVS(o.uv, off); o.o0 = off[0]; o.o1 = off[1]; o.o2 = off[2]; return o; }\n"
    "float2 edge_ps(VE i) : SV_Target {\n"
    "  float4 off[3] = { i.o0, i.o1, i.o2 };\n"
    "  return SMAAColorEdgeDetectionPS(i.uv, off, t0); }\n"
    "struct VB { float4 pos : SV_Position; float2 uv : TEXCOORD0; float2 pix : TEXCOORD1;\n"
    "            float4 o0 : TEXCOORD2; float4 o1 : TEXCOORD3; float4 o2 : TEXCOORD4; };\n"
    "VB blend_vs(uint id : SV_VertexID) {\n"
    "  VB o; float4 off[3]; fs_tri(id, o.pos, o.uv);\n"
    "  SMAABlendingWeightCalculationVS(o.uv, o.pix, off); o.o0 = off[0]; o.o1 = off[1]; o.o2 = off[2]; return o; }\n"
    "float4 blend_ps(VB i) : SV_Target {\n"
    "  float4 off[3] = { i.o0, i.o1, i.o2 };\n"
    "  return SMAABlendingWeightCalculationPS(i.uv, i.pix, off, t0, t1, t2, float4(0, 0, 0, 0)); }\n"
    "struct VN { float4 pos : SV_Position; float2 uv : TEXCOORD0; float4 o : TEXCOORD1; };\n"
    "VN neigh_vs(uint id : SV_VertexID) {\n"
    "  VN o; fs_tri(id, o.pos, o.uv); SMAANeighborhoodBlendingVS(o.uv, o.o); return o; }\n"
    "float4 neigh_ps(VN i) : SV_Target {\n"
    "  return float4(SMAANeighborhoodBlendingPS(i.uv, i.o, t0, t1).rgb, 1); }\n";

enum { P_EDGE, P_BLEND, P_NEIGH, P_N };
static const char *const s_vs_entry[P_N] = { "edge_vs", "blend_vs", "neigh_vs" };
static const char *const s_ps_entry[P_N] = { "edge_ps", "blend_ps", "neigh_ps" };

static ID3D11Device        *s_dev;
static ID3D11DeviceContext *s_ctx;
static int s_mode = -1;                /* -1 unread, 0 off, 1 ultra, 2 high */
static volatile LONG s_state;          /* 0 not started, 1 compiling, 2 ready, 3 failed */
static ID3D11VertexShader *s_vs[P_N];
static ID3D11PixelShader  *s_ps[P_N];
static ID3D11Buffer *s_cb;
static ID3D11SamplerState *s_lin, *s_pt;
static ID3D11RasterizerState *s_rs;
static ID3D11ShaderResourceView *s_area, *s_search;

/* Per frame size: edges (RG8), weights (RGBA8), the result (BGRA8). */
static UINT s_w, s_h;
static ID3D11Texture2D *s_tex[3];
static ID3D11RenderTargetView *s_rtv[3];
static ID3D11ShaderResourceView *s_srv[3];

/* The menu (am_overlay.c): a new mode, taken at the next frame. */
static volatile LONG s_request = -1;

void am_smaa_request_mode(int mode)
{
    InterlockedExchange(&s_request, mode);
}

static void release_shaders(void)
{
    int i;
    for (i = 0; i < P_N; i++) {
        if (s_vs[i]) { ID3D11VertexShader_Release(s_vs[i]); s_vs[i] = NULL; }
        if (s_ps[i]) { ID3D11PixelShader_Release(s_ps[i]); s_ps[i] = NULL; }
    }
}

int am_smaa_mode(void)
{
    if (s_mode < 0) {
        const char *e = getenv("AM_AA");
        if (e && (!_stricmp(e, "smaa") || !_stricmp(e, "smaa_ultra") || !_stricmp(e, "ultra")))
            s_mode = 1;
        else if (e && (!_stricmp(e, "smaa_high") || !_stricmp(e, "high")))
            s_mode = 2;
        else
            s_mode = 0;
        if (s_mode)
            fprintf(stderr, "[D3D11] anti-aliasing: SMAA 1x, %s preset (AM_AA)\n", s_mode == 1 ? "Ultra" : "High");
    }
    return s_mode;
}

static ID3D11ShaderResourceView *lut(const void *bytes, UINT w, UINT h, UINT pitch, DXGI_FORMAT f)
{
    D3D11_TEXTURE2D_DESC td;
    D3D11_SUBRESOURCE_DATA sd;
    ID3D11Texture2D *t = NULL;
    ID3D11ShaderResourceView *v = NULL;
    memset(&td, 0, sizeof td);
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = f;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    sd.pSysMem = bytes; sd.SysMemPitch = pitch; sd.SysMemSlicePitch = 0;
    if (FAILED(ID3D11Device_CreateTexture2D(s_dev, &td, &sd, &t))) return NULL;
    ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)t, NULL, &v);
    ID3D11Texture2D_Release(t);
    return v;
}

static DWORD WINAPI compile_thread(LPVOID unused)
{
    const char *preset = s_mode == 2 ? "#define SMAA_PRESET_HIGH 1\n" : "#define SMAA_PRESET_ULTRA 1\n";
    size_t lp = strlen(preset), lx = strlen(s_prefix), lh = strlen(s_smaa_hlsl), ls = strlen(s_passes);
    char *src = (char *)malloc(lp + lx + lh + ls + 1);
    LARGE_INTEGER f, a, z;
    int i, ok = 1;
    (void)unused;
#ifdef __ANDROID__
    { extern void am_android_fast(void); am_android_fast(); }   /* not on the small cores */
#endif
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    if (!src) { InterlockedExchange(&s_state, 3); return 0; }
    memcpy(src, preset, lp); memcpy(src + lp, s_prefix, lx);
    memcpy(src + lp + lx, s_smaa_hlsl, lh); memcpy(src + lp + lx + lh, s_passes, ls + 1);
    for (i = 0; i < P_N && ok; i++) {
        int stage;
        for (stage = 0; stage < 2 && ok; stage++) {
            ID3DBlob *code = NULL, *err = NULL;
            HRESULT hr = D3DCompile(src, strlen(src), "SMAA.hlsl", NULL, NULL,
                                    stage ? s_ps_entry[i] : s_vs_entry[i], stage ? "ps_5_0" : "vs_5_0",
                                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
            if (FAILED(hr)) {
                fprintf(stderr, "[D3D11] SMAA %s did not compile: %s\n", stage ? s_ps_entry[i] : s_vs_entry[i],
                        err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "?");
                ok = 0;
            } else if (stage)
                ok = SUCCEEDED(ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code),
                                   ID3D10Blob_GetBufferSize(code), NULL, &s_ps[i]));
            else
                ok = SUCCEEDED(ID3D11Device_CreateVertexShader(s_dev, ID3D10Blob_GetBufferPointer(code),
                                   ID3D10Blob_GetBufferSize(code), NULL, &s_vs[i]));
            if (code) ID3D10Blob_Release(code);
            if (err) ID3D10Blob_Release(err);
        }
    }
    free(src);
    QueryPerformanceCounter(&z);
    fprintf(stderr, "[D3D11] SMAA shaders %s (%.0f ms)\n", ok ? "ready" : "failed; frames stay unfiltered",
            (double)(z.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart);
    InterlockedExchange(&s_state, ok ? 2 : 3);
    return 0;
}

static int start(void)
{
    D3D11_BUFFER_DESC bd;
    D3D11_SAMPLER_DESC sm;
    D3D11_RASTERIZER_DESC rd;
    HANDLE th;

    s_area = lut(areaTexBytes, AREATEX_WIDTH, AREATEX_HEIGHT, AREATEX_PITCH, DXGI_FORMAT_R8G8_UNORM);
    s_search = lut(searchTexBytes, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, SEARCHTEX_PITCH, DXGI_FORMAT_R8_UNORM);
    memset(&bd, 0, sizeof bd);
    bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Device_CreateBuffer(s_dev, &bd, NULL, &s_cb);
    memset(&sm, 0, sizeof sm);
    sm.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sm.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11Device_CreateSamplerState(s_dev, &sm, &s_lin);
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    ID3D11Device_CreateSamplerState(s_dev, &sm, &s_pt);
    memset(&rd, 0, sizeof rd);
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11Device_CreateRasterizerState(s_dev, &rd, &s_rs);
    if (!s_area || !s_search || !s_cb || !s_lin || !s_pt || !s_rs) return 0;
    th = CreateThread(NULL, 0, compile_thread, NULL, 0, NULL);
    if (!th) return 0;
    CloseHandle(th);
    return 1;
}

static void targets_free(void)
{
    int i;
    for (i = 0; i < 3; i++) {
        if (s_srv[i]) { ID3D11ShaderResourceView_Release(s_srv[i]); s_srv[i] = NULL; }
        if (s_rtv[i]) { ID3D11RenderTargetView_Release(s_rtv[i]); s_rtv[i] = NULL; }
        if (s_tex[i]) { ID3D11Texture2D_Release(s_tex[i]); s_tex[i] = NULL; }
    }
    s_w = s_h = 0;
}

static int targets_for(UINT w, UINT h)
{
    static const DXGI_FORMAT fmt[3] = { DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM };
    int i;
    if (w == s_w && h == s_h && s_tex[0]) return 1;
    targets_free();
    for (i = 0; i < 3; i++) {
        D3D11_TEXTURE2D_DESC td;
        memset(&td, 0, sizeof td);
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt[i];
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(ID3D11Device_CreateTexture2D(s_dev, &td, NULL, &s_tex[i]))
                || FAILED(ID3D11Device_CreateRenderTargetView(s_dev, (ID3D11Resource *)s_tex[i], NULL, &s_rtv[i]))
                || FAILED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)s_tex[i], NULL, &s_srv[i]))) {
            targets_free();
            return 0;
        }
    }
    s_w = w; s_h = h;
    return 1;
}

static void pass(int p, ID3D11ShaderResourceView *const *srv, UINT nsrv)
{
    static ID3D11ShaderResourceView *const none[3] = { NULL, NULL, NULL };
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &s_rtv[p], NULL);
    ID3D11DeviceContext_VSSetShader(s_ctx, s_vs[p], NULL, 0);
    ID3D11DeviceContext_PSSetShader(s_ctx, s_ps[p], NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, nsrv, srv);
    ID3D11DeviceContext_Draw(s_ctx, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 3, none);
}

ID3D11ShaderResourceView *am_smaa_apply(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                        ID3D11ShaderResourceView *color, UINT w, UINT h)
{
    D3D11_MAPPED_SUBRESOURCE m;
    D3D11_VIEWPORT vp;
    ID3D11SamplerState *smp[2];
    float zero[4] = { 0, 0, 0, 0 };

    if (s_request >= 0) {
        int want = (int)InterlockedExchange(&s_request, -1);
        am_smaa_mode();
        if (want != s_mode && s_state != 1) {     /* not while a compile is under way */
            if (s_state == 2 || s_state == 3) {   /* the other preset's shaders: build again */
                release_shaders();
                InterlockedExchange(&s_state, s_dev ? 4 : 0);
            }
            s_mode = want;
            fprintf(stderr, "[D3D11] anti-aliasing now %s\n", want == 0 ? "off" : want == 1 ? "SMAA Ultra" : "SMAA High");
        } else if (want != s_mode)
            InterlockedExchange(&s_request, want); /* try again next frame */
    }
    if (am_smaa_mode() == 0 || !color || !w || !h) return NULL;
    if (s_state == 4) {                           /* set up already: the shaders only */
        HANDLE th;
        InterlockedExchange(&s_state, 1);
        th = CreateThread(NULL, 0, compile_thread, NULL, 0, NULL);
        if (th) CloseHandle(th); else InterlockedExchange(&s_state, 3);
    }
    if (s_state == 0) {
        s_dev = dev; s_ctx = ctx;
        InterlockedExchange(&s_state, 1);
        if (!start()) {
            fprintf(stderr, "[D3D11] SMAA could not be set up; frames stay unfiltered\n");
            InterlockedExchange(&s_state, 3);
        }
    }
    if (s_state != 2 || !targets_for(w, h)) return NULL;

    if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        float *k = (float *)m.pData;
        k[0] = 1.0f / (float)w; k[1] = 1.0f / (float)h; k[2] = (float)w; k[3] = (float)h;
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_cb, 0);
    }
    memset(&vp, 0, sizeof vp);
    vp.Width = (float)w; vp.Height = (float)h; vp.MaxDepth = 1.0f;
    ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetState(s_ctx, s_rs);
    ID3D11DeviceContext_OMSetBlendState(s_ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(s_ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetConstantBuffers(s_ctx, 0, 1, &s_cb);
    ID3D11DeviceContext_PSSetConstantBuffers(s_ctx, 0, 1, &s_cb);
    smp[0] = s_lin; smp[1] = s_pt;
    ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 2, smp);

    /* The edge pass discards pixels with no edge, the weight pass those
     * the edges skip: both targets start each frame cleared. */
    ID3D11DeviceContext_ClearRenderTargetView(s_ctx, s_rtv[P_EDGE], zero);
    ID3D11DeviceContext_ClearRenderTargetView(s_ctx, s_rtv[P_BLEND], zero);
    {
        ID3D11ShaderResourceView *e[1], *b[3], *n[2];
        e[0] = color;
        pass(P_EDGE, e, 1);
        b[0] = s_srv[P_EDGE]; b[1] = s_area; b[2] = s_search;
        pass(P_BLEND, b, 3);
        n[0] = color; n[1] = s_srv[P_BLEND];
        pass(P_NEIGH, n, 2);
    }
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 0, NULL, NULL);
    return s_srv[P_NEIGH];
}
