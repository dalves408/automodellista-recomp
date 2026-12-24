/*
 * Auto Modellista, Linux: the part of Direct3D 11 the renderer uses,
 * implemented on Vulkan (src/vk/am_d3d11vk.c).
 *
 * d3d11_backend.c and am_smaa.c are written against D3D11's C interface
 * (ID3D11DeviceContext_Draw(ctx, ...) and so on). This header gives those
 * names to plain C functions, so the same renderer source builds on Windows
 * (real D3D11) and here (Vulkan). Only what the renderer calls is here; the
 * enum values match Microsoft's headers.
 *
 * d3d11_1.h, dxgi.h, dxgi1_6.h and d3dcompiler.h include this file.
 */
#ifndef AM_D3D11_SHIM_H
#define AM_D3D11_SHIM_H

#include <windows.h>
#include <stdint.h>
#include <float.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- objects ------------------------------------------------------------
 * Every object starts with AmObj (kind and reference count). Resources,
 * views and shaders each share one struct, so the casts the renderer makes
 * between ID3D11Texture2D, ID3D11Resource and so on are free. */
typedef struct AmObj AmObj;
typedef struct AmRes AmRes;
typedef struct AmView AmView;
typedef struct AmShader AmShader;
typedef struct AmLayout AmLayout;
typedef struct AmRaster AmRaster;
typedef struct AmBlend AmBlend;
typedef struct AmDepth AmDepth;
typedef struct AmSampler AmSampler;
typedef struct AmBlob AmBlob;
typedef struct AmDevice AmDevice;
typedef struct AmSwap AmSwap;

typedef AmRes    ID3D11Resource, ID3D11Texture2D, ID3D11Buffer;
typedef AmView   ID3D11View, ID3D11ShaderResourceView, ID3D11RenderTargetView, ID3D11DepthStencilView;
typedef AmShader ID3D11VertexShader, ID3D11PixelShader;
typedef AmLayout ID3D11InputLayout;
typedef AmRaster ID3D11RasterizerState;
typedef AmBlend  ID3D11BlendState;
typedef AmDepth  ID3D11DepthStencilState;
typedef AmSampler ID3D11SamplerState;
typedef AmBlob   ID3DBlob, ID3D10Blob;
typedef AmDevice ID3D11Device, ID3D11DeviceContext, ID3D11DeviceContext1;
typedef AmSwap   IDXGISwapChain;
typedef struct AmUnused IDXGIAdapter3, IDXGIAdapter1, ID3D11ClassInstance, ID3D11ClassLinkage, ID3DInclude;
/* declared by the renderer, used only on Windows */
typedef struct { int unused; } DXGI_SWAP_CHAIN_DESC, WNDCLASSA;

/* ---- enums ------------------------------------------------------------- */
typedef enum DXGI_FORMAT {
    DXGI_FORMAT_UNKNOWN = 0,
    DXGI_FORMAT_R32G32B32A32_FLOAT = 2,
    DXGI_FORMAT_R32G32_FLOAT = 16,
    DXGI_FORMAT_R8G8B8A8_UNORM = 28,
    DXGI_FORMAT_R8G8B8A8_UNORM_SRGB = 29,
    DXGI_FORMAT_R32_FLOAT = 41,
    DXGI_FORMAT_R32_UINT = 42,
    DXGI_FORMAT_D24_UNORM_S8_UINT = 45,
    DXGI_FORMAT_R8G8_UNORM = 49,
    DXGI_FORMAT_R16_UINT = 57,
    DXGI_FORMAT_R8_UNORM = 61,
    DXGI_FORMAT_BC1_UNORM = 71,
    DXGI_FORMAT_BC1_UNORM_SRGB = 72,
    DXGI_FORMAT_BC2_UNORM = 74,
    DXGI_FORMAT_BC2_UNORM_SRGB = 75,
    DXGI_FORMAT_BC3_UNORM = 77,
    DXGI_FORMAT_BC3_UNORM_SRGB = 78,
    DXGI_FORMAT_BC4_UNORM = 80,
    DXGI_FORMAT_BC5_UNORM = 83,
    DXGI_FORMAT_B8G8R8A8_UNORM = 87,
    DXGI_FORMAT_B8G8R8A8_UNORM_SRGB = 91,
    DXGI_FORMAT_BC6H_UF16 = 95,
    DXGI_FORMAT_BC7_UNORM = 98,
    DXGI_FORMAT_BC7_UNORM_SRGB = 99,
    DXGI_FORMAT_ASTC_4X4_UNORM = 134,   /* Android texture packs */
    DXGI_FORMAT_ASTC_5X5_UNORM = 142,
    DXGI_FORMAT_ASTC_6X6_UNORM = 150,
    DXGI_FORMAT_ASTC_8X8_UNORM = 162
} DXGI_FORMAT;

