/*
 * Auto Modellista, Linux: the part of Direct3D 11 the renderer uses, on
 * Vulkan (am_vk.c). See src/linux/include/d3d11.h for the interface.
 *
 * One device, one immediate context, one swap chain. Everything the
 * context does is recorded into am_vk's command buffer for the current
 * frame and submitted at Present (or earlier, when the CPU must read back,
 * or after many draws with no Present, as while the game loads).
 *
 *   Resources   textures are images (suballocated from large blocks);
 *               small buffers (constant buffers) live in a per-frame upload
 *               ring with a CPU shadow, so every Map(DISCARD) or every new
 *               frame gets a fresh copy; large dynamic buffers (vertex,
 *               index and the vertex-program input ring) get a set of
 *               backings, a new one on DISCARD once the GPU is done with it.
 *   Shaders     D3DCompile runs glslang (am_vk_hlsl_spirv) and returns the
 *               SPIR-V; the shader objects are modules.
 *   State       blend, depth-stencil and rasteriser objects are keys of a
 *               pipeline cache; viewport, scissor, blend factor, stencil
 *               reference and depth bias are dynamic.
 *   Passes      opened lazily on the first draw to a target and kept open
 *               until something needs the images outside one. Clears of a
 *               whole target become the next pass's load op.
 *   Bindings    one descriptor set layout for every pipeline:
 *                 0-3   vertex-stage constant buffers b0-b3 (dynamic)
 *                 8-9   pixel-stage constant buffers b0-b1 (dynamic)
 *                 16-18 pixel-stage textures t0-t2
 *                 32-33 pixel-stage samplers s0-s1
 *                 48    vertex-stage buffer t0 (the vertex-program inputs)
 *               (am_vk_hlsl_spirv puts each stage's registers there).
 *
 * Device calls (Create*, Release) may come from any thread: the texture
 * pack's loaders and the shader compile pool make objects. Context calls
 * come from the renderer's thread only.
 */
#include <windows.h>
#include <d3d11.h>
#include "am_vk.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG(...) do { fprintf(stderr, "[VK] " __VA_ARGS__); fputc('\n', stderr); } while (0)

const GUID IID_ID3D11Texture2D = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };

/* ---- objects ------------------------------------------------------------ */

enum { K_TEX = 1, K_BUF, K_VIEW, K_SHADER, K_LAYOUT, K_RASTER, K_BLEND, K_DEPTH, K_SAMPLER, K_BLOB, K_DEVICE, K_SWAP };

struct AmObj { int kind; volatile int refs; uint64_t id; };

static volatile uint64_t s_next_id = 1;
static void obj_init(AmObj *o, int kind)
{
    o->kind = kind;
    o->refs = 1;
    o->id = __atomic_fetch_add(&s_next_id, 1, __ATOMIC_RELAXED);
}

/* Image memory: big blocks, first fit. */
typedef struct { VkDeviceSize off, size; } Span;
typedef struct {
    VkDeviceMemory mem;
    VkDeviceSize   size;
    uint32_t       type;
    Span          *free;
    int            nfree, capfree;
} Block;
typedef struct { Block *block; VkDeviceMemory mem; VkDeviceSize off, size; int dedicated; } Alloc;

#define TB_VIEWS 16
typedef struct {
    AmVkBuffer   b;
    uint64_t     retired;       /* frame_count when last in use; ~0 = current */
    VkBufferView view[TB_VIEWS];/* when read as a shader buffer: its sections (AmView.buf_first / buf_num) */
} Backing;

struct AmRes {
    AmObj o;
    int   is_buffer;
    /* texture */
    D3D11_TEXTURE2D_DESC td;
    VkFormat           fmt;
    VkImage            img;
    Alloc              mem;
    VkImageLayout      layout;
    VkImageAspectFlags aspect;
    uint32_t           mips;
    int                backbuffer;
    AmVkBuffer         stage;          /* a STAGING texture */
    uint32_t           row_pitch;
    int                pend_c, pend_d; /* whole-target clears waiting for the next pass */
    float              clear_c[4];
    float              clear_depth;
    uint32_t           clear_stencil;
    /* buffer */
    D3D11_BUFFER_DESC  bd;
    int                small;          /* ring-backed with a shadow */
    uint8_t           *shadow;
    uint64_t           ring_frame;     /* frame_count of the ring copy; ~0 none */
    VkBuffer           rbuf;           /* current copy: buffer, offset, pointer */
    VkDeviceSize       roff;
    uint8_t           *rptr;
    Backing           *bk;
    int                nbk, cur;
};

struct AmView {
    AmObj   o;
    AmRes  *res;
    int     type;                      /* 0 SRV, 1 RTV, 2 DSV */
    VkImageView iv;
    VkFormat    fmt;
    int         buffer;                /* an SRV of a buffer */
    VkFormat    buf_fmt;
    uint32_t    buf_first, buf_num;     /* elements */
};

struct AmShader { AmObj o; VkShaderModule mod; int pixel; };

typedef struct { VkFormat fmt; uint32_t offset; } Attr;
struct AmLayout { AmObj o; Attr a[8]; int n; };

typedef struct {
    uint8_t cull, front_ccw, clamp, bias, fill;
} RasterKey;
struct AmRaster { AmObj o; RasterKey k; int scissor; float bias, bias_clamp, slope; };

typedef struct {
    uint8_t en, src, dst, op, srca, dsta, opa, mask;
} BlendKey;
struct AmBlend { AmObj o; BlendKey k; };

typedef struct {
    uint8_t test, write, func, sten, rmask, wmask;
    uint8_t ff, fdf, fp, ffn, bf, bdf, bp, bfn;
} DepthKey;
struct AmDepth { AmObj o; DepthKey k; };

struct AmSampler { AmObj o; VkSampler s; };

struct AmBlob { AmObj o; size_t size; uint8_t data[]; };

struct AmDevice { AmObj o; };
struct AmSwap { AmObj o; AmRes *bb; };

static AmDevice s_device;
static AmSwap   s_swap;

/* ---- deferred destruction -------------------------------------------------- */

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;   /* garbage, uploads, memory */
typedef struct { void (*fn)(void *); void *arg; } Garbage;
static Garbage *s_garbage;
static int      s_ngarbage, s_capgarbage;
static int      s_rec;                 /* the renderer is recording */

static void garbage(void (*fn)(void *), void *arg)
{
    pthread_mutex_lock(&s_lock);
    if (s_ngarbage == s_capgarbage) {
        int cap = s_capgarbage ? s_capgarbage * 2 : 256;
        Garbage *g = (Garbage *)realloc(s_garbage, (size_t)cap * sizeof *g);
        if (!g) { pthread_mutex_unlock(&s_lock); return; }   /* leaked */
        s_garbage = g; s_capgarbage = cap;
    }
    s_garbage[s_ngarbage].fn = fn;
    s_garbage[s_ngarbage].arg = arg;
    s_ngarbage++;
    pthread_mutex_unlock(&s_lock);
}

/* On the renderer's thread while recording: what was released runs once
 * the frame being recorded is done on the GPU. */
static void garbage_to_frame(void)
{
    int i;
    if (!s_ngarbage) return;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < s_ngarbage; i++) am_vk_defer(s_garbage[i].fn, s_garbage[i].arg);
    s_ngarbage = 0;
    pthread_mutex_unlock(&s_lock);
}

/* ---- image memory ----------------------------------------------------------- */

#define BLOCK_SIZE (64ull << 20)
static Block *s_blocks[256];
static int    s_nblocks;
static VkDeviceSize s_mem_used;

static int span_take(Block *b, VkDeviceSize size, VkDeviceSize align, VkDeviceSize *off)
{
    int i;
    for (i = 0; i < b->nfree; i++) {
        VkDeviceSize start = (b->free[i].off + align - 1) & ~(align - 1);
        VkDeviceSize end = b->free[i].off + b->free[i].size;
        if (start + size > end) continue;
        /* split: [off, start) stays, [start+size, end) stays */
        {
            VkDeviceSize head = start - b->free[i].off, tail = end - (start + size);
            if (head && tail) {
                if (b->nfree == b->capfree) {
                    int cap = b->capfree * 2;
                    Span *s = (Span *)realloc(b->free, (size_t)cap * sizeof *s);
                    if (!s) return 0;
                    b->free = s; b->capfree = cap;
                }
                memmove(b->free + i + 2, b->free + i + 1, (size_t)(b->nfree - i - 1) * sizeof *b->free);
                b->free[i].size = head;
                b->free[i + 1].off = start + size;
                b->free[i + 1].size = tail;
                b->nfree++;
            } else if (head) {
                b->free[i].size = head;
            } else if (tail) {
                b->free[i].off = start + size;
                b->free[i].size = tail;
            } else {
                memmove(b->free + i, b->free + i + 1, (size_t)(b->nfree - i - 1) * sizeof *b->free);
                b->nfree--;
            }
        }
        *off = start;
        return 1;
    }
    return 0;
}

static void span_give(Block *b, VkDeviceSize off, VkDeviceSize size)
{
    int i = 0;
    while (i < b->nfree && b->free[i].off < off) i++;
    /* merge with the one before and/or after */
    if (i > 0 && b->free[i - 1].off + b->free[i - 1].size == off) {
        b->free[i - 1].size += size;
        if (i < b->nfree && off + size == b->free[i].off) {
            b->free[i - 1].size += b->free[i].size;
            memmove(b->free + i, b->free + i + 1, (size_t)(b->nfree - i - 1) * sizeof *b->free);
            b->nfree--;
        }
        return;
    }
    if (i < b->nfree && off + size == b->free[i].off) {
        b->free[i].off = off;
        b->free[i].size += size;
        return;
    }
    if (b->nfree == b->capfree) {
        int cap = b->capfree * 2;
        Span *s = (Span *)realloc(b->free, (size_t)cap * sizeof *s);
        if (!s) return;                 /* lost to fragmentation */
        b->free = s; b->capfree = cap;
    }
    memmove(b->free + i + 1, b->free + i, (size_t)(b->nfree - i) * sizeof *b->free);
    b->free[i].off = off;
    b->free[i].size = size;
    b->nfree++;
}

static int mem_alloc(const VkMemoryRequirements *req, Alloc *a)
{
    int type = am_vk_memory_type(req->memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    int i;
    memset(a, 0, sizeof *a);
    if (type < 0) type = am_vk_memory_type(req->memoryTypeBits, 0);
    if (type < 0) return 0;
    if (req->size > BLOCK_SIZE / 2) {   /* big: its own */
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        ai.allocationSize = req->size;
        ai.memoryTypeIndex = (uint32_t)type;
        if (vkAllocateMemory(am_vk.device, &ai, NULL, &a->mem) != VK_SUCCESS) return 0;
        a->size = req->size;
        a->dedicated = 1;
        __atomic_add_fetch(&s_mem_used, req->size, __ATOMIC_RELAXED);
        return 1;
    }
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < s_nblocks; i++) {
        Block *b = s_blocks[i];
        if (b->type == (uint32_t)type && span_take(b, req->size, req->alignment, &a->off)) {
            a->block = b; a->mem = b->mem; a->size = req->size;
            s_mem_used += req->size;
            pthread_mutex_unlock(&s_lock);
            return 1;
        }
    }
    if (s_nblocks < (int)(sizeof s_blocks / sizeof s_blocks[0])) {
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        Block *b = (Block *)calloc(1, sizeof *b);
        if (b) {
            ai.allocationSize = BLOCK_SIZE;
            ai.memoryTypeIndex = (uint32_t)type;
            b->free = (Span *)malloc(16 * sizeof *b->free);
            if (b->free && vkAllocateMemory(am_vk.device, &ai, NULL, &b->mem) == VK_SUCCESS) {
                b->size = BLOCK_SIZE; b->type = (uint32_t)type;
                b->capfree = 16; b->nfree = 1;
                b->free[0].off = 0; b->free[0].size = BLOCK_SIZE;
                s_blocks[s_nblocks++] = b;
                if (span_take(b, req->size, req->alignment, &a->off)) {
                    a->block = b; a->mem = b->mem; a->size = req->size;
                    s_mem_used += req->size;
                    pthread_mutex_unlock(&s_lock);
                    return 1;
                }
            } else {
                free(b->free);
                free(b);
            }
        }
    }
    pthread_mutex_unlock(&s_lock);
    return 0;
}

static void mem_free(Alloc *a)
{
    if (a->dedicated) {
        vkFreeMemory(am_vk.device, a->mem, NULL);
        __atomic_sub_fetch(&s_mem_used, a->size, __ATOMIC_RELAXED);
    } else if (a->block) {
        pthread_mutex_lock(&s_lock);
        span_give(a->block, a->off, a->size);
        s_mem_used -= a->size;
        pthread_mutex_unlock(&s_lock);
    }
    memset(a, 0, sizeof *a);
}

/* ---- the per-frame upload ring ---------------------------------------------- */

