/*
 * Auto Modellista: Vulkan core (instance, device, swap chain, frames, passes).
 *
 * Vulkan 1.3 with a fallback to 1.1:
 *   - the 1.3 path renders with dynamic rendering (vkCmdBeginRendering) and
 *     records barriers with synchronization2 (vkCmdPipelineBarrier2);
 *   - the 1.1 path uses render passes and framebuffers (cached here) and
 *     vkCmdPipelineBarrier.
 * The rest of the renderer calls am_vk_begin_pass / am_vk_barrier and does
 * not care which path runs. Pipelines take am_vk_pipeline_target(), which
 * fills in VkPipelineRenderingCreateInfo (1.3) or a compatible render pass
 * (1.1).
 *
 * Settings (environment or automodellista.ini [settings]):
 *   AM_VK_API=1.1        force the 1.1 path on a 1.3 device (testing)
 *   AM_VK_VALIDATE=1     Khronos validation layer, if installed
 *   AM_VK_DEVICE=<n>     pick physical device n (vulkaninfo order)
 *
 * Everything here runs on one thread (the renderer's), except
 * am_vk_init, which the window's thread may call.
 */
#ifndef AM_VK_H
#define AM_VK_H

#include <stdint.h>
#include "volk.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AM_VK_FRAMES      2     /* frames in flight */
#define AM_VK_MAX_IMAGES  8     /* swap-chain images */

typedef struct SDL_Window SDL_Window;

typedef struct {
    VkInstance        instance;
    VkPhysicalDevice  phys;
    VkDevice          device;
    VkQueue           queue;
    uint32_t          queue_family;
    uint32_t          api;            /* the version the device runs at: 1.1 or 1.3 */
    int               path13;         /* dynamic rendering + synchronization2 */
    VkPhysicalDeviceProperties       props;
    VkPhysicalDeviceMemoryProperties mem;
    VkPipelineCache   pipeline_cache;
    int               feat_depth_clamp, feat_clip_distance, feat_bc, feat_astc, feat_aniso;

    SDL_Window       *window;
    VkSurfaceKHR      surface;
    VkSwapchainKHR    swapchain;
    VkFormat          sc_format;
    VkColorSpaceKHR   sc_space;
    VkExtent2D        extent;         /* the window's picture */
    VkExtent2D        img_extent;     /* the swap-chain images: the same, or its sides swapped (turn 90, 270) */
    int               turn;           /* degrees clockwise the picture is drawn turned into them (Android: the panel is
                                       * upright, and turning the picture ourselves saves the system a pass of its own) */
    int               turn_on;
    VkSurfaceTransformFlagBitsKHR transform;
    VkPresentModeKHR  present_mode;
    uint32_t          sc_count;
    VkImage           sc_image[AM_VK_MAX_IMAGES];
    VkImageView       sc_view[AM_VK_MAX_IMAGES];
    VkSemaphore       sc_done[AM_VK_MAX_IMAGES];   /* rendering done, per image */
    int               vsync;
    int               sc_stale;                     /* recreate before the next frame */

    /* the frame being recorded */
    uint32_t          frame;          /* 0 .. AM_VK_FRAMES-1 */
    uint64_t          frame_count;    /* frames submitted */
    uint32_t          image;          /* acquired swap-chain image */
    VkCommandBuffer   cmd;            /* recording, between frame_begin and frame_end */
} AmVk;

extern AmVk am_vk;

/* Bring Vulkan up on an SDL3 window (created with SDL_WINDOW_VULKAN).
 * Returns 1 on success; on failure logs why and returns 0. */
int  am_vk_init(SDL_Window *window, int vsync);
void am_vk_shutdown(void);
/* vsync on/off: the swap chain is remade before the next frame. */
void am_vk_set_vsync(int on);
/* The window changed size: remade before the next frame. */
void am_vk_resized(void);

/* The split form, for a renderer that records before it knows it will
 * draw to the window (the D3D11 layer):
 *   am_vk_begin    waits for the slot and starts am_vk.cmd (no-op if started)
 *   am_vk_acquire  takes a swap-chain image (am_vk.image) if none is held;
 *                  0 when there is none (minimised). Its layout is UNDEFINED.
 *   am_vk_submit   ends and submits am_vk.cmd; with present (and an image
 *                  held, left in PRESENT_SRC) presents it. Moves to the next
 *                  slot; an image not presented stays held.
 *   am_vk_flush_wait  submits, waits for the GPU, and starts recording again
 *                  (a CPU read of what was drawn). */
int  am_vk_begin(void);
int  am_vk_acquire(void);
int  am_vk_acquired(void);
void am_vk_submit(int present);
void am_vk_flush_wait(void);