typedef enum D3D11_USAGE {
    D3D11_USAGE_DEFAULT = 0, D3D11_USAGE_IMMUTABLE = 1, D3D11_USAGE_DYNAMIC = 2, D3D11_USAGE_STAGING = 3
} D3D11_USAGE;
enum {
    D3D11_BIND_VERTEX_BUFFER = 0x1, D3D11_BIND_INDEX_BUFFER = 0x2, D3D11_BIND_CONSTANT_BUFFER = 0x4,
    D3D11_BIND_SHADER_RESOURCE = 0x8, D3D11_BIND_RENDER_TARGET = 0x20, D3D11_BIND_DEPTH_STENCIL = 0x40
};
enum { D3D11_CPU_ACCESS_WRITE = 0x10000, D3D11_CPU_ACCESS_READ = 0x20000 };
enum { D3D11_RESOURCE_MISC_GENERATE_MIPS = 0x1 };
typedef enum D3D11_MAP {
    D3D11_MAP_READ = 1, D3D11_MAP_WRITE = 2, D3D11_MAP_READ_WRITE = 3,
    D3D11_MAP_WRITE_DISCARD = 4, D3D11_MAP_WRITE_NO_OVERWRITE = 5
} D3D11_MAP;
enum { D3D11_CLEAR_DEPTH = 0x1, D3D11_CLEAR_STENCIL = 0x2 };