#define RING_CHUNK (8u << 20)
typedef struct { AmVkBuffer b; VkDeviceSize used; } Chunk;
static struct { Chunk *c; int n, cur; } s_ring[AM_VK_FRAMES];
static VkDeviceSize s_ubo_align = 256;
static uint32_t     s_ubo_max = 16384;     /* maxUniformBufferRange, at most SMALL_BUFFER */

static void ring_reset(int f)
{
    int i;
    for (i = 0; i < s_ring[f].n; i++) s_ring[f].c[i].used = 0;
    s_ring[f].cur = 0;
}

/* size bytes from the frame's ring (recording only). */
static uint8_t *ring_alloc(VkDeviceSize size, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off)
{
    int f = (int)am_vk.frame;
    for (;;) {
        if (s_ring[f].cur < s_ring[f].n) {
            Chunk *c = &s_ring[f].c[s_ring[f].cur];
            VkDeviceSize o = (c->used + align - 1) & ~(align - 1);
            if (o + size <= c->b.size) {
                c->used = o + size;
                *buf = c->b.buffer;
                *off = o;
                return (uint8_t *)c->b.map + o;
            }
            s_ring[f].cur++;
            continue;
        }
        {
            Chunk *nc = (Chunk *)realloc(s_ring[f].c, (size_t)(s_ring[f].n + 1) * sizeof *nc);
            VkDeviceSize sz = size > RING_CHUNK ? size : RING_CHUNK;
            if (!nc) return NULL;
            s_ring[f].c = nc;
            memset(&nc[s_ring[f].n], 0, sizeof *nc);
            if (!am_vk_buffer(&nc[s_ring[f].n].b, sz,
                              VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT
                              | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
                return NULL;
            s_ring[f].n++;
        }
    }
}

/* ---- formats ----------------------------------------------------------------- */

static VkFormat s_depth_format = VK_FORMAT_D24_UNORM_S8_UINT;

static VkFormat vkfmt(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT:  return VK_FORMAT_R32G32B32A32_SFLOAT;
    case DXGI_FORMAT_R32G32_FLOAT:        return VK_FORMAT_R32G32_SFLOAT;
    case DXGI_FORMAT_R8G8B8A8_UNORM:      return VK_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return VK_FORMAT_R8G8B8A8_SRGB;
    case DXGI_FORMAT_R32_FLOAT:           return VK_FORMAT_R32_SFLOAT;
    case DXGI_FORMAT_R32_UINT:            return VK_FORMAT_R32_UINT;
    case DXGI_FORMAT_D24_UNORM_S8_UINT:   return s_depth_format;
    case DXGI_FORMAT_R8G8_UNORM:          return VK_FORMAT_R8G8_UNORM;
    case DXGI_FORMAT_R16_UINT:            return VK_FORMAT_R16_UINT;
    case DXGI_FORMAT_R8_UNORM:            return VK_FORMAT_R8_UNORM;
    case DXGI_FORMAT_BC1_UNORM:           return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    case DXGI_FORMAT_BC1_UNORM_SRGB:      return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
    case DXGI_FORMAT_BC2_UNORM:           return VK_FORMAT_BC2_UNORM_BLOCK;
    case DXGI_FORMAT_BC2_UNORM_SRGB:      return VK_FORMAT_BC2_SRGB_BLOCK;
    case DXGI_FORMAT_BC3_UNORM:           return VK_FORMAT_BC3_UNORM_BLOCK;
    case DXGI_FORMAT_BC3_UNORM_SRGB:      return VK_FORMAT_BC3_SRGB_BLOCK;
    case DXGI_FORMAT_BC4_UNORM:           return VK_FORMAT_BC4_UNORM_BLOCK;
    case DXGI_FORMAT_BC5_UNORM:           return VK_FORMAT_BC5_UNORM_BLOCK;
    case DXGI_FORMAT_B8G8R8A8_UNORM:      return VK_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return VK_FORMAT_B8G8R8A8_SRGB;
    case DXGI_FORMAT_BC6H_UF16:           return VK_FORMAT_BC6H_UFLOAT_BLOCK;
    case DXGI_FORMAT_BC7_UNORM:           return VK_FORMAT_BC7_UNORM_BLOCK;
    case DXGI_FORMAT_BC7_UNORM_SRGB:      return VK_FORMAT_BC7_SRGB_BLOCK;
    case DXGI_FORMAT_ASTC_4X4_UNORM:      return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    case DXGI_FORMAT_ASTC_5X5_UNORM:      return VK_FORMAT_ASTC_5x5_UNORM_BLOCK;
    case DXGI_FORMAT_ASTC_6X6_UNORM:      return VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
    case DXGI_FORMAT_ASTC_8X8_UNORM:      return VK_FORMAT_ASTC_8x8_UNORM_BLOCK;
    default:                              return VK_FORMAT_UNDEFINED;
    }
}

static int is_astc(DXGI_FORMAT f)
{
    return f == DXGI_FORMAT_ASTC_4X4_UNORM || f == DXGI_FORMAT_ASTC_5X5_UNORM || f == DXGI_FORMAT_ASTC_6X6_UNORM
        || f == DXGI_FORMAT_ASTC_8X8_UNORM;
}

/* Bytes per texel, or per block for the BC (4x4) and ASTC formats (*block: its side). */
static uint32_t fmt_bytes(DXGI_FORMAT f, uint32_t *block)
{
    *block = 1;
    switch (f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
    case DXGI_FORMAT_R32G32_FLOAT: return 8;
    case DXGI_FORMAT_R8G8_UNORM: case DXGI_FORMAT_R16_UINT: return 2;
    case DXGI_FORMAT_R8_UNORM: return 1;
    case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB: case DXGI_FORMAT_BC4_UNORM:
        *block = 4; return 8;
    case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB: case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB: case DXGI_FORMAT_BC5_UNORM: case DXGI_FORMAT_BC6H_UF16:
    case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB:
        *block = 4; return 16;
    case DXGI_FORMAT_ASTC_4X4_UNORM: *block = 4; return 16;
    case DXGI_FORMAT_ASTC_5X5_UNORM: *block = 5; return 16;
    case DXGI_FORMAT_ASTC_6X6_UNORM: *block = 6; return 16;
    case DXGI_FORMAT_ASTC_8X8_UNORM: *block = 8; return 16;
    default: return 4;
    }
}

static int is_depth(VkFormat f)
{
    return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_D32_SFLOAT
        || f == VK_FORMAT_D16_UNORM;
}

/* ---- recording ------------------------------------------------------------- */

static struct {
    int          open;
    VkImageView  cv, dv;
    AmRes       *cres, *dres;
    uint32_t     w, h;
} P;

/* dynamic state last emitted in this pass */
static struct {
    int vp, sc, bf, sref, bias;
    VkPipeline pipe;
    VkDescriptorSet set;
    uint32_t dyn[6];
    VkBuffer vb; VkDeviceSize vb_off;
    VkBuffer ib; VkDeviceSize ib_off; VkIndexType it;
} E;

static void sets_reset(void);
static AmRes s_bb;
static VkImageLayout s_bb_layout[AM_VK_MAX_IMAGES];

/* The window's next image, if none is held: undefined until drawn. */
static int acquire_bb(void)
{
    if (am_vk_acquired()) return 1;
    if (!am_vk_acquire()) return 0;
    s_bb_layout[am_vk.image] = VK_IMAGE_LAYOUT_UNDEFINED;
    s_bb.td.Width = am_vk.extent.width;
    s_bb.td.Height = am_vk.extent.height;
    return 1;
}
static void uploads_drain(void);
static uint64_t s_draws_since_submit;

static void rec(void)
{
    if (s_rec) return;
    am_vk_begin();
    s_rec = 1;
    ring_reset((int)am_vk.frame);
    sets_reset();
    memset(&E, 0, sizeof E);
    s_draws_since_submit = 0;
}

/* AM_VK_PASSES=N: every N-th frame's passes on stderr (size, what is loaded or cleared, draws). */
static int      s_pt_every = -1;
static int      s_pt_on;
static unsigned s_pt_draws, s_pt_frame, s_pt_idx;

static void passes_frame(void)
{
    if (s_pt_every < 0) { const char *e = getenv("AM_VK_PASSES"); s_pt_every = e ? atoi(e) : 0; }
    if (s_pt_every <= 0) return;
    s_pt_on = ++s_pt_frame % (unsigned)s_pt_every == 0;
    if (s_pt_on) fprintf(stderr, "[PASS] ---- frame %u\n", s_pt_frame);
}

static void end_pass(void)
{
    if (!P.open) return;
    am_vk_end_pass(am_vk.cmd);
    if (s_pt_on) fprintf(stderr, "[PASS]   %u draws, %u vertices\n", s_pt_draws, s_pt_idx);
    s_pt_draws = s_pt_idx = 0;
    P.open = 0;
}

static void barrier(AmRes *r, VkImageLayout to)
{
    VkImageLayout *cur;
    VkImage img;
    if (r->backbuffer) {
        if (!am_vk_acquired()) return;
        cur = &s_bb_layout[am_vk.image];
        img = am_vk.sc_image[am_vk.image];
    } else {
        cur = &r->layout;
        img = r->img;
    }
    if (*cur == to || !img) return;
    end_pass();
    am_vk_barrier(am_vk.cmd, img, r->aspect, *cur, to);
    *cur = to;
}

static VkImageLayout layout_of(AmRes *r)
{
    if (r->backbuffer) return am_vk_acquired() ? s_bb_layout[am_vk.image] : VK_IMAGE_LAYOUT_UNDEFINED;
    return r->layout;
}

/* A whole-target clear that has waited for a pass: done now, because the
 * image is about to be used some other way. */
static void clear_now(AmRes *r)
{
    VkImage img;
    VkImageSubresourceRange sr;
    if (!r->pend_c && !r->pend_d) return;
    if (r->backbuffer) {
        if (!acquire_bb()) { r->pend_c = 0; return; }
        img = am_vk.sc_image[am_vk.image];
    } else img = r->img;
    barrier(r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    memset(&sr, 0, sizeof sr);
    sr.levelCount = 1;
    sr.layerCount = 1;
    if (r->pend_c) {
        VkClearColorValue c;
        memcpy(c.float32, r->clear_c, sizeof c.float32);
        sr.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vkCmdClearColorImage(am_vk.cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &sr);
    } else {
        VkClearDepthStencilValue d;
        d.depth = r->clear_depth;
        d.stencil = r->clear_stencil;
        sr.aspectMask = r->aspect;
        vkCmdClearDepthStencilImage(am_vk.cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &d, 1, &sr);
    }
    r->pend_c = r->pend_d = 0;
}

/* ---- device: object creation ------------------------------------------------ */

ULONG am11_AddRef(void *obj)
{
    AmObj *o = (AmObj *)obj;
    if (!o) return 0;
    return (ULONG)__atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
}

static uint32_t s_dead;         /* counts objects destroyed that a descriptor set may name (sets_reset) */

static void destroy_res(void *p)
{
    AmRes *r = (AmRes *)p;
    int i;
    s_dead++;
    if (r->img) vkDestroyImage(am_vk.device, r->img, NULL);
    mem_free(&r->mem);
    am_vk_buffer_free(&r->stage);
    for (i = 0; i < r->nbk; i++) {
        for (int k = 0; k < TB_VIEWS; k++)
            if (r->bk[i].view[k]) vkDestroyBufferView(am_vk.device, r->bk[i].view[k], NULL);
        am_vk_buffer_free(&r->bk[i].b);
    }
    free(r->bk);
    free(r->shadow);
    free(r);
}

static void destroy_view(void *p)
{
    AmView *v = (AmView *)p;
    s_dead++;
    if (v->iv) {
        am_vk_forget_view(v->iv);
        vkDestroyImageView(am_vk.device, v->iv, NULL);
    }
    free(v);
}

static void destroy_shader(void *p)
{
    AmShader *s = (AmShader *)p;
    if (s->mod) vkDestroyShaderModule(am_vk.device, s->mod, NULL);
    free(s);
}

static void destroy_sampler(void *p)
{
    AmSampler *s = (AmSampler *)p;
    s_dead++;
    if (s->s) vkDestroySampler(am_vk.device, s->s, NULL);
    free(s);
}

ULONG am11_Release(void *obj)
{
    AmObj *o = (AmObj *)obj;
    int left;
    if (!o) return 0;
    left = __atomic_sub_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
    if (left > 0) return (ULONG)left;
    switch (o->kind) {
    case K_TEX: case K_BUF: {
        AmRes *r = (AmRes *)o;
        if (r->backbuffer) return 0;      /* the swap chain's, never freed */
        garbage(destroy_res, r);
        break;
    }
    case K_VIEW:
        am11_Release(((AmView *)o)->res);
        garbage(destroy_view, o);
        break;
    case K_SHADER:  garbage(destroy_shader, o); break;
    case K_SAMPLER: garbage(destroy_sampler, o); break;
    case K_DEVICE: case K_SWAP: break;
    default:        free(o); break;
    }
    return 0;
}

/* Initial contents of textures made on any thread: copied by the renderer
 * before its next command. */
typedef struct Upload {
    AmRes *res;
    AmVkBuffer stage;
    VkBufferImageCopy *regions;
    uint32_t nregions;
    struct Upload *next;
} Upload;
static Upload *s_up_head, *s_up_tail;
static volatile int s_up_count;

static void free_stage(void *p)
{
    AmVkBuffer *b = (AmVkBuffer *)p;
    am_vk_buffer_free(b);
    free(b);
}

static void uploads_drain(void)
{
    Upload *u;
    if (!__atomic_load_n(&s_up_count, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&s_lock);
    u = s_up_head;
    s_up_head = s_up_tail = NULL;
    s_up_count = 0;
    pthread_mutex_unlock(&s_lock);
    while (u) {
        Upload *n = u->next;
        AmVkBuffer *keep = (AmVkBuffer *)malloc(sizeof *keep);
        barrier(u->res, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(am_vk.cmd, u->stage.buffer, u->res->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               u->nregions, u->regions);
        barrier(u->res, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (keep) { *keep = u->stage; am_vk_defer(free_stage, keep); }
        else am_vk_buffer_free(&u->stage);     /* not safe, but out of memory anyway */
        am11_Release(u->res);
        free(u->regions);
        free(u);
        u = n;
    }
}

HRESULT am11_CreateTexture2D(AmDevice *d, const D3D11_TEXTURE2D_DESC *td, const D3D11_SUBRESOURCE_DATA *init, AmRes **out)
{
    AmRes *r;
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    VkMemoryRequirements req;
    uint32_t mips, w = td->Width, h = td->Height, block, bytes;
    (void)d;
    *out = NULL;
    if (!w || !h || td->ArraySize > 1) return E_INVALIDARG;
    r = (AmRes *)calloc(1, sizeof *r);
    if (!r) return E_OUTOFMEMORY;
    obj_init(&r->o, K_TEX);
    r->td = *td;
    r->fmt = vkfmt(td->Format);
    r->ring_frame = ~0ull;
    bytes = fmt_bytes(td->Format, &block);
    if (r->fmt == VK_FORMAT_UNDEFINED || (block > 1 && !(is_astc(td->Format) ? am_vk.feat_astc : am_vk.feat_bc))) { free(r); return E_INVALIDARG; }

    if (td->Usage == D3D11_USAGE_STAGING) {   /* a CPU copy: a buffer */
        r->row_pitch = w * bytes;
        if (!am_vk_buffer(&r->stage, (VkDeviceSize)r->row_pitch * h, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                          | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
            && !am_vk_buffer(&r->stage, (VkDeviceSize)r->row_pitch * h, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            free(r); return E_OUTOFMEMORY;
        }
        *out = r;
        return S_OK;
    }

    mips = td->MipLevels;
    if (!mips) { uint32_t m = w > h ? w : h; mips = 1; while (m > 1) { m >>= 1; mips++; } }
    r->mips = mips;
    r->aspect = is_depth(r->fmt) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    if (r->fmt == VK_FORMAT_D32_SFLOAT || r->fmt == VK_FORMAT_D16_UNORM) r->aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = r->fmt;
    ci.extent.width = w; ci.extent.height = h; ci.extent.depth = 1;
    ci.mipLevels = mips;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (td->BindFlags & D3D11_BIND_SHADER_RESOURCE) ci.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (td->BindFlags & D3D11_BIND_RENDER_TARGET) ci.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (td->BindFlags & D3D11_BIND_DEPTH_STENCIL) ci.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(am_vk.device, &ci, NULL, &r->img) != VK_SUCCESS) { free(r); return E_OUTOFMEMORY; }
    vkGetImageMemoryRequirements(am_vk.device, r->img, &req);
    if (!mem_alloc(&req, &r->mem)
        || vkBindImageMemory(am_vk.device, r->img, r->mem.mem, r->mem.off) != VK_SUCCESS) {
        vkDestroyImage(am_vk.device, r->img, NULL);
        mem_free(&r->mem);
        free(r);
        return E_OUTOFMEMORY;
    }
    r->layout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (init) {
        /* every level into one staging buffer, rows packed as given */
        uint32_t m, nlev = td->MipLevels ? mips : 1;
        VkDeviceSize total = 0, off = 0;
        Upload *u = (Upload *)calloc(1, sizeof *u);
        if (!u) { r->o.refs = 1; am11_Release(r); return E_OUTOFMEMORY; }
        u->regions = (VkBufferImageCopy *)calloc(nlev, sizeof *u->regions);
        for (m = 0; m < nlev; m++) {
            uint32_t mh = h >> m ? h >> m : 1;
            uint32_t rows = (mh + block - 1) / block;
            total += ((VkDeviceSize)init[m].SysMemPitch * rows + 15) & ~(VkDeviceSize)15;
        }
        if (!u->regions || !am_vk_buffer(&u->stage, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            free(u->regions); free(u);
            am11_Release(r);
            return E_OUTOFMEMORY;
        }
        for (m = 0; m < nlev; m++) {
            uint32_t mw = w >> m ? w >> m : 1, mh = h >> m ? h >> m : 1;
            uint32_t rows = (mh + block - 1) / block;
            VkBufferImageCopy *rg = &u->regions[m];
            memcpy((uint8_t *)u->stage.map + off, init[m].pSysMem, (size_t)init[m].SysMemPitch * rows);
            rg->bufferOffset = off;
            rg->bufferRowLength = init[m].SysMemPitch / bytes * block;
            rg->imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            rg->imageSubresource.mipLevel = m;
            rg->imageSubresource.layerCount = 1;
            rg->imageExtent.width = mw; rg->imageExtent.height = mh; rg->imageExtent.depth = 1;
            off += ((VkDeviceSize)init[m].SysMemPitch * rows + 15) & ~(VkDeviceSize)15;
        }
        u->nregions = nlev;
        u->res = r;
        am11_AddRef(r);
        pthread_mutex_lock(&s_lock);
        if (s_up_tail) s_up_tail->next = u; else s_up_head = u;
        s_up_tail = u;
        __atomic_add_fetch(&s_up_count, 1, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&s_lock);
    }
    *out = r;
    return S_OK;
}

#define SMALL_BUFFER 65536u

static Backing *backing_new(AmRes *r)
{
    Backing *nb = (Backing *)realloc(r->bk, (size_t)(r->nbk + 1) * sizeof *nb);
    VkBufferUsageFlags use = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT
                           | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT
                           | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (!nb) return NULL;
    r->bk = nb;
    memset(&nb[r->nbk], 0, sizeof *nb);
    /* device-local and mappable where the GPU has it (APUs, resizable BAR) */
    if (!am_vk_buffer(&nb[r->nbk].b, r->bd.ByteWidth, use,
                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                      | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
        && !am_vk_buffer(&nb[r->nbk].b, r->bd.ByteWidth, use,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        return NULL;
    nb[r->nbk].retired = ~0ull;
    return &nb[r->nbk++];
}

HRESULT am11_CreateBuffer(AmDevice *d, const D3D11_BUFFER_DESC *bd, const D3D11_SUBRESOURCE_DATA *init, AmRes **out)
{
    AmRes *r;
    (void)d;
    *out = NULL;
    if (!bd->ByteWidth) return E_INVALIDARG;
    r = (AmRes *)calloc(1, sizeof *r);
    if (!r) return E_OUTOFMEMORY;
    obj_init(&r->o, K_BUF);
    r->is_buffer = 1;
    r->bd = *bd;
    r->ring_frame = ~0ull;
    if (bd->ByteWidth <= SMALL_BUFFER && !(bd->BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
        r->small = 1;
        r->shadow = (uint8_t *)calloc(1, bd->ByteWidth);
        if (!r->shadow) { free(r); return E_OUTOFMEMORY; }
        if (init) memcpy(r->shadow, init->pSysMem, bd->ByteWidth);
    } else {
        if (!backing_new(r)) { free(r); return E_OUTOFMEMORY; }
        r->cur = 0;
        r->rbuf = r->bk[0].b.buffer;
        r->rptr = (uint8_t *)r->bk[0].b.map;
        if (init) memcpy(r->rptr, init->pSysMem, bd->ByteWidth);
    }
    *out = r;
    return S_OK;
}

static VkImageView make_view(AmRes *r, VkImageAspectFlags aspect, uint32_t mips)
{
    VkImageViewCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    VkImageView v = VK_NULL_HANDLE;
    ci.image = r->img;
    ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ci.format = r->fmt;
    ci.subresourceRange.aspectMask = aspect;
    ci.subresourceRange.levelCount = mips;
    ci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(am_vk.device, &ci, NULL, &v) != VK_SUCCESS) return VK_NULL_HANDLE;
    return v;
}

static AmView *view_new(AmRes *r, int type)
{
    AmView *v = (AmView *)calloc(1, sizeof *v);
    if (!v) return NULL;
    obj_init(&v->o, K_VIEW);
    v->res = r;
    v->type = type;
    v->fmt = r->fmt;
    am11_AddRef(r);
    return v;
}

HRESULT am11_CreateShaderResourceView(AmDevice *d, AmRes *r, const D3D11_SHADER_RESOURCE_VIEW_DESC *desc, AmView **out)
{
    AmView *v;
    (void)d;
    *out = NULL;
    if (!r) return E_INVALIDARG;
    if (!(v = view_new(r, 0))) return E_OUTOFMEMORY;
    if (r->is_buffer) {
        v->buffer = 1;
        v->buf_fmt = vkfmt(desc ? desc->Format : DXGI_FORMAT_R32G32B32A32_FLOAT);
        v->buf_first = desc ? desc->Buffer.FirstElement : 0;
        v->buf_num = desc ? desc->Buffer.NumElements : 0;
    } else {
        /* depth is never sampled here: colour aspect only */
        v->iv = make_view(r, VK_IMAGE_ASPECT_COLOR_BIT, r->mips);
        if (!v->iv) { am11_Release(v); return E_FAIL; }
    }
    *out = v;
    return S_OK;
}

HRESULT am11_CreateRenderTargetView(AmDevice *d, AmRes *r, const void *desc, AmView **out)
{
    AmView *v;
    (void)d; (void)desc;
    *out = NULL;
    if (!r || r->is_buffer) return E_INVALIDARG;
    if (!(v = view_new(r, 1))) return E_OUTOFMEMORY;
    if (!r->backbuffer) {
        v->iv = make_view(r, VK_IMAGE_ASPECT_COLOR_BIT, 1);
        if (!v->iv) { am11_Release(v); return E_FAIL; }
    }
    *out = v;
    return S_OK;
}

HRESULT am11_CreateDepthStencilView(AmDevice *d, AmRes *r, const void *desc, AmView **out)
{
    AmView *v;
    (void)d; (void)desc;
    *out = NULL;
    if (!r || r->is_buffer || !is_depth(r->fmt)) return E_INVALIDARG;
    if (!(v = view_new(r, 2))) return E_OUTOFMEMORY;
    v->iv = make_view(r, r->aspect, 1);
    if (!v->iv) { am11_Release(v); return E_FAIL; }
    *out = v;
    return S_OK;
}

void am11_GetResource(AmView *v, AmRes **out)
{
    *out = v ? v->res : NULL;
    if (*out) am11_AddRef(*out);
}

/* ---- shaders --------------------------------------------------------------- */

#define BLOB_MAGIC 0x56534D41u   /* "AMSV" */

static AmBlob *blob_new(const void *data, size_t size)
{
    AmBlob *b = (AmBlob *)malloc(sizeof *b + size + 1);
    if (!b) return NULL;
    obj_init(&b->o, K_BLOB);
    b->size = size;
    if (data) memcpy(b->data, data, size);
    b->data[size] = 0;
    return b;
}

void  *am11_BlobPointer(AmBlob *b) { return b ? b->data : NULL; }
SIZE_T am11_BlobSize(AmBlob *b) { return b ? b->size : 0; }

HRESULT am11_D3DCompile(const void *src, SIZE_T len, LPCSTR name, const void *defines, void *include,
                        LPCSTR entry, LPCSTR target, UINT flags1, UINT flags2, AmBlob **code, AmBlob **err)
{
    VkShaderStageFlagBits stage = (target && target[0] == 'v') ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
    size_t n = 0;
    char *log = NULL;
    uint32_t *w;
    (void)defines; (void)include; (void)flags1; (void)flags2;
    if (code) *code = NULL;
    if (err) *err = NULL;
    w = am_vk_hlsl_spirv((const char *)src, len, name, entry, stage, &n, &log);
    if (!w) {
        if (err) *err = blob_new(log ? log : "?", log ? strlen(log) : 1);
        free(log);
        return E_FAIL;
    }
    free(log);
    if (code) {
        AmBlob *b = blob_new(NULL, 8 + n * 4);
        if (!b) { free(w); return E_OUTOFMEMORY; }
        ((uint32_t *)b->data)[0] = BLOB_MAGIC;
        ((uint32_t *)b->data)[1] = (uint32_t)stage;
        memcpy(b->data + 8, w, n * 4);
        *code = b;
    }
    free(w);
    return S_OK;
}

HRESULT am11_CreateShader(AmDevice *d, const void *code, SIZE_T len, int pixel, AmShader **out)
{
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    AmShader *s;
    (void)d;
    *out = NULL;
    if (!code || len < 12 || ((const uint32_t *)code)[0] != BLOB_MAGIC) return E_INVALIDARG;
    s = (AmShader *)calloc(1, sizeof *s);
    if (!s) return E_OUTOFMEMORY;
    obj_init(&s->o, K_SHADER);
    s->pixel = pixel;
    ci.codeSize = len - 8;
    ci.pCode = (const uint32_t *)((const uint8_t *)code + 8);
    if (vkCreateShaderModule(am_vk.device, &ci, NULL, &s->mod) != VK_SUCCESS) { free(s); return E_FAIL; }
    *out = s;
    return S_OK;
}

HRESULT am11_CreateInputLayout(AmDevice *d, const D3D11_INPUT_ELEMENT_DESC *e, UINT n, const void *code, SIZE_T len, AmLayout **out)
{
    AmLayout *l;
    UINT i;
    (void)d; (void)code; (void)len;
    *out = NULL;
    if (n > 8) return E_INVALIDARG;
    l = (AmLayout *)calloc(1, sizeof *l);
    if (!l) return E_OUTOFMEMORY;
    obj_init(&l->o, K_LAYOUT);
    /* locations in element order: the vertex shader declares its inputs in
     * the same order (glslang numbers them as declared) */
    for (i = 0; i < n; i++) {
        l->a[i].fmt = vkfmt(e[i].Format);
        l->a[i].offset = e[i].AlignedByteOffset;
    }
    l->n = (int)n;
    *out = l;
    return S_OK;
}

/* ---- state objects ------------------------------------------------------------ */

HRESULT am11_CreateRasterizerState(AmDevice *d, const D3D11_RASTERIZER_DESC *rd, AmRaster **out)
{
    AmRaster *s = (AmRaster *)calloc(1, sizeof *s);
    (void)d;
    if (!s) return E_OUTOFMEMORY;
    obj_init(&s->o, K_RASTER);
    s->k.cull = (uint8_t)(rd->CullMode == D3D11_CULL_FRONT ? 1 : rd->CullMode == D3D11_CULL_BACK ? 2 : 0);
    s->k.front_ccw = rd->FrontCounterClockwise ? 1 : 0;
    s->k.clamp = (!rd->DepthClipEnable && am_vk.feat_depth_clamp) ? 1 : 0;
    s->k.bias = (rd->DepthBias || rd->SlopeScaledDepthBias != 0.0f) ? 1 : 0;
    s->k.fill = rd->FillMode == D3D11_FILL_WIREFRAME ? 1 : 0;
    s->scissor = rd->ScissorEnable ? 1 : 0;
    s->bias = (float)rd->DepthBias;
    s->bias_clamp = rd->DepthBiasClamp;
    s->slope = rd->SlopeScaledDepthBias;
    *out = s;
    return S_OK;
}

static uint8_t map_blend(D3D11_BLEND b)
{
    switch (b) {
    case D3D11_BLEND_ZERO:             return VK_BLEND_FACTOR_ZERO;
    case D3D11_BLEND_ONE:              return VK_BLEND_FACTOR_ONE;
    case D3D11_BLEND_SRC_COLOR:        return VK_BLEND_FACTOR_SRC_COLOR;
    case D3D11_BLEND_INV_SRC_COLOR:    return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case D3D11_BLEND_SRC_ALPHA:        return VK_BLEND_FACTOR_SRC_ALPHA;
    case D3D11_BLEND_INV_SRC_ALPHA:    return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case D3D11_BLEND_DEST_ALPHA:       return VK_BLEND_FACTOR_DST_ALPHA;
    case D3D11_BLEND_INV_DEST_ALPHA:   return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case D3D11_BLEND_DEST_COLOR:       return VK_BLEND_FACTOR_DST_COLOR;
    case D3D11_BLEND_INV_DEST_COLOR:   return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case D3D11_BLEND_SRC_ALPHA_SAT:    return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case D3D11_BLEND_BLEND_FACTOR:     return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case D3D11_BLEND_INV_BLEND_FACTOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    default:                           return VK_BLEND_FACTOR_ONE;
    }
}

static uint8_t map_op(D3D11_BLEND_OP o)
{
    switch (o) {
    case D3D11_BLEND_OP_SUBTRACT:     return VK_BLEND_OP_SUBTRACT;
    case D3D11_BLEND_OP_REV_SUBTRACT: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case D3D11_BLEND_OP_MIN:          return VK_BLEND_OP_MIN;
    case D3D11_BLEND_OP_MAX:          return VK_BLEND_OP_MAX;
    default:                          return VK_BLEND_OP_ADD;
    }
}

HRESULT am11_CreateBlendState(AmDevice *d, const D3D11_BLEND_DESC *bd, AmBlend **out)
{
    AmBlend *s = (AmBlend *)calloc(1, sizeof *s);
    const D3D11_RENDER_TARGET_BLEND_DESC *t = &bd->RenderTarget[0];
    (void)d;
    if (!s) return E_OUTOFMEMORY;
    obj_init(&s->o, K_BLEND);
    s->k.en = t->BlendEnable ? 1 : 0;
    s->k.src = map_blend(t->SrcBlend); s->k.dst = map_blend(t->DestBlend); s->k.op = map_op(t->BlendOp);
    s->k.srca = map_blend(t->SrcBlendAlpha); s->k.dsta = map_blend(t->DestBlendAlpha); s->k.opa = map_op(t->BlendOpAlpha);
    s->k.mask = t->RenderTargetWriteMask & 15;
    if (!s->k.en) s->k.src = s->k.dst = s->k.op = s->k.srca = s->k.dsta = s->k.opa = 0;
    *out = s;
    return S_OK;
}

HRESULT am11_CreateDepthStencilState(AmDevice *d, const D3D11_DEPTH_STENCIL_DESC *dd, AmDepth **out)
{
    AmDepth *s = (AmDepth *)calloc(1, sizeof *s);
    (void)d;
    if (!s) return E_OUTOFMEMORY;
    obj_init(&s->o, K_DEPTH);
    s->k.test = dd->DepthEnable ? 1 : 0;
    s->k.write = (dd->DepthEnable && dd->DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL) ? 1 : 0;
    s->k.func = (uint8_t)(dd->DepthEnable ? dd->DepthFunc - 1 : VK_COMPARE_OP_ALWAYS);
    s->k.sten = dd->StencilEnable ? 1 : 0;
    if (s->k.sten) {
        s->k.rmask = dd->StencilReadMask; s->k.wmask = dd->StencilWriteMask;
        s->k.ff = (uint8_t)(dd->FrontFace.StencilFailOp - 1); s->k.fdf = (uint8_t)(dd->FrontFace.StencilDepthFailOp - 1);
        s->k.fp = (uint8_t)(dd->FrontFace.StencilPassOp - 1); s->k.ffn = (uint8_t)(dd->FrontFace.StencilFunc - 1);
        s->k.bf = (uint8_t)(dd->BackFace.StencilFailOp - 1); s->k.bdf = (uint8_t)(dd->BackFace.StencilDepthFailOp - 1);
        s->k.bp = (uint8_t)(dd->BackFace.StencilPassOp - 1); s->k.bfn = (uint8_t)(dd->BackFace.StencilFunc - 1);
    }
    *out = s;
    return S_OK;
}

static VkSamplerAddressMode map_addr(D3D11_TEXTURE_ADDRESS_MODE a)
{
    switch (a) {
    case D3D11_TEXTURE_ADDRESS_WRAP:   return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case D3D11_TEXTURE_ADDRESS_MIRROR: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case D3D11_TEXTURE_ADDRESS_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default:                           return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

HRESULT am11_CreateSamplerState(AmDevice *d, const D3D11_SAMPLER_DESC *sd, AmSampler **out)
{
    VkSamplerCreateInfo ci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    AmSampler *s = (AmSampler *)calloc(1, sizeof *s);
    (void)d;
    *out = NULL;
    if (!s) return E_OUTOFMEMORY;
    obj_init(&s->o, K_SAMPLER);
    switch (sd->Filter) {
    case D3D11_FILTER_MIN_MAG_MIP_POINT:
        ci.magFilter = ci.minFilter = VK_FILTER_NEAREST; ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST; break;
    case D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT:
        ci.magFilter = ci.minFilter = VK_FILTER_LINEAR; ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST; break;
    case D3D11_FILTER_ANISOTROPIC:
        ci.magFilter = ci.minFilter = VK_FILTER_LINEAR; ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        if (am_vk.feat_aniso) {
            ci.anisotropyEnable = VK_TRUE;
            ci.maxAnisotropy = (float)(sd->MaxAnisotropy ? sd->MaxAnisotropy : 1);
            if (ci.maxAnisotropy > am_vk.props.limits.maxSamplerAnisotropy)
                ci.maxAnisotropy = am_vk.props.limits.maxSamplerAnisotropy;
        }
        break;
    default:
        ci.magFilter = ci.minFilter = VK_FILTER_LINEAR; ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR; break;
    }
    ci.addressModeU = map_addr(sd->AddressU);
    ci.addressModeV = map_addr(sd->AddressV);
    ci.addressModeW = map_addr(sd->AddressW);
    ci.mipLodBias = sd->MipLODBias;
    ci.minLod = sd->MinLOD;
    ci.maxLod = sd->MaxLOD >= 1000.0f ? VK_LOD_CLAMP_NONE : sd->MaxLOD;
    ci.borderColor = sd->BorderColor[3] > 0.5f
        ? (sd->BorderColor[0] > 0.5f ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK)
        : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    if (vkCreateSampler(am_vk.device, &ci, NULL, &s->s) != VK_SUCCESS) { free(s); return E_FAIL; }
    *out = s;
    return S_OK;
}

HRESULT am11_CheckFeatureSupport(AmDevice *d, D3D11_FEATURE f, void *data, UINT size)
{
    (void)d;
    if (f == D3D11_FEATURE_D3D11_OPTIONS && size >= sizeof(D3D11_FEATURE_DATA_D3D11_OPTIONS)) {
        D3D11_FEATURE_DATA_D3D11_OPTIONS *o = (D3D11_FEATURE_DATA_D3D11_OPTIONS *)data;
        memset(o, 0, sizeof *o);
        o->ClearView = TRUE;
        o->MapNoOverwriteOnDynamicConstantBuffer = TRUE;
        o->MapNoOverwriteOnDynamicBufferSRV = TRUE;     /* the vertex-program path */
        return S_OK;
    }
    return E_INVALIDARG;
}

/* ---- context state -------------------------------------------------------------- */

static struct {
    AmView    *rtv, *dsv;
    VkViewport vp;
    VkRect2D   sc;
    AmRaster  *rs;
    AmBlend   *bs;
    float      bf[4];
    AmDepth   *ds;
    uint32_t   sref;
    AmShader  *sh[2];
    AmView    *srv[2][4];
    AmSampler *smp[2][4];
    AmRes     *cb[2][4];
    AmLayout  *il;
    AmRes     *vb;
    UINT       stride, vb_off;
    AmRes     *ib;
    VkIndexType it;
    UINT       ib_off;
    D3D11_PRIMITIVE_TOPOLOGY topo;
} C;

/* Hold what is bound, as D3D11 does: the renderer releases objects while
 * they are still bound and binds others before the next draw. */
static void hold(void *slot, void *obj)
{
    void **s = (void **)slot;
    if (*s == obj) return;
    if (obj) am11_AddRef(obj);
    if (*s) am11_Release(*s);
    *s = obj;
}

void am11_OMSetRenderTargets(AmDevice *d, UINT n, AmView *const *rtv, AmView *dsv)
{
    (void)d;
    hold(&C.rtv, n && rtv ? rtv[0] : NULL);
    hold(&C.dsv, dsv);
}

void am11_RSSetViewports(AmDevice *d, UINT n, const D3D11_VIEWPORT *v)
{
    VkViewport o = C.vp;
    (void)d;
    if (!n) return;
    C.vp.x = v->TopLeftX; C.vp.y = v->TopLeftY;
    C.vp.width = v->Width; C.vp.height = v->Height;
    C.vp.minDepth = v->MinDepth; C.vp.maxDepth = v->MaxDepth;
    if (memcmp(&o, &C.vp, sizeof o)) E.vp = 0;     /* here and below: the renderer sets everything for every draw */
}

void am11_RSSetScissorRects(AmDevice *d, UINT n, const D3D11_RECT *r)
{
    VkRect2D o = C.sc;
    (void)d;
    if (!n) return;
    C.sc.offset.x = r->left < 0 ? 0 : r->left;
    C.sc.offset.y = r->top < 0 ? 0 : r->top;
    C.sc.extent.width = r->right > C.sc.offset.x ? (uint32_t)(r->right - C.sc.offset.x) : 0;
    C.sc.extent.height = r->bottom > C.sc.offset.y ? (uint32_t)(r->bottom - C.sc.offset.y) : 0;
    if (memcmp(&o, &C.sc, sizeof o)) E.sc = 0;
}

void am11_RSSetState(AmDevice *d, AmRaster *s)
{
    (void)d;
    if (C.rs == s) return;
    if (!C.rs || !s || C.rs->scissor != s->scissor) E.sc = 0;
    if (!C.rs || !s || C.rs->bias != s->bias || C.rs->bias_clamp != s->bias_clamp || C.rs->slope != s->slope) E.bias = 0;
    hold(&C.rs, s);
}
void am11_OMSetBlendState(AmDevice *d, AmBlend *s, const FLOAT *f, UINT mask)
{
    float o[4];
    (void)d; (void)mask;
    memcpy(o, C.bf, sizeof o);
    hold(&C.bs, s);
    if (f) memcpy(C.bf, f, sizeof C.bf); else C.bf[0] = C.bf[1] = C.bf[2] = C.bf[3] = 1.0f;
    if (memcmp(o, C.bf, sizeof o)) E.bf = 0;
}
void am11_OMSetDepthStencilState(AmDevice *d, AmDepth *s, UINT ref)
{
    (void)d;
    hold(&C.ds, s);
    if (C.sref != ref) E.sref = 0;
    C.sref = ref;
}
void am11_SetShader(AmDevice *d, int pixel, AmShader *s) { (void)d; hold(&C.sh[pixel ? 1 : 0], s); }

void am11_SetShaderResources(AmDevice *d, int pixel, UINT first, UINT n, AmView *const *v)
{
    UINT i;
    (void)d;
    for (i = 0; i < n && first + i < 4; i++) hold(&C.srv[pixel ? 1 : 0][first + i], v ? v[i] : NULL);
}

void am11_SetSamplers(AmDevice *d, int pixel, UINT first, UINT n, AmSampler *const *s)
{
    UINT i;
    (void)d;
    for (i = 0; i < n && first + i < 4; i++) hold(&C.smp[pixel ? 1 : 0][first + i], s ? s[i] : NULL);
}

void am11_SetConstantBuffers(AmDevice *d, int pixel, UINT first, UINT n, AmRes *const *b)
{
    UINT i;
    (void)d;
    for (i = 0; i < n && first + i < 4; i++) hold(&C.cb[pixel ? 1 : 0][first + i], b ? b[i] : NULL);
}

void am11_IASetInputLayout(AmDevice *d, AmLayout *l) { (void)d; hold(&C.il, l); }
void am11_IASetVertexBuffers(AmDevice *d, UINT first, UINT n, AmRes *const *b, const UINT *stride, const UINT *off)
{
    (void)d;
    if (first != 0 || !n) return;
    hold(&C.vb, b ? b[0] : NULL);
    C.stride = stride ? stride[0] : 0;
    C.vb_off = off ? off[0] : 0;
}
void am11_IASetIndexBuffer(AmDevice *d, AmRes *b, DXGI_FORMAT f, UINT off)
{
    (void)d;
    hold(&C.ib, b);
    C.it = f == DXGI_FORMAT_R16_UINT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    C.ib_off = off;
}
void am11_IASetPrimitiveTopology(AmDevice *d, D3D11_PRIMITIVE_TOPOLOGY t) { (void)d; C.topo = t; }

/* ---- buffers: map, unmap, update ------------------------------------------------- */

/* A small buffer's copy for the frame being recorded, made from its shadow
 * if the one it has belongs to an earlier submission. */
static void small_current(AmRes *r)
{
    if (r->ring_frame == am_vk.frame_count && r->rptr) return;
    r->rptr = ring_alloc(r->bd.ByteWidth, s_ubo_align, &r->rbuf, &r->roff);
    if (!r->rptr) return;
    memcpy(r->rptr, r->shadow, r->bd.ByteWidth);
    r->ring_frame = am_vk.frame_count;
}

static void submit_now(int present);

HRESULT am11_Map(AmDevice *d, AmRes *r, UINT sub, D3D11_MAP mode, UINT flags, D3D11_MAPPED_SUBRESOURCE *m)
{
    (void)d; (void)sub; (void)flags;
    memset(m, 0, sizeof *m);
    if (!r) return E_INVALIDARG;
    rec();
    if (!r->is_buffer) {
        if (!r->stage.map) return E_INVALIDARG;
        if (mode == D3D11_MAP_READ || mode == D3D11_MAP_READ_WRITE) {
            /* what was copied in must be finished */
            end_pass();
            {
                VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
                mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(am_vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                     0, 1, &mb, 0, NULL, 0, NULL);
            }
            {
                struct timespec a, b;
                clock_gettime(CLOCK_MONOTONIC, &a);
                submit_now(0);
                vkDeviceWaitIdle(am_vk.device);
                clock_gettime(CLOCK_MONOTONIC, &b);
                am_vk_stat(AM_VK_STAT_READBACK, (uint64_t)(b.tv_sec - a.tv_sec) * 1000000000ull + (uint64_t)(b.tv_nsec - a.tv_nsec));
            }
            rec();
        }
        m->pData = r->stage.map;
        m->RowPitch = r->row_pitch;
        m->DepthPitch = r->row_pitch * r->td.Height;
        return S_OK;
    }
    if (r->small) {
        if (mode == D3D11_MAP_WRITE_NO_OVERWRITE) small_current(r);
        else {
            r->rptr = ring_alloc(r->bd.ByteWidth, s_ubo_align, &r->rbuf, &r->roff);
            r->ring_frame = am_vk.frame_count;
        }
        if (!r->rptr) return E_OUTOFMEMORY;
        /* The caller writes the shadow and Unmap copies it to the ring. The
         * other way round the shadow was read back from the ring, which is
         * uncached memory: a sixth of the drawing thread on a phone. */
        m->pData = r->shadow;
        m->RowPitch = m->DepthPitch = r->bd.ByteWidth;
        return S_OK;
    }
    if (mode == D3D11_MAP_WRITE_DISCARD) {
        /* a backing the GPU is done with, or a new one */
        int i, pick = -1;
        r->bk[r->cur].retired = am_vk.frame_count;
        for (i = 0; i < r->nbk; i++)
            if (i != r->cur && r->bk[i].retired != ~0ull && r->bk[i].retired + AM_VK_FRAMES <= am_vk.frame_count) {
                pick = i; break;
            }
        if (pick < 0) {
            if (r->nbk < 8 && backing_new(r)) pick = r->nbk - 1;
            else {   /* eight in flight: wait for the oldest */
                submit_now(0);
                vkDeviceWaitIdle(am_vk.device);
                rec();
                pick = (r->cur + 1) % r->nbk;
            }
        }
        r->cur = pick;
        r->bk[pick].retired = ~0ull;
        r->rbuf = r->bk[pick].b.buffer;
        r->rptr = (uint8_t *)r->bk[pick].b.map;
    }
    m->pData = r->rptr;
    m->RowPitch = m->DepthPitch = r->bd.ByteWidth;
    return S_OK;
}

void am11_Unmap(AmDevice *d, AmRes *r, UINT sub)
{
    (void)d; (void)sub;
    if (r && r->is_buffer && r->small && r->rptr)
        memcpy(r->rptr, r->shadow, r->bd.ByteWidth);
}

void am11_UpdateSubresource(AmDevice *d, AmRes *r, UINT sub, const D3D11_BOX *box, const void *data, UINT pitch, UINT dpitch)
{
    (void)d; (void)dpitch;
    if (!r || !data) return;
    rec();
    if (r->is_buffer) {
        if (r->small) {
            memcpy(r->shadow, data, r->bd.ByteWidth);
            r->ring_frame = ~0ull;
        } else {
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(am11_Map(d, r, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) memcpy(m.pData, data, r->bd.ByteWidth);
        }
        return;
    }
    if (!r->img) return;
    {
        uint32_t block, bytes = fmt_bytes(r->td.Format, &block);
        uint32_t mw = r->td.Width >> sub ? r->td.Width >> sub : 1, mh = r->td.Height >> sub ? r->td.Height >> sub : 1;
        uint32_t x = 0, y = 0, w = mw, h = mh, rows, row_bytes, i;
        VkBuffer buf;
        VkDeviceSize off;
        uint8_t *dst;
        VkBufferImageCopy rg;
        if (box) { x = box->left; y = box->top; w = box->right - box->left; h = box->bottom - box->top; }
        rows = (h + block - 1) / block;
        row_bytes = (w + block - 1) / block * bytes;
        dst = ring_alloc((VkDeviceSize)row_bytes * rows, 16, &buf, &off);
        if (!dst) return;
        for (i = 0; i < rows; i++) memcpy(dst + (size_t)i * row_bytes, (const uint8_t *)data + (size_t)i * pitch, row_bytes);
        clear_now(r);
        barrier(r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        memset(&rg, 0, sizeof rg);
        rg.bufferOffset = off;
        rg.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        rg.imageSubresource.mipLevel = sub;
        rg.imageSubresource.layerCount = 1;
        rg.imageOffset.x = (int32_t)x; rg.imageOffset.y = (int32_t)y;
        rg.imageExtent.width = w; rg.imageExtent.height = h; rg.imageExtent.depth = 1;
        vkCmdCopyBufferToImage(am_vk.cmd, buf, r->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
    }
}

void am11_GenerateMips(AmDevice *d, AmView *v)
{
    AmRes *r;
    uint32_t i;
    (void)d;
    if (!v || !(r = v->res) || !r->img || r->mips < 2) return;
    rec();
    uploads_drain();
    clear_now(r);
    barrier(r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    for (i = 1; i < r->mips; i++) {
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        VkImageBlit bl;
        int32_t sw = (int32_t)(r->td.Width >> (i - 1)), sh = (int32_t)(r->td.Height >> (i - 1));
        int32_t dw = (int32_t)(r->td.Width >> i), dh = (int32_t)(r->td.Height >> i);
        if (sw < 1) sw = 1;
        if (sh < 1) sh = 1;
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = r->img;
        b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        b.subresourceRange.baseMipLevel = i - 1;
        b.subresourceRange.levelCount = 1;
        b.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(am_vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, NULL, 0, NULL, 1, &b);
        memset(&bl, 0, sizeof bl);
        bl.srcSubresource.aspectMask = bl.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bl.srcSubresource.mipLevel = i - 1;
        bl.dstSubresource.mipLevel = i;
        bl.srcSubresource.layerCount = bl.dstSubresource.layerCount = 1;
        bl.srcOffsets[1].x = sw; bl.srcOffsets[1].y = sh; bl.srcOffsets[1].z = 1;
        bl.dstOffsets[1].x = dw; bl.dstOffsets[1].y = dh; bl.dstOffsets[1].z = 1;
        vkCmdBlitImage(am_vk.cmd, r->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       r->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    }
    {   /* every level to shader-read: 0..n-2 from SRC, the last from DST */
        VkImageMemoryBarrier b[2];
        memset(b, 0, sizeof b);
        for (i = 0; i < 2; i++) {
            b[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            b[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b[i].srcQueueFamilyIndex = b[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b[i].image = r->img;
            b[i].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            b[i].subresourceRange.layerCount = 1;
        }
        b[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b[0].subresourceRange.levelCount = r->mips - 1;
        b[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b[1].subresourceRange.baseMipLevel = r->mips - 1;
        b[1].subresourceRange.levelCount = 1;
        vkCmdPipelineBarrier(am_vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
                             0, 0, NULL, 0, NULL, 2, b);
        r->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
}

static void copy_region(AmRes *dst, uint32_t dmip, uint32_t x, uint32_t y, AmRes *src, uint32_t smip, const D3D11_BOX *box)
{
    VkImage simg;
    uint32_t sx = 0, sy = 0, w, h;
    rec();
    uploads_drain();
    if (!src || !dst) return;
    clear_now(src);
    w = src->td.Width >> smip ? src->td.Width >> smip : 1;
    h = src->td.Height >> smip ? src->td.Height >> smip : 1;
    if (src->backbuffer) {
        if (!am_vk_acquired()) return;
        simg = am_vk.sc_image[am_vk.image];
        w = am_vk.img_extent.width; h = am_vk.img_extent.height;
    } else simg = src->img;
    if (box) { sx = box->left; sy = box->top; w = box->right - box->left; h = box->bottom - box->top; }
    barrier(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    if (dst->stage.buffer) {             /* to the CPU's copy */
        VkBufferImageCopy rg;
        memset(&rg, 0, sizeof rg);
        rg.bufferOffset = (VkDeviceSize)y * dst->row_pitch + (VkDeviceSize)x * 4;
        rg.bufferRowLength = dst->td.Width;
        rg.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        rg.imageSubresource.mipLevel = smip;
        rg.imageSubresource.layerCount = 1;
        rg.imageOffset.x = (int32_t)sx; rg.imageOffset.y = (int32_t)sy;
        rg.imageExtent.width = w; rg.imageExtent.height = h; rg.imageExtent.depth = 1;
        vkCmdCopyImageToBuffer(am_vk.cmd, simg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->stage.buffer, 1, &rg);
        return;
    }
    if (!dst->img) return;
    clear_now(dst);
    barrier(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    {
        VkImageCopy c;
        memset(&c, 0, sizeof c);
        c.srcSubresource.aspectMask = c.dstSubresource.aspectMask = src->aspect & dst->aspect;
        c.srcSubresource.mipLevel = smip;
        c.dstSubresource.mipLevel = dmip;
        c.srcSubresource.layerCount = c.dstSubresource.layerCount = 1;
        c.srcOffset.x = (int32_t)sx; c.srcOffset.y = (int32_t)sy;
        c.dstOffset.x = (int32_t)x; c.dstOffset.y = (int32_t)y;
        c.extent.width = w; c.extent.height = h; c.extent.depth = 1;
        vkCmdCopyImage(am_vk.cmd, simg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       dst->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }
}

void am11_CopySubresourceRegion(AmDevice *d, AmRes *dst, UINT dsub, UINT x, UINT y, UINT z, AmRes *src, UINT ssub, const D3D11_BOX *box)
{
    (void)d; (void)z;
    copy_region(dst, dsub, x, y, src, ssub, box);
}

void am11_CopyResource(AmDevice *d, AmRes *dst, AmRes *src)
{
    uint32_t m, n;
    (void)d;
    if (!src || !dst) return;
    n = dst->stage.buffer || src->backbuffer ? 1 : (src->mips < dst->mips ? src->mips : dst->mips);
    for (m = 0; m < (n ? n : 1); m++) copy_region(dst, m, 0, 0, src, m, NULL);
}

/* ---- descriptors ------------------------------------------------------------------- */

static VkDescriptorSetLayout s_dsl;
static VkPipelineLayout      s_pl;
typedef struct { VkDescriptorPool *p; int n, cur; } Pools;
static Pools s_pools[AM_VK_FRAMES];

/* dummies for what a shader declares but the draw did not bind */
static AmVkBuffer   s_dummy_ubo, s_dummy_tb;
static VkBufferView s_dummy_tbv;
static AmRes       *s_dummy_tex;
static AmView      *s_dummy_srv;
static VkSampler    s_dummy_smp;

#define SET_CACHE 2048
typedef struct {
    VkBuffer     ubo[6];
    uint32_t     range[6];
    VkImageView  img[3];
    VkSampler    smp[2];
    VkBufferView tb;
} SetKey;
/* One table and pool for each frame in flight, kept from frame to frame (a race
 * binds much the same all the time): the sets are made anew once a bound object
 * has been destroyed, whose handle may come back as another's, or there are
 * SET_KEEP of them. */
#define SET_KEEP 1024
typedef struct { SetKey k; VkDescriptorSet s; int used; } SetEntry;
static SetEntry s_setcache[AM_VK_FRAMES][SET_CACHE];
static uint32_t s_set_dead[AM_VK_FRAMES], s_set_n[AM_VK_FRAMES];

static void sets_reset(void)
{
    int f = (int)am_vk.frame, i;
    if (s_set_dead[f] == s_dead && s_set_n[f] < SET_KEEP) return;
    s_set_dead[f] = s_dead;
    s_set_n[f] = 0;
    for (i = 0; i < s_pools[f].n; i++) vkResetDescriptorPool(am_vk.device, s_pools[f].p[i], 0);
    s_pools[f].cur = 0;
    memset(s_setcache[f], 0, sizeof s_setcache[f]);
}

static VkDescriptorSet set_alloc(void)
{
    int f = (int)am_vk.frame;
    for (;;) {
        if (s_pools[f].cur < s_pools[f].n) {
            VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            VkDescriptorSet s;
            ai.descriptorPool = s_pools[f].p[s_pools[f].cur];
            ai.descriptorSetCount = 1;
            ai.pSetLayouts = &s_dsl;
            if (vkAllocateDescriptorSets(am_vk.device, &ai, &s) == VK_SUCCESS) return s;
            s_pools[f].cur++;
            continue;
        }
        {
            VkDescriptorPoolSize ps[5];
            VkDescriptorPoolCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
            VkDescriptorPool *np = (VkDescriptorPool *)realloc(s_pools[f].p, (size_t)(s_pools[f].n + 1) * sizeof *np);
            const uint32_t sets = 4096;
            if (!np) return VK_NULL_HANDLE;
            s_pools[f].p = np;
            ps[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; ps[0].descriptorCount = sets * 6;
            ps[1].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;          ps[1].descriptorCount = sets * 3;
            ps[2].type = VK_DESCRIPTOR_TYPE_SAMPLER;                ps[2].descriptorCount = sets * 2;
            ps[3].type = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;   ps[3].descriptorCount = sets;
            ci.maxSets = sets;
            ci.poolSizeCount = 4;
            ci.pPoolSizes = ps;
            if (vkCreateDescriptorPool(am_vk.device, &ci, NULL, &np[s_pools[f].n]) != VK_SUCCESS) return VK_NULL_HANDLE;
            s_pools[f].n++;
        }
    }
}

/* A view of all of the buffer, or of one of its equal sections (d3d11_backend.c's vertex input ring, whose elements
 * are 16 bytes). */
static VkBufferView texel_view(const AmView *v)
{
    AmRes *r = v->res;
    Backing *b = &r->bk[r->cur];
    uint32_t k = v->buf_first ? v->buf_first / v->buf_num : 0;
    if (k >= TB_VIEWS) return s_dummy_tbv;
    if (!b->view[k]) {
        VkBufferViewCreateInfo ci = { VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO };
        ci.buffer = b->b.buffer;
        ci.format = v->buf_fmt;
        ci.offset = (VkDeviceSize)v->buf_first * 16;
        ci.range = v->buf_num ? (VkDeviceSize)v->buf_num * 16 : VK_WHOLE_SIZE;
        if (vkCreateBufferView(am_vk.device, &ci, NULL, &b->view[k]) != VK_SUCCESS) b->view[k] = VK_NULL_HANDLE;
    }
    return b->view[k] ? b->view[k] : s_dummy_tbv;
}

static uint32_t set_hash(const SetKey *k)
{
    const uint32_t *w = (const uint32_t *)k;
    uint32_t h = 2166136261u;
    size_t i;
    for (i = 0; i < sizeof *k / 4; i++) { h ^= w[i]; h *= 16777619u; }
    return h;
}

/* The bindings for the next draw, and their six dynamic offsets. */
static VkDescriptorSet bindings(uint32_t dyn[6])
{
    static const int ubo_stage[6] = { 0, 0, 0, 0, 1, 1 }, ubo_slot[6] = { 0, 1, 2, 3, 0, 1 };
    SetEntry *s_sets = s_setcache[am_vk.frame];
    SetKey k;
    int i;
    uint32_t h;
    memset(&k, 0, sizeof k);
    for (i = 0; i < 6; i++) {
        AmRes *b = C.cb[ubo_stage[i]][ubo_slot[i]];
        if (b && b->small) {
            small_current(b);
            k.ubo[i] = b->rbuf;
            k.range[i] = b->bd.ByteWidth;
            dyn[i] = (uint32_t)b->roff;
        } else if (b && b->nbk) {
            k.ubo[i] = b->rbuf;
            k.range[i] = b->bd.ByteWidth < s_ubo_max ? b->bd.ByteWidth : s_ubo_max;
            dyn[i] = 0;
        } else {
            k.ubo[i] = s_dummy_ubo.buffer;
            k.range[i] = s_ubo_max;
            dyn[i] = 0;
        }
    }
    for (i = 0; i < 3; i++) {
        AmView *v = C.srv[1][i];
        k.img[i] = (v && !v->buffer && v->iv && (!C.rtv || v->res != C.rtv->res)) ? v->iv : s_dummy_srv->iv;
    }
    for (i = 0; i < 2; i++) k.smp[i] = C.smp[1][i] ? C.smp[1][i]->s : s_dummy_smp;
    {
        AmView *v = C.srv[0][0];
        k.tb = (v && v->buffer && v->res->nbk) ? texel_view(v) : s_dummy_tbv;
    }

    if (s_set_dead[am_vk.frame] != s_dead) {     /* destroyed within the frame */
        memset(s_sets, 0, sizeof s_setcache[0]);
        s_set_dead[am_vk.frame] = s_dead;
    }
    h = set_hash(&k) & (SET_CACHE - 1);
    for (i = 0; i < 8; i++) {
        int s = (int)((h + (uint32_t)i) & (SET_CACHE - 1));
        if (!s_sets[s].used) { h = (uint32_t)s; break; }
        if (!memcmp(&s_sets[s].k, &k, sizeof k)) return s_sets[s].s;
        if (i == 7) h = (uint32_t)s;     /* full around here: replace */
    }
    {
        VkDescriptorSet set = set_alloc();
        VkWriteDescriptorSet w[12];
        VkDescriptorBufferInfo bi[6];
        VkDescriptorImageInfo ii[5];
        static const uint32_t ubo_binding[6] = { 0, 1, 2, 3, 8, 9 };
        int n = 0;
        if (!set) return VK_NULL_HANDLE;
        s_set_n[am_vk.frame]++;
        memset(w, 0, sizeof w);
        memset(ii, 0, sizeof ii);
        for (i = 0; i < 6; i++) {
            bi[i].buffer = k.ubo[i]; bi[i].offset = 0; bi[i].range = k.range[i];
            w[n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[n].dstSet = set; w[n].dstBinding = ubo_binding[i]; w[n].descriptorCount = 1;
            w[n].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            w[n].pBufferInfo = &bi[i];
            n++;
        }
        for (i = 0; i < 3; i++) {
            ii[i].imageView = k.img[i];
            ii[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            w[n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[n].dstSet = set; w[n].dstBinding = 16 + (uint32_t)i; w[n].descriptorCount = 1;
            w[n].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w[n].pImageInfo = &ii[i];
            n++;
        }
        for (i = 0; i < 2; i++) {
            ii[3 + i].sampler = k.smp[i];
            w[n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[n].dstSet = set; w[n].dstBinding = 32 + (uint32_t)i; w[n].descriptorCount = 1;
            w[n].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            w[n].pImageInfo = &ii[3 + i];
            n++;
        }
        w[n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[n].dstSet = set; w[n].dstBinding = 48; w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
        w[n].pTexelBufferView = &k.tb;
        n++;
        vkUpdateDescriptorSets(am_vk.device, (uint32_t)n, w, 0, NULL);
        s_sets[h].k = k;
        s_sets[h].s = set;
        s_sets[h].used = 1;
        return set;
    }
}

/* ---- pipelines ------------------------------------------------------------------------- */

typedef struct {
    uint64_t  vs, ps, il;
    uint32_t  stride, topo;
    VkFormat  cf, df;
    RasterKey r;
    BlendKey  b;
    DepthKey  d;
    uint8_t   pad[3];
} PipeKey;
typedef struct { PipeKey k; VkPipeline p; } PipeEntry;
static PipeEntry *s_pipes;
static uint32_t   s_npipes, s_cappipes;   /* open addressing, power of two */
static unsigned   s_pipes_made;

static uint32_t key_hash(const PipeKey *k)
{
    const uint8_t *b = (const uint8_t *)k;
    uint32_t h = 2166136261u;
    size_t i;
    for (i = 0; i < sizeof *k; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

static const void *s_generic_ps;          /* the back end's shader for every combiner program */
void am11_generic_ps(ID3D11PixelShader *ps) { s_generic_ps = ps; }

/* Pipelines the driver would not make: not asked for again, each try can take it seconds. */
static PipeKey  s_bad[32];
static unsigned s_nbad;

static int pipe_bad(const PipeKey *k)
{
    unsigned i;
    for (i = 0; i < s_nbad && i < 32; i++) if (!memcmp(&s_bad[i], k, sizeof *k)) return 1;
    return 0;
}

static VkPipeline pipe_make(const PipeKey *k)
{
    VkGraphicsPipelineCreateInfo gp = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    VkPipelineShaderStageCreateInfo st[2];
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkVertexInputBindingDescription vb;
    VkVertexInputAttributeDescription va[8];
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    VkPipelineColorBlendAttachmentState ba;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                             VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_DEPTH_BIAS };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    AmVkPipelineTarget tgt;
    VkPipeline p = VK_NULL_HANDLE;
    int i;

    memset(st, 0, sizeof st);
    st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = C.sh[0]->mod;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = C.sh[1]->mod;
    st[1].pName = "main";

    if (C.il && C.il->n) {
        vb.binding = 0; vb.stride = k->stride; vb.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        for (i = 0; i < C.il->n; i++) {
            va[i].location = (uint32_t)i; va[i].binding = 0;
            va[i].format = C.il->a[i].fmt; va[i].offset = C.il->a[i].offset;
        }
        vi.vertexBindingDescriptionCount = 1; vi.pVertexBindingDescriptions = &vb;
        vi.vertexAttributeDescriptionCount = (uint32_t)C.il->n; vi.pVertexAttributeDescriptions = va;
    }
    switch (k->topo) {
    case D3D11_PRIMITIVE_TOPOLOGY_POINTLIST:     ia.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    case D3D11_PRIMITIVE_TOPOLOGY_LINELIST:      ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
    case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP:     ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
    case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP: ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
    default:                                     ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    }
    vp.viewportCount = vp.scissorCount = 1;
    rs.depthClampEnable = k->r.clamp;
    rs.polygonMode = k->r.fill ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    rs.cullMode = k->r.cull == 1 ? VK_CULL_MODE_FRONT_BIT : k->r.cull == 2 ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    /* The shaders flip y (glslang's invert_y) where D3D's viewport would:
     * the picture lands on the same pixels, so the winding is D3D's. */
    rs.frontFace = k->r.front_ccw ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    rs.depthBiasEnable = k->r.bias;
    rs.lineWidth = 1.0f;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    if (k->df != VK_FORMAT_UNDEFINED) {
        ds.depthTestEnable = k->d.test;
        ds.depthWriteEnable = k->d.write;
        ds.depthCompareOp = (VkCompareOp)k->d.func;
        ds.stencilTestEnable = k->d.sten;
        ds.front.failOp = (VkStencilOp)k->d.ff; ds.front.depthFailOp = (VkStencilOp)k->d.fdf;
        ds.front.passOp = (VkStencilOp)k->d.fp; ds.front.compareOp = (VkCompareOp)k->d.ffn;
        ds.front.compareMask = k->d.rmask; ds.front.writeMask = k->d.wmask;
        ds.back.failOp = (VkStencilOp)k->d.bf; ds.back.depthFailOp = (VkStencilOp)k->d.bdf;
        ds.back.passOp = (VkStencilOp)k->d.bp; ds.back.compareOp = (VkCompareOp)k->d.bfn;
        ds.back.compareMask = k->d.rmask; ds.back.writeMask = k->d.wmask;
    }
    memset(&ba, 0, sizeof ba);
    ba.blendEnable = k->b.en;
    ba.srcColorBlendFactor = (VkBlendFactor)k->b.src; ba.dstColorBlendFactor = (VkBlendFactor)k->b.dst;
    ba.colorBlendOp = (VkBlendOp)k->b.op;
    ba.srcAlphaBlendFactor = (VkBlendFactor)k->b.srca; ba.dstAlphaBlendFactor = (VkBlendFactor)k->b.dsta;
    ba.alphaBlendOp = (VkBlendOp)k->b.opa;
    ba.colorWriteMask = k->b.mask;
    cb.attachmentCount = 1;
    cb.pAttachments = &ba;
    dy.dynamicStateCount = sizeof dyn / sizeof dyn[0];
    dy.pDynamicStates = dyn;

    gp.stageCount = 2;
    gp.pStages = st;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &dy;
    gp.layout = s_pl;
    am_vk_pipeline_target(&tgt, k->cf, k->df, &gp);
    {
        extern void am_vk_generic_failed(void);
        static int test = -1;
        int generic = (const void *)C.sh[1] == s_generic_ps;
        Uint64 t0 = SDL_GetTicks();
        VkResult r;
        if (test < 0) { const char *e = getenv("AM_VK_GENERIC"); test = e && !strcmp(e, "fail"); }
        if (test && generic) { SDL_Delay(2000); r = VK_ERROR_OUT_OF_HOST_MEMORY; }
        else r = vkCreateGraphicsPipelines(am_vk.device, am_vk.pipeline_cache, 1, &gp, NULL, &p);
        if (r != VK_SUCCESS) {
            static int told;
            if (told++ < 8) LOG("pipeline creation failed (%d) after %u ms: %s", (int)r, (unsigned)(SDL_GetTicks() - t0),
                                generic ? "the combiner shader for all programs, not used from now on" : "left out");
            s_bad[s_nbad++ & 31] = *k;
            if (generic) am_vk_generic_failed();
            return VK_NULL_HANDLE;
        }
    }
    s_pipes_made++;
    return p;
}

static VkPipeline pipeline(void)
{
    PipeKey k;
    uint32_t h, i;
    static const BlendKey bdef = { 0, 0, 0, 0, 0, 0, 0, 15 };
    static const DepthKey ddef = { 1, 1, VK_COMPARE_OP_LESS, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    static const RasterKey rdef = { 2, 0, 0, 0, 0 };

    memset(&k, 0, sizeof k);
    k.vs = C.sh[0]->o.id;
    k.ps = C.sh[1]->o.id;
    k.il = C.il ? C.il->o.id : 0;
    k.stride = C.il ? C.stride : 0;
    k.topo = (uint32_t)C.topo;
    k.cf = P.cres->backbuffer ? am_vk.sc_format : P.cres->fmt;
    k.df = P.dres ? P.dres->fmt : VK_FORMAT_UNDEFINED;
    k.r = C.rs ? C.rs->k : rdef;
    k.b = C.bs ? C.bs->k : bdef;
    k.d = C.ds ? C.ds->k : ddef;

    if (s_npipes * 2 >= s_cappipes) {     /* grow */
        uint32_t cap = s_cappipes ? s_cappipes * 2 : 1024, j;
        PipeEntry *n = (PipeEntry *)calloc(cap, sizeof *n);
        if (!n) return VK_NULL_HANDLE;
        for (j = 0; j < s_cappipes; j++)
            if (s_pipes[j].p) {
                uint32_t q = key_hash(&s_pipes[j].k) & (cap - 1);
                while (n[q].p) q = (q + 1) & (cap - 1);
                n[q] = s_pipes[j];
            }
        free(s_pipes);
        s_pipes = n;
        s_cappipes = cap;
    }
    h = key_hash(&k) & (s_cappipes - 1);
    for (i = h;; i = (i + 1) & (s_cappipes - 1)) {
        if (!s_pipes[i].p) break;
        if (!memcmp(&s_pipes[i].k, &k, sizeof k)) return s_pipes[i].p;
    }
    if (pipe_bad(&k)) return VK_NULL_HANDLE;
    s_pipes[i].k = k;
    s_pipes[i].p = pipe_make(&k);
    if (!s_pipes[i].p) return VK_NULL_HANDLE;
    s_npipes++;
    return s_pipes[i].p;
}

/* ---- passes and draws --------------------------------------------------------------- */

static int begin_pass_for(AmView *rtv, AmView *dsv)
{
    AmVkPass p;
    AmRes *cr = rtv ? rtv->res : NULL, *dr = dsv ? dsv->res : NULL;
    VkImageView cv;
    uint32_t w, h;
    if (!cr) return 0;
    if (cr->backbuffer) {
        if (!acquire_bb()) return 0;
        cv = am_vk.sc_view[am_vk.image];
        w = am_vk.img_extent.width; h = am_vk.img_extent.height;
    } else {
        cv = rtv->iv;
        w = cr->td.Width; h = cr->td.Height;
    }
    if (dr && (dr->td.Width < w || dr->td.Height < h)) {
        if (dr->td.Width < w) w = dr->td.Width;
        if (dr->td.Height < h) h = dr->td.Height;
    }
    if (P.open && P.cv == cv && P.dv == (dsv ? dsv->iv : VK_NULL_HANDLE)) return 1;
    end_pass();
    barrier(cr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (dr) barrier(dr, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    /* A pass after another one on the same images: the earlier writes first
     * (dynamic rendering has no implicit dependency between instances). */
    if (am_vk.path13) {
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                         | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        vkCmdPipelineBarrier(am_vk.cmd,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
                             | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    memset(&p, 0, sizeof p);
    p.color_view = cv;
    p.color_format = cr->backbuffer ? am_vk.sc_format : cr->fmt;
    p.color_clear = cr->pend_c;
    memcpy(p.clear_color, cr->clear_c, sizeof p.clear_color);
    if (dr) {
        p.depth_view = dsv->iv;
        p.depth_format = dr->fmt;
        p.depth_clear = dr->pend_d;
        p.clear_depth = dr->clear_depth;
        p.clear_stencil = dr->clear_stencil;
        dr->pend_d = 0;
    }
    cr->pend_c = 0;
    p.extent.width = w; p.extent.height = h;
    if (s_pt_on)
        fprintf(stderr, "[PASS] %s %p %ux%u %s, depth %p %s\n", cr->backbuffer ? "window" : "image", (void *)cr, w, h,
                p.color_clear ? "clear" : "load", (void *)dr, !dr ? "-" : p.depth_clear ? "clear" : "load");
    am_vk_begin_pass(am_vk.cmd, &p);
    P.open = 1;
    P.cv = cv;
    P.dv = dsv ? dsv->iv : VK_NULL_HANDLE;
    P.cres = cr;
    P.dres = dr;
    P.w = w; P.h = h;
    E.vp = E.sc = E.bf = E.sref = E.bias = 0;
    E.pipe = VK_NULL_HANDLE;
    E.set = VK_NULL_HANDLE;
    E.vb = E.ib = VK_NULL_HANDLE;
    return 1;
}

#define DRAWS_PER_SUBMIT 20000

static int draw_prepare(int indexed)
{
    VkPipeline pipe;
    VkDescriptorSet set;
    uint32_t dyn[6];
    int i, st;

    if (!C.sh[0] || !C.sh[1] || !C.rtv) return 0;
    rec();
    garbage_to_frame();
    uploads_drain();
    /* what is read must be readable, before the pass */
    for (st = 0; st < 2; st++)
        for (i = 0; i < 3; i++) {
            AmView *v = C.srv[st][i];
            if (v && !v->buffer && v->res->img && (!C.rtv || v->res != C.rtv->res)
                && v->res != (C.dsv ? C.dsv->res : NULL)) {
                clear_now(v->res);
                barrier(v->res, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
        }
    if (s_dummy_tex->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        barrier(s_dummy_tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!begin_pass_for(C.rtv, C.dsv)) return 0;

    pipe = pipeline();
    if (!pipe) return 0;
    if (pipe != E.pipe) {
        vkCmdBindPipeline(am_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        E.pipe = pipe;
    }
    set = bindings(dyn);
    if (!set) return 0;
    if (set != E.set || memcmp(dyn, E.dyn, sizeof dyn)) {
        vkCmdBindDescriptorSets(am_vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_pl, 0, 1, &set, 6, dyn);
        E.set = set;
        memcpy(E.dyn, dyn, sizeof dyn);
    }
    if (!E.vp) {
        VkViewport vp = C.vp;
        if (vp.width <= 0.0f || vp.height <= 0.0f) { vp.x = vp.y = 0; vp.width = (float)P.w; vp.height = (float)P.h; vp.maxDepth = 1; }
        if (P.cres->backbuffer && am_vk.turn) {
            VkViewport a = vp;
            float W = (float)am_vk.extent.width, H = (float)am_vk.extent.height;
            if (am_vk.turn == 90) { vp.x = H - a.y - a.height; vp.y = a.x; vp.width = a.height; vp.height = a.width; }
            else if (am_vk.turn == 270) { vp.x = a.y; vp.y = W - a.x - a.width; vp.width = a.height; vp.height = a.width; }
            else { vp.x = W - a.x - a.width; vp.y = H - a.y - a.height; }
        }
        vkCmdSetViewport(am_vk.cmd, 0, 1, &vp);
        E.vp = 1;
    }
    if (!E.sc) {
        VkRect2D sc;
        if (C.rs && C.rs->scissor) sc = C.sc;
        else { sc.offset.x = sc.offset.y = 0; sc.extent.width = P.w; sc.extent.height = P.h; }
        vkCmdSetScissor(am_vk.cmd, 0, 1, &sc);
        E.sc = 1;
    }
    if (!E.bf) { vkCmdSetBlendConstants(am_vk.cmd, C.bf); E.bf = 1; }
    if (!E.sref) { vkCmdSetStencilReference(am_vk.cmd, VK_STENCIL_FACE_FRONT_AND_BACK, C.sref); E.sref = 1; }
    if (!E.bias) {
        vkCmdSetDepthBias(am_vk.cmd, C.rs ? C.rs->bias : 0.0f, C.rs ? C.rs->bias_clamp : 0.0f, C.rs ? C.rs->slope : 0.0f);
        E.bias = 1;
    }
    if (C.il && C.vb) {
        VkBuffer b;
        VkDeviceSize off;
        if (C.vb->small) { small_current(C.vb); b = C.vb->rbuf; off = C.vb->roff + C.vb_off; }
        else { b = C.vb->rbuf; off = C.vb_off; }
        if (b != E.vb || off != E.vb_off) {
            vkCmdBindVertexBuffers(am_vk.cmd, 0, 1, &b, &off);
            E.vb = b; E.vb_off = off;
        }
    }
    if (indexed) {
        VkBuffer b;
        VkDeviceSize off;
        if (!C.ib) return 0;
        if (C.ib->small) { small_current(C.ib); b = C.ib->rbuf; off = C.ib->roff + C.ib_off; }
        else { b = C.ib->rbuf; off = C.ib_off; }
        if (b != E.ib || off != E.ib_off || C.it != E.it) {
            vkCmdBindIndexBuffer(am_vk.cmd, b, off, C.it);
            E.ib = b; E.ib_off = off; E.it = C.it;
        }
    }
    return 1;
}

static void maybe_flush(void)
{
    /* No Present for a long while (loading): run what is recorded, so the
     * rings and pools do not grow without end. The window's image, if held,
     * stays held. */
    if (++s_draws_since_submit >= DRAWS_PER_SUBMIT) submit_now(0);
}

void am11_Draw(AmDevice *d, UINT n, UINT first)
{
    (void)d;
    if (!n || !draw_prepare(0)) return;
    vkCmdDraw(am_vk.cmd, n, 1, first, 0);
    s_pt_draws++; s_pt_idx += n;
    maybe_flush();
}

void am11_DrawIndexed(AmDevice *d, UINT n, UINT first, INT base)
{
    (void)d;
    if (!n || !draw_prepare(1)) return;
    vkCmdDrawIndexed(am_vk.cmd, n, 1, first, base, 0);
    s_pt_draws++; s_pt_idx += n;
    maybe_flush();
}

/* ---- clears ------------------------------------------------------------------------------ */

static int in_pass(AmView *v)
{
    if (!P.open || !v) return 0;
    if (v->type == 2) return P.dres == v->res && P.dv == v->iv;
    return P.cres == v->res;
}

void am11_ClearRenderTargetView(AmDevice *d, AmView *v, const FLOAT c[4])
{
    (void)d;
    if (!v) return;
    rec();
    if (in_pass(v)) {
        VkClearAttachment a;
        VkClearRect r;
        a.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        a.colorAttachment = 0;
        memcpy(a.clearValue.color.float32, c, 4 * sizeof(float));
        r.rect.offset.x = r.rect.offset.y = 0;
        r.rect.extent.width = P.w; r.rect.extent.height = P.h;
        r.baseArrayLayer = 0; r.layerCount = 1;
        vkCmdClearAttachments(am_vk.cmd, 1, &a, 1, &r);
        return;
    }
    v->res->pend_c = 1;               /* the next pass's load op */
    memcpy(v->res->clear_c, c, sizeof v->res->clear_c);
}

void am11_ClearView(AmDevice *d, AmView *v, const FLOAT c[4], const D3D11_RECT *rects, UINT n)
{
    UINT i;
    (void)d;
    if (!v || !n) return;
    rec();
    uploads_drain();
    if (!in_pass(v)) {
        /* a pass on that target alone; the next draw to it with depth starts another */
        if (!begin_pass_for(v, NULL)) return;
    }
    for (i = 0; i < n; i++) {
        VkClearAttachment a;
        VkClearRect r;
        int32_t x0 = rects[i].left < 0 ? 0 : rects[i].left, y0 = rects[i].top < 0 ? 0 : rects[i].top;
        int32_t x1 = rects[i].right > (int32_t)P.w ? (int32_t)P.w : rects[i].right;
        int32_t y1 = rects[i].bottom > (int32_t)P.h ? (int32_t)P.h : rects[i].bottom;
        if (x1 <= x0 || y1 <= y0) continue;
        a.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        a.colorAttachment = 0;
        memcpy(a.clearValue.color.float32, c, 4 * sizeof(float));
        r.rect.offset.x = x0; r.rect.offset.y = y0;
        r.rect.extent.width = (uint32_t)(x1 - x0); r.rect.extent.height = (uint32_t)(y1 - y0);
        r.baseArrayLayer = 0; r.layerCount = 1;
        vkCmdClearAttachments(am_vk.cmd, 1, &a, 1, &r);
    }
}

void am11_ClearDepthStencilView(AmDevice *d, AmView *v, UINT flags, FLOAT depth, UINT8 stencil)
{
    AmRes *r;
    VkImageAspectFlags asp = 0;
    (void)d;
    if (!v || !(r = v->res)) return;
    rec();
    if (flags & D3D11_CLEAR_DEPTH) asp |= VK_IMAGE_ASPECT_DEPTH_BIT;
    if ((flags & D3D11_CLEAR_STENCIL) && (r->aspect & VK_IMAGE_ASPECT_STENCIL_BIT)) asp |= VK_IMAGE_ASPECT_STENCIL_BIT;
    if (!asp) return;
    if (in_pass(v)) {
        VkClearAttachment a;
        VkClearRect cr;
        a.aspectMask = asp;
        a.colorAttachment = 0;
        a.clearValue.depthStencil.depth = depth;
        a.clearValue.depthStencil.stencil = stencil;
        cr.rect.offset.x = cr.rect.offset.y = 0;
        cr.rect.extent.width = P.w; cr.rect.extent.height = P.h;
        cr.baseArrayLayer = 0; cr.layerCount = 1;
        vkCmdClearAttachments(am_vk.cmd, 1, &a, 1, &cr);
        return;
    }
    if (asp == r->aspect) {           /* the whole thing: the next pass's load op */
        r->pend_d = 1;
        r->clear_depth = depth;
        r->clear_stencil = stencil;
        return;
    }
    {
        VkClearDepthStencilValue dv;
        VkImageSubresourceRange sr;
        clear_now(r);
        barrier(r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        dv.depth = depth; dv.stencil = stencil;
        memset(&sr, 0, sizeof sr);
        sr.aspectMask = asp; sr.levelCount = 1; sr.layerCount = 1;
        vkCmdClearDepthStencilImage(am_vk.cmd, r->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &dv, 1, &sr);
    }
}

/* ---- the swap chain -------------------------------------------------------------------- */

static void submit_now(int present)
{
    if (!s_rec) return;
    end_pass();
    garbage_to_frame();
    if (present && am_vk_acquired()) {
        clear_now(&s_bb);
        barrier(&s_bb, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    am_vk_submit(present);
    s_rec = 0;
    P.open = 0;
    /* small buffers' ring copies belong to the slot just submitted */
}

/* How far the picture has to be turned as it is drawn into the window (am_vk.turn); this frame's image is had first,
 * for that is when a turned tablet shows. */
int am11_window_turn(void)
{
    if (!am_vk_acquired()) { rec(); if (!acquire_bb()) return 0; }
    return am_vk.turn;
}

HRESULT am11_Present(AmSwap *s, UINT sync, UINT flags)
{
    (void)s; (void)flags;
    am_vk_set_vsync(sync != 0);
    rec();
    uploads_drain();
    if (am_vk_acquired()) {
        submit_now(1);
    } else submit_now(0);
    passes_frame();
#ifdef __ANDROID__
    { extern void am_vk_pipes_frame(unsigned made); am_vk_pipes_frame(s_pipes_made); }     /* am_vk_shader.c */
#endif
    return S_OK;
}

HRESULT am11_ResizeBuffers(AmSwap *s)
{
    (void)s;
    am_vk_resized();
    return S_OK;
}

HRESULT am11_GetBuffer(AmSwap *s, AmRes **out)
{
    *out = s->bb;
    am11_AddRef(s->bb);
    return S_OK;
}

HRESULT am11_GetFrameStatistics(AmSwap *s, DXGI_FRAME_STATISTICS *st)
{
    (void)s;
    memset(st, 0, sizeof *st);
    return E_FAIL;
}

/* ---- bring-up -------------------------------------------------------------------------- */

static char s_adapter[320];

const char *am11_adapter_name(void) { return s_adapter; }

HRESULT am11_create(SDL_Window *window, int vsync, ID3D11Device **dev, ID3D11DeviceContext **ctx, IDXGISwapChain **swap)
{
    VkDescriptorSetLayoutBinding b[12];
    VkDescriptorSetLayoutCreateInfo dl = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkFormatProperties fp;
    int i, n = 0;

    if (!am_vk_init(window, vsync)) return E_FAIL;
    snprintf(s_adapter, sizeof s_adapter, "%s, Vulkan %u.%u (%s path)", am_vk.props.deviceName,
             VK_API_VERSION_MAJOR(am_vk.api), VK_API_VERSION_MINOR(am_vk.api),
             am_vk.path13 ? "dynamic rendering" : "render pass");
    s_ubo_align = am_vk.props.limits.minUniformBufferOffsetAlignment;
    if (s_ubo_align < 16) s_ubo_align = 16;
    s_ubo_max = am_vk.props.limits.maxUniformBufferRange < SMALL_BUFFER
              ? am_vk.props.limits.maxUniformBufferRange : SMALL_BUFFER;

    /* AMD has no D24S8 to render to: 32-bit float depth instead */
    vkGetPhysicalDeviceFormatProperties(am_vk.phys, VK_FORMAT_D24_UNORM_S8_UINT, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        s_depth_format = VK_FORMAT_D32_SFLOAT_S8_UINT;

    memset(b, 0, sizeof b);
    for (i = 0; i < 4; i++, n++) {
        b[n].binding = (uint32_t)i; b[n].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        b[n].descriptorCount = 1; b[n].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    }
    for (i = 0; i < 2; i++, n++) {
        b[n].binding = 8 + (uint32_t)i; b[n].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        b[n].descriptorCount = 1; b[n].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    for (i = 0; i < 3; i++, n++) {
        b[n].binding = 16 + (uint32_t)i; b[n].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        b[n].descriptorCount = 1; b[n].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    for (i = 0; i < 2; i++, n++) {
        b[n].binding = 32 + (uint32_t)i; b[n].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        b[n].descriptorCount = 1; b[n].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    b[n].binding = 48; b[n].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
    b[n].descriptorCount = 1; b[n].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    n++;
    dl.bindingCount = (uint32_t)n;
    dl.pBindings = b;
    if (vkCreateDescriptorSetLayout(am_vk.device, &dl, NULL, &s_dsl) != VK_SUCCESS) return E_FAIL;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &s_dsl;
    if (vkCreatePipelineLayout(am_vk.device, &pl, NULL, &s_pl) != VK_SUCCESS) return E_FAIL;

    /* dummies */
    if (!am_vk_buffer(&s_dummy_ubo, SMALL_BUFFER, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) return E_FAIL;
    memset(s_dummy_ubo.map, 0, SMALL_BUFFER);
    if (!am_vk_buffer(&s_dummy_tb, 256, VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) return E_FAIL;
    memset(s_dummy_tb.map, 0, 256);
    {
        VkBufferViewCreateInfo ci = { VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO };
        ci.buffer = s_dummy_tb.buffer;
        ci.format = VK_FORMAT_R32G32B32A32_SFLOAT;
        ci.range = VK_WHOLE_SIZE;
        if (vkCreateBufferView(am_vk.device, &ci, NULL, &s_dummy_tbv) != VK_SUCCESS) return E_FAIL;
    }
    {
        D3D11_TEXTURE2D_DESC td;
        D3D11_SUBRESOURCE_DATA sd;
        uint32_t px = 0;
        memset(&td, 0, sizeof td);
        td.Width = td.Height = 1; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        sd.pSysMem = &px; sd.SysMemPitch = 4; sd.SysMemSlicePitch = 0;
        if (FAILED(am11_CreateTexture2D(&s_device, &td, &sd, &s_dummy_tex))
            || FAILED(am11_CreateShaderResourceView(&s_device, s_dummy_tex, NULL, &s_dummy_srv))) return E_FAIL;
    }
    {
        VkSamplerCreateInfo ci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        ci.magFilter = ci.minFilter = VK_FILTER_LINEAR;
        ci.addressModeU = ci.addressModeV = ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.maxLod = VK_LOD_CLAMP_NONE;
        if (vkCreateSampler(am_vk.device, &ci, NULL, &s_dummy_smp) != VK_SUCCESS) return E_FAIL;
    }

    obj_init(&s_device.o, K_DEVICE);
    obj_init(&s_swap.o, K_SWAP);
    obj_init(&s_bb.o, K_TEX);
    s_bb.backbuffer = 1;
    s_bb.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    s_bb.td.Width = am_vk.extent.width;
    s_bb.td.Height = am_vk.extent.height;
    s_bb.td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    s_bb.mips = 1;
    s_swap.bb = &s_bb;
    for (i = 0; i < AM_VK_MAX_IMAGES; i++) s_bb_layout[i] = VK_IMAGE_LAYOUT_UNDEFINED;
    *dev = &s_device;
    *ctx = &s_device;
    *swap = &s_swap;
    return S_OK;
}

/* Statistics for the renderer's log line. */
void am11_stats(unsigned *pipelines, unsigned long long *image_mb)
{
    *pipelines = s_pipes_made;
    *image_mb = (unsigned long long)(s_mem_used >> 20);
}