/* AM_VK_STATS=1: time blocked in Vulkan, by cause, logged every 5 s. */
enum { AM_VK_STAT_FENCE, AM_VK_STAT_ACQUIRE, AM_VK_STAT_PRESENT, AM_VK_STAT_READBACK, AM_VK_STAT_SUBMIT, AM_VK_STAT_N };
void am_vk_stat(int which, uint64_t ns);

/* Start a frame: waits for its slot, acquires a swap-chain image and starts
 * the command buffer (am_vk.cmd). Returns 0 when there is nothing to draw
 * to (minimised), in which case don't call am_vk_frame_end. The acquired
 * image is in UNDEFINED layout: the caller moves it to COLOR_ATTACHMENT
 * (or TRANSFER_DST) and leaves it in PRESENT_SRC. */
int  am_vk_frame_begin(void);
/* Submit and present the frame. */
void am_vk_frame_end(void);
/* Work to run once the frame being recorded is done on the GPU (freeing a
 * buffer or image that frame still uses). */
void am_vk_defer(void (*fn)(void *), void *arg);
/* Wait for the GPU to go idle. */
void am_vk_wait_idle(void);

/* Image layout transition with the stages and accesses implied by the two
 * layouts. aspect: VK_IMAGE_ASPECT_COLOR_BIT or DEPTH|STENCIL. */
void am_vk_barrier(VkCommandBuffer cb, VkImage image, VkImageAspectFlags aspect,
                   VkImageLayout from, VkImageLayout to);

/* A pass: one colour attachment and an optional depth/stencil one, both in
 * ATTACHMENT_OPTIMAL layout on entry and on exit. */
typedef struct {
    VkImageView  color_view;
    VkFormat     color_format;
    int          color_clear;           /* 1 clear, 0 load */
    float        clear_color[4];
    VkImageView  depth_view;            /* VK_NULL_HANDLE: none */
    VkFormat     depth_format;
    int          depth_clear;           /* clears depth and stencil */
    float        clear_depth;
    uint32_t     clear_stencil;
    VkExtent2D   extent;
} AmVkPass;

void am_vk_begin_pass(VkCommandBuffer cb, const AmVkPass *p);
void am_vk_end_pass(VkCommandBuffer cb);
/* A view about to be destroyed: drop the framebuffers (1.1 path) that use it. */
void am_vk_forget_view(VkImageView view);

/* What a graphics pipeline needs to know about the attachments it draws
 * to. Fill gp->pNext / gp->renderPass from it before vkCreateGraphicsPipelines. */
typedef struct {
    VkPipelineRenderingCreateInfo rendering;   /* 1.3 path */
    VkFormat      color_format;
    VkRenderPass  render_pass;                 /* 1.1 path */
} AmVkPipelineTarget;
void am_vk_pipeline_target(AmVkPipelineTarget *t, VkFormat color, VkFormat depth,
                           VkGraphicsPipelineCreateInfo *gp);

/* Memory: a type index with these bits, or -1. */
int  am_vk_memory_type(uint32_t type_bits, VkMemoryPropertyFlags want);
/* A buffer with its own memory, mapped when host visible. */
typedef struct {
    VkBuffer       buffer;
    VkDeviceMemory memory;
    VkDeviceSize   size;
    void          *map;
} AmVkBuffer;
int  am_vk_buffer(AmVkBuffer *b, VkDeviceSize size, VkBufferUsageFlags usage,
                  VkMemoryPropertyFlags props);
void am_vk_buffer_free(AmVkBuffer *b);

/* HLSL (Shader Model 4/5 as the D3D11 back end writes it) to a shader
 * module, through glslang. stage: VK_SHADER_STAGE_VERTEX_BIT or
 * FRAGMENT_BIT. Register bindings: b# -> binding #, t# -> 16 + #,
 * s# -> 32 + #, all in set 0. The vertex shader's clip-space y is flipped
 * for Vulkan, so D3D-style HLSL draws the right way up. Returns
 * VK_NULL_HANDLE and logs the compiler's message on failure. */
VkShaderModule am_vk_shader_hlsl(const char *src, size_t len, const char *name,
                                 const char *entry, VkShaderStageFlagBits stage);
/* The same to SPIR-V words (malloc'd, *n of them), without a module, with
 * the binding layout per stage the D3D11 layer uses:
 *   vertex:   b# -> #,      t# -> 48 + #, s# -> 56 + #
 *   fragment: b# -> 8 + #,  t# -> 16 + #, s# -> 32 + #
 * On failure returns NULL and, if log is given, a malloc'd message there. */
uint32_t *am_vk_hlsl_spirv(const char *src, size_t len, const char *name, const char *entry,
                           VkShaderStageFlagBits stage, size_t *n, char **log);
#define AM_VK_BIND_CBUFFER  0u
#define AM_VK_BIND_TEXTURE 16u
#define AM_VK_BIND_SAMPLER 32u

#ifdef __cplusplus
}
#endif

#endif /* AM_VK_H */