typedef enum D3D11_BLEND {
    D3D11_BLEND_ZERO = 1, D3D11_BLEND_ONE = 2, D3D11_BLEND_SRC_COLOR = 3, D3D11_BLEND_INV_SRC_COLOR = 4,
    D3D11_BLEND_SRC_ALPHA = 5, D3D11_BLEND_INV_SRC_ALPHA = 6, D3D11_BLEND_DEST_ALPHA = 7,
    D3D11_BLEND_INV_DEST_ALPHA = 8, D3D11_BLEND_DEST_COLOR = 9, D3D11_BLEND_INV_DEST_COLOR = 10,
    D3D11_BLEND_SRC_ALPHA_SAT = 11, D3D11_BLEND_BLEND_FACTOR = 14, D3D11_BLEND_INV_BLEND_FACTOR = 15
} D3D11_BLEND;
typedef enum D3D11_BLEND_OP {
    D3D11_BLEND_OP_ADD = 1, D3D11_BLEND_OP_SUBTRACT = 2, D3D11_BLEND_OP_REV_SUBTRACT = 3,
    D3D11_BLEND_OP_MIN = 4, D3D11_BLEND_OP_MAX = 5
} D3D11_BLEND_OP;
enum {
    D3D11_COLOR_WRITE_ENABLE_RED = 1, D3D11_COLOR_WRITE_ENABLE_GREEN = 2,
    D3D11_COLOR_WRITE_ENABLE_BLUE = 4, D3D11_COLOR_WRITE_ENABLE_ALPHA = 8,
    D3D11_COLOR_WRITE_ENABLE_ALL = 15
};
typedef enum D3D11_COMPARISON_FUNC {
    D3D11_COMPARISON_NEVER = 1, D3D11_COMPARISON_LESS = 2, D3D11_COMPARISON_EQUAL = 3,
    D3D11_COMPARISON_LESS_EQUAL = 4, D3D11_COMPARISON_GREATER = 5, D3D11_COMPARISON_NOT_EQUAL = 6,
    D3D11_COMPARISON_GREATER_EQUAL = 7, D3D11_COMPARISON_ALWAYS = 8
} D3D11_COMPARISON_FUNC;
typedef enum D3D11_DEPTH_WRITE_MASK { D3D11_DEPTH_WRITE_MASK_ZERO = 0, D3D11_DEPTH_WRITE_MASK_ALL = 1 } D3D11_DEPTH_WRITE_MASK;
typedef enum D3D11_STENCIL_OP {
    D3D11_STENCIL_OP_KEEP = 1, D3D11_STENCIL_OP_ZERO = 2, D3D11_STENCIL_OP_REPLACE = 3,
    D3D11_STENCIL_OP_INCR_SAT = 4, D3D11_STENCIL_OP_DECR_SAT = 5, D3D11_STENCIL_OP_INVERT = 6,
    D3D11_STENCIL_OP_INCR = 7, D3D11_STENCIL_OP_DECR = 8
} D3D11_STENCIL_OP;
typedef enum D3D11_FILL_MODE { D3D11_FILL_WIREFRAME = 2, D3D11_FILL_SOLID = 3 } D3D11_FILL_MODE;
typedef enum D3D11_CULL_MODE { D3D11_CULL_NONE = 1, D3D11_CULL_FRONT = 2, D3D11_CULL_BACK = 3 } D3D11_CULL_MODE;
typedef enum D3D11_FILTER {
    D3D11_FILTER_MIN_MAG_MIP_POINT = 0, D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT = 0x14,
    D3D11_FILTER_MIN_MAG_MIP_LINEAR = 0x15, D3D11_FILTER_ANISOTROPIC = 0x55
} D3D11_FILTER;
typedef enum D3D11_TEXTURE_ADDRESS_MODE {
    D3D11_TEXTURE_ADDRESS_WRAP = 1, D3D11_TEXTURE_ADDRESS_MIRROR = 2, D3D11_TEXTURE_ADDRESS_CLAMP = 3,
    D3D11_TEXTURE_ADDRESS_BORDER = 4
} D3D11_TEXTURE_ADDRESS_MODE;
typedef enum D3D11_PRIMITIVE_TOPOLOGY {
    D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED = 0, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST = 1,
    D3D11_PRIMITIVE_TOPOLOGY_LINELIST = 2, D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP = 3,
    D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST = 4, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP = 5
} D3D11_PRIMITIVE_TOPOLOGY;
typedef enum D3D11_SRV_DIMENSION { D3D11_SRV_DIMENSION_BUFFER = 1, D3D11_SRV_DIMENSION_TEXTURE2D = 4 } D3D11_SRV_DIMENSION;
typedef enum D3D11_FEATURE { D3D11_FEATURE_D3D11_OPTIONS = 7 } D3D11_FEATURE;
typedef enum D3D11_INPUT_CLASSIFICATION { D3D11_INPUT_PER_VERTEX_DATA = 0 } D3D11_INPUT_CLASSIFICATION;
#define D3D11_FLOAT32_MAX 3.402823466e+38f
#define D3D11_SDK_VERSION 7
#define D3DCOMPILE_OPTIMIZATION_LEVEL1 0
#define D3DCOMPILE_OPTIMIZATION_LEVEL3 (1 << 15)
#define DXGI_PRESENT_ALLOW_TEARING 0x200

/* ---- descriptions ------------------------------------------------------ */
typedef struct DXGI_SAMPLE_DESC { UINT Count, Quality; } DXGI_SAMPLE_DESC;
typedef struct D3D11_TEXTURE2D_DESC {
    UINT Width, Height, MipLevels, ArraySize;
    DXGI_FORMAT Format;
    DXGI_SAMPLE_DESC SampleDesc;
    D3D11_USAGE Usage;
    UINT BindFlags, CPUAccessFlags, MiscFlags;
} D3D11_TEXTURE2D_DESC;
typedef struct D3D11_BUFFER_DESC {
    UINT ByteWidth;
    D3D11_USAGE Usage;
    UINT BindFlags, CPUAccessFlags, MiscFlags, StructureByteStride;
} D3D11_BUFFER_DESC;
typedef struct D3D11_SUBRESOURCE_DATA { const void *pSysMem; UINT SysMemPitch, SysMemSlicePitch; } D3D11_SUBRESOURCE_DATA;
typedef struct D3D11_MAPPED_SUBRESOURCE { void *pData; UINT RowPitch, DepthPitch; } D3D11_MAPPED_SUBRESOURCE;
typedef struct D3D11_BOX { UINT left, top, front, right, bottom, back; } D3D11_BOX;
typedef RECT D3D11_RECT;
typedef struct D3D11_VIEWPORT { FLOAT TopLeftX, TopLeftY, Width, Height, MinDepth, MaxDepth; } D3D11_VIEWPORT;
typedef struct D3D11_SHADER_RESOURCE_VIEW_DESC {
    DXGI_FORMAT Format;
    D3D11_SRV_DIMENSION ViewDimension;
    union {
        struct { UINT FirstElement, NumElements; } Buffer;
        struct { UINT MostDetailedMip, MipLevels; } Texture2D;
    };
} D3D11_SHADER_RESOURCE_VIEW_DESC;
typedef struct D3D11_INPUT_ELEMENT_DESC {
    LPCSTR SemanticName;
    UINT SemanticIndex;
    DXGI_FORMAT Format;
    UINT InputSlot, AlignedByteOffset;
    D3D11_INPUT_CLASSIFICATION InputSlotClass;
    UINT InstanceDataStepRate;
} D3D11_INPUT_ELEMENT_DESC;
typedef struct D3D11_RENDER_TARGET_BLEND_DESC {
    BOOL BlendEnable;
    D3D11_BLEND SrcBlend, DestBlend;
    D3D11_BLEND_OP BlendOp;
    D3D11_BLEND SrcBlendAlpha, DestBlendAlpha;
    D3D11_BLEND_OP BlendOpAlpha;
    UINT8 RenderTargetWriteMask;
} D3D11_RENDER_TARGET_BLEND_DESC;
typedef struct D3D11_BLEND_DESC {
    BOOL AlphaToCoverageEnable, IndependentBlendEnable;
    D3D11_RENDER_TARGET_BLEND_DESC RenderTarget[8];
} D3D11_BLEND_DESC;
typedef struct D3D11_DEPTH_STENCILOP_DESC {
    D3D11_STENCIL_OP StencilFailOp, StencilDepthFailOp, StencilPassOp;
    D3D11_COMPARISON_FUNC StencilFunc;
} D3D11_DEPTH_STENCILOP_DESC;
typedef struct D3D11_DEPTH_STENCIL_DESC {
    BOOL DepthEnable;
    D3D11_DEPTH_WRITE_MASK DepthWriteMask;
    D3D11_COMPARISON_FUNC DepthFunc;
    BOOL StencilEnable;
    UINT8 StencilReadMask, StencilWriteMask;
    D3D11_DEPTH_STENCILOP_DESC FrontFace, BackFace;
} D3D11_DEPTH_STENCIL_DESC;
typedef struct D3D11_RASTERIZER_DESC {
    D3D11_FILL_MODE FillMode;
    D3D11_CULL_MODE CullMode;
    BOOL FrontCounterClockwise;
    INT DepthBias;
    FLOAT DepthBiasClamp, SlopeScaledDepthBias;
    BOOL DepthClipEnable, ScissorEnable, MultisampleEnable, AntialiasedLineEnable;
} D3D11_RASTERIZER_DESC;
typedef struct D3D11_SAMPLER_DESC {
    D3D11_FILTER Filter;
    D3D11_TEXTURE_ADDRESS_MODE AddressU, AddressV, AddressW;
    FLOAT MipLODBias;
    UINT MaxAnisotropy;
    D3D11_COMPARISON_FUNC ComparisonFunc;
    FLOAT BorderColor[4];
    FLOAT MinLOD, MaxLOD;
} D3D11_SAMPLER_DESC;
typedef struct D3D11_FEATURE_DATA_D3D11_OPTIONS {
    BOOL OutputMergerLogicOp, UAVOnlyRenderingForcedSampleCount, DiscardAPIsSeenByDriver,
         FlagsForUpdateAndCopySeenByDriver, ClearView, CopyWithOverlap, ConstantBufferPartialUpdate,
         ConstantBufferOffsetting, MapNoOverwriteOnDynamicConstantBuffer,
         MapNoOverwriteOnDynamicBufferSRV, MultisampleRTVWithForcedSampleCountOne,
         SAD4ShaderInstructions, ExtendedDoublesShaderInstructions, ExtendedResourceSharing;
} D3D11_FEATURE_DATA_D3D11_OPTIONS;
typedef struct DXGI_FRAME_STATISTICS {
    UINT PresentCount, PresentRefreshCount, SyncRefreshCount;
    LARGE_INTEGER SyncQPCTime, SyncGPUTime;
} DXGI_FRAME_STATISTICS;
typedef struct DXGI_QUERY_VIDEO_MEMORY_INFO {
    UINT64 Budget, CurrentUsage, AvailableForReservation, CurrentReservation;
} DXGI_QUERY_VIDEO_MEMORY_INFO;
enum { DXGI_MEMORY_SEGMENT_GROUP_LOCAL = 0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL = 1 };
extern const GUID IID_ID3D11Texture2D;

/* ---- the layer's own entry points --------------------------------------- */
typedef struct SDL_Window SDL_Window;
/* Vulkan up on an SDL window (made with SDL_WINDOW_VULKAN); the one device,
 * its immediate context, and the window's swap chain. */
HRESULT am11_create(SDL_Window *window, int vsync, ID3D11Device **dev, ID3D11DeviceContext **ctx,
                    IDXGISwapChain **swap);
/* The GPU's name and the Vulkan version in use, for the log. */
const char *am11_adapter_name(void);

ULONG   am11_AddRef(void *obj);
ULONG   am11_Release(void *obj);

HRESULT am11_CreateTexture2D(AmDevice *, const D3D11_TEXTURE2D_DESC *, const D3D11_SUBRESOURCE_DATA *, AmRes **);
HRESULT am11_CreateBuffer(AmDevice *, const D3D11_BUFFER_DESC *, const D3D11_SUBRESOURCE_DATA *, AmRes **);
HRESULT am11_CreateShaderResourceView(AmDevice *, AmRes *, const D3D11_SHADER_RESOURCE_VIEW_DESC *, AmView **);
HRESULT am11_CreateRenderTargetView(AmDevice *, AmRes *, const void *, AmView **);
HRESULT am11_CreateDepthStencilView(AmDevice *, AmRes *, const void *, AmView **);
HRESULT am11_CreateShader(AmDevice *, const void *code, SIZE_T len, int pixel, AmShader **);
HRESULT am11_CreateInputLayout(AmDevice *, const D3D11_INPUT_ELEMENT_DESC *, UINT, const void *, SIZE_T, AmLayout **);
HRESULT am11_CreateRasterizerState(AmDevice *, const D3D11_RASTERIZER_DESC *, AmRaster **);
HRESULT am11_CreateBlendState(AmDevice *, const D3D11_BLEND_DESC *, AmBlend **);
HRESULT am11_CreateDepthStencilState(AmDevice *, const D3D11_DEPTH_STENCIL_DESC *, AmDepth **);
HRESULT am11_CreateSamplerState(AmDevice *, const D3D11_SAMPLER_DESC *, AmSampler **);
HRESULT am11_CheckFeatureSupport(AmDevice *, D3D11_FEATURE, void *, UINT);

HRESULT am11_Map(AmDevice *, AmRes *, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE *);
void    am11_Unmap(AmDevice *, AmRes *, UINT);
void    am11_UpdateSubresource(AmDevice *, AmRes *, UINT, const D3D11_BOX *, const void *, UINT, UINT);
void    am11_GenerateMips(AmDevice *, AmView *);
void    am11_CopySubresourceRegion(AmDevice *, AmRes *dst, UINT, UINT x, UINT y, UINT z,
                                   AmRes *src, UINT, const D3D11_BOX *);
void    am11_CopyResource(AmDevice *, AmRes *dst, AmRes *src);
void    am11_OMSetRenderTargets(AmDevice *, UINT, AmView *const *, AmView *);
void    am11_RSSetViewports(AmDevice *, UINT, const D3D11_VIEWPORT *);
void    am11_RSSetScissorRects(AmDevice *, UINT, const D3D11_RECT *);
void    am11_RSSetState(AmDevice *, AmRaster *);
void    am11_OMSetBlendState(AmDevice *, AmBlend *, const FLOAT *, UINT);
void    am11_OMSetDepthStencilState(AmDevice *, AmDepth *, UINT);
void    am11_SetShader(AmDevice *, int pixel, AmShader *);
void    am11_SetShaderResources(AmDevice *, int pixel, UINT, UINT, AmView *const *);
void    am11_SetSamplers(AmDevice *, int pixel, UINT, UINT, AmSampler *const *);
void    am11_SetConstantBuffers(AmDevice *, int pixel, UINT, UINT, AmRes *const *);
void    am11_IASetInputLayout(AmDevice *, AmLayout *);
void    am11_IASetVertexBuffers(AmDevice *, UINT, UINT, AmRes *const *, const UINT *, const UINT *);
void    am11_IASetIndexBuffer(AmDevice *, AmRes *, DXGI_FORMAT, UINT);
void    am11_IASetPrimitiveTopology(AmDevice *, D3D11_PRIMITIVE_TOPOLOGY);
void    am11_Draw(AmDevice *, UINT, UINT);
void    am11_DrawIndexed(AmDevice *, UINT, UINT, INT);
void    am11_ClearRenderTargetView(AmDevice *, AmView *, const FLOAT[4]);
void    am11_ClearView(AmDevice *, AmView *, const FLOAT[4], const D3D11_RECT *, UINT);
void    am11_ClearDepthStencilView(AmDevice *, AmView *, UINT, FLOAT, UINT8);
void    am11_GetResource(AmView *, AmRes **);

HRESULT am11_Present(AmSwap *, UINT sync, UINT flags);
HRESULT am11_ResizeBuffers(AmSwap *);
HRESULT am11_GetBuffer(AmSwap *, AmRes **);
HRESULT am11_GetFrameStatistics(AmSwap *, DXGI_FRAME_STATISTICS *);

HRESULT am11_D3DCompile(const void *src, SIZE_T len, LPCSTR name, const void *defines, void *include,
                        LPCSTR entry, LPCSTR target, UINT flags1, UINT flags2, AmBlob **code, AmBlob **err);
void   *am11_BlobPointer(AmBlob *);
SIZE_T  am11_BlobSize(AmBlob *);

/* ---- the COM names ------------------------------------------------------ */
#define AM11_RELEASE(p) am11_Release((void *)(p))
#define ID3D11Resource_Release(p)            AM11_RELEASE(p)
#define ID3D11Texture2D_Release(p)           AM11_RELEASE(p)
#define ID3D11Buffer_Release(p)              AM11_RELEASE(p)
#define ID3D11View_Release(p)                AM11_RELEASE(p)
#define ID3D11ShaderResourceView_Release(p)  AM11_RELEASE(p)
#define ID3D11RenderTargetView_Release(p)    AM11_RELEASE(p)
#define ID3D11DepthStencilView_Release(p)    AM11_RELEASE(p)
#define ID3D11VertexShader_Release(p)        AM11_RELEASE(p)
#define ID3D11PixelShader_Release(p)         AM11_RELEASE(p)
#define ID3D11InputLayout_Release(p)         AM11_RELEASE(p)
#define ID3D11RasterizerState_Release(p)     AM11_RELEASE(p)
#define ID3D11BlendState_Release(p)          AM11_RELEASE(p)
#define ID3D11DepthStencilState_Release(p)   AM11_RELEASE(p)
#define ID3D11SamplerState_Release(p)        AM11_RELEASE(p)
#define ID3D10Blob_Release(p)                AM11_RELEASE(p)
#define ID3D11ShaderResourceView_AddRef(p)   am11_AddRef((void *)(p))
#define ID3D11ShaderResourceView_GetResource(v, r) am11_GetResource((v), (r))
#define ID3D10Blob_GetBufferPointer(b)       am11_BlobPointer(b)
#define ID3D10Blob_GetBufferSize(b)          am11_BlobSize(b)

#define ID3D11Device_CreateTexture2D(d, a, b, c)              am11_CreateTexture2D((d), (a), (b), (c))
#define ID3D11Device_CreateBuffer(d, a, b, c)                 am11_CreateBuffer((d), (a), (b), (c))
#define ID3D11Device_CreateShaderResourceView(d, r, a, v)     am11_CreateShaderResourceView((d), (r), (a), (v))
#define ID3D11Device_CreateRenderTargetView(d, r, a, v)       am11_CreateRenderTargetView((d), (r), (a), (v))
#define ID3D11Device_CreateDepthStencilView(d, r, a, v)       am11_CreateDepthStencilView((d), (r), (a), (v))
#define ID3D11Device_CreateVertexShader(d, c, n, l, s)        am11_CreateShader((d), (c), (n), 0, (s))
#define ID3D11Device_CreatePixelShader(d, c, n, l, s)         am11_CreateShader((d), (c), (n), 1, (s))
#define ID3D11Device_CreateInputLayout(d, e, n, c, l, o)      am11_CreateInputLayout((d), (e), (n), (c), (l), (o))
#define ID3D11Device_CreateRasterizerState(d, a, o)           am11_CreateRasterizerState((d), (a), (o))
#define ID3D11Device_CreateBlendState(d, a, o)                am11_CreateBlendState((d), (a), (o))
#define ID3D11Device_CreateDepthStencilState(d, a, o)         am11_CreateDepthStencilState((d), (a), (o))
#define ID3D11Device_CreateSamplerState(d, a, o)              am11_CreateSamplerState((d), (a), (o))
#define ID3D11Device_CheckFeatureSupport(d, f, p, n)          am11_CheckFeatureSupport((d), (f), (p), (n))

#define ID3D11DeviceContext_Map(c, r, s, m, f, o)             am11_Map((c), (r), (s), (m), (f), (o))
#define ID3D11DeviceContext_Unmap(c, r, s)                    am11_Unmap((c), (r), (s))
#define ID3D11DeviceContext_UpdateSubresource(c, r, s, b, p, rp, dp) am11_UpdateSubresource((c), (r), (s), (b), (p), (rp), (dp))
#define ID3D11DeviceContext_GenerateMips(c, v)                am11_GenerateMips((c), (v))
#define ID3D11DeviceContext_CopySubresourceRegion(c, d, ds, x, y, z, s, ss, b) \
    am11_CopySubresourceRegion((c), (d), (ds), (x), (y), (z), (s), (ss), (b))
#define ID3D11DeviceContext_CopyResource(c, d, s)             am11_CopyResource((c), (d), (s))
#define ID3D11DeviceContext_OMSetRenderTargets(c, n, r, d)    am11_OMSetRenderTargets((c), (n), (r), (d))
#define ID3D11DeviceContext_RSSetViewports(c, n, v)           am11_RSSetViewports((c), (n), (v))
#define ID3D11DeviceContext_RSSetScissorRects(c, n, r)        am11_RSSetScissorRects((c), (n), (r))
#define ID3D11DeviceContext_RSSetState(c, s)                  am11_RSSetState((c), (s))
#define ID3D11DeviceContext_OMSetBlendState(c, s, f, m)       am11_OMSetBlendState((c), (s), (f), (m))
#define ID3D11DeviceContext_OMSetDepthStencilState(c, s, r)   am11_OMSetDepthStencilState((c), (s), (r))
#define ID3D11DeviceContext_VSSetShader(c, s, i, n)           am11_SetShader((c), 0, (s))
#define ID3D11DeviceContext_PSSetShader(c, s, i, n)           am11_SetShader((c), 1, (s))
#define ID3D11DeviceContext_VSSetShaderResources(c, a, n, v)  am11_SetShaderResources((c), 0, (a), (n), (v))
#define ID3D11DeviceContext_PSSetShaderResources(c, a, n, v)  am11_SetShaderResources((c), 1, (a), (n), (v))
#define ID3D11DeviceContext_PSSetSamplers(c, a, n, s)         am11_SetSamplers((c), 1, (a), (n), (s))
#define ID3D11DeviceContext_VSSetConstantBuffers(c, a, n, b)  am11_SetConstantBuffers((c), 0, (a), (n), (b))
#define ID3D11DeviceContext_PSSetConstantBuffers(c, a, n, b)  am11_SetConstantBuffers((c), 1, (a), (n), (b))
#define ID3D11DeviceContext_IASetInputLayout(c, l)            am11_IASetInputLayout((c), (l))
#define ID3D11DeviceContext_IASetVertexBuffers(c, a, n, b, s, o) am11_IASetVertexBuffers((c), (a), (n), (b), (s), (o))
#define ID3D11DeviceContext_IASetIndexBuffer(c, b, f, o)      am11_IASetIndexBuffer((c), (b), (f), (o))
#define ID3D11DeviceContext_IASetPrimitiveTopology(c, t)      am11_IASetPrimitiveTopology((c), (t))
#define ID3D11DeviceContext_Draw(c, n, f)                     am11_Draw((c), (n), (f))
#define ID3D11DeviceContext_DrawIndexed(c, n, f, b)           am11_DrawIndexed((c), (n), (f), (b))
#define ID3D11DeviceContext_ClearRenderTargetView(c, v, col)  am11_ClearRenderTargetView((c), (v), (col))
#define ID3D11DeviceContext1_ClearView(c, v, col, r, n)       am11_ClearView((c), (AmView *)(v), (col), (r), (n))
#define ID3D11DeviceContext_ClearDepthStencilView(c, v, f, d, s) am11_ClearDepthStencilView((c), (v), (f), (d), (s))

#define IDXGISwapChain_Present(s, i, f)                       am11_Present((s), (i), (f))
#define IDXGISwapChain_ResizeBuffers(s, n, w, h, f, fl)       am11_ResizeBuffers(s)
#define IDXGISwapChain_GetBuffer(s, i, iid, o)                am11_GetBuffer((s), (AmRes **)(o))
#define IDXGISwapChain_GetFrameStatistics(s, st)              am11_GetFrameStatistics((s), (st))
#define IDXGIAdapter3_QueryVideoMemoryInfo(a, n, g, o)        ((void)(a), (void)(o), E_NOTIMPL)

#define D3DCompile am11_D3DCompile

#ifdef __cplusplus
}
#endif

#endif /* AM_D3D11_SHIM_H */
