/*
 * Auto Modellista: Vulkan core. See am_vk.h.
 */
#define VOLK_IMPLEMENTATION
#include "am_vk.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>

AmVk am_vk;

#define LOG(...) do { fprintf(stderr, "  [VK] " __VA_ARGS__); fputc('\n', stderr); fflush(stderr); } while (0)
#define VKV(v) VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v)

/* ---- per-frame state ------------------------------------------------- */

typedef struct { void (*fn)(void *); void *arg; } Deferred;

static struct {
    VkCommandPool   pool;
    VkCommandBuffer cmd;
    VkFence         done;
    VkSemaphore     acquired;
    Deferred       *defer;
    size_t          ndefer, cap;
} s_frame[AM_VK_FRAMES];

/* Acquire semaphores go by acquire, not by frame slot: an image may be
 * acquired in one submission and presented in a later one. */
static VkSemaphore s_acq[AM_VK_FRAMES + 1];
static unsigned    s_acq_n;
static int         s_acquired;          /* an image is held, not yet presented */
static int         s_acq_waited;        /* its semaphore was waited on by a submission */
static int         s_recording;

static int s_have_debug_utils;
static VkDebugUtilsMessengerEXT s_messenger;

static const char *env(const char *k)
{
    const char *v = getenv(k);
    return v && *v ? v : NULL;
}

static void run_deferred(int f)
{
    size_t i;
    for (i = 0; i < s_frame[f].ndefer; i++)
        s_frame[f].defer[i].fn(s_frame[f].defer[i].arg);
    s_frame[f].ndefer = 0;
}

void am_vk_defer(void (*fn)(void *), void *arg)
{
    int f = (int)am_vk.frame;
    if (s_frame[f].ndefer == s_frame[f].cap) {
        size_t cap = s_frame[f].cap ? s_frame[f].cap * 2 : 64;
        Deferred *d = (Deferred *)realloc(s_frame[f].defer, cap * sizeof *d);
        if (!d) { am_vk_wait_idle(); fn(arg); return; }
        s_frame[f].defer = d;
        s_frame[f].cap = cap;
    }
    s_frame[f].defer[s_frame[f].ndefer].fn = fn;
    s_frame[f].defer[s_frame[f].ndefer].arg = arg;
    s_frame[f].ndefer++;
}

void am_vk_wait_idle(void)
{
    int f;
    if (!am_vk.device) return;
    vkDeviceWaitIdle(am_vk.device);
    for (f = 0; f < AM_VK_FRAMES; f++) run_deferred(f);
}

/* ---- instance -------------------------------------------------------- */

static VKAPI_ATTR VkBool32 VKAPI_CALL debug_cb(VkDebugUtilsMessageSeverityFlagBitsEXT sev,
    VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT *d, void *user)
{
    (void)type; (void)user;
    if (sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
        LOG("%s: %s", sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "error" : "warning",
            d->pMessage ? d->pMessage : "?");
    return VK_FALSE;
}

static int has_layer(const char *name)
{
    uint32_t n = 0, i;
    VkLayerProperties *l;
    int found = 0;
    vkEnumerateInstanceLayerProperties(&n, NULL);
    l = (VkLayerProperties *)calloc(n ? n : 1, sizeof *l);
    if (!l) return 0;
    vkEnumerateInstanceLayerProperties(&n, l);
    for (i = 0; i < n; i++) if (!strcmp(l[i].layerName, name)) found = 1;
    free(l);
    return found;
}

static int has_instance_ext(const char *name)
{
    uint32_t n = 0, i;
    VkExtensionProperties *e;
    int found = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &n, NULL);
    e = (VkExtensionProperties *)calloc(n ? n : 1, sizeof *e);
    if (!e) return 0;
    vkEnumerateInstanceExtensionProperties(NULL, &n, e);
    for (i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) found = 1;
    free(e);
    return found;
}

static int want_11(void)
{
    const char *v = env("AM_VK_API");
    return v && !strcmp(v, "1.1");
}

static int create_instance(void)
{
    uint32_t loader = VK_API_VERSION_1_0, n_sdl = 0, n = 0, i;
    const char *const *sdl_ext;
    const char *ext[16], *layer[1];
    uint32_t nlayer = 0;
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    VkResult r;

    if (vkEnumerateInstanceVersion) vkEnumerateInstanceVersion(&loader);
    if (loader < VK_API_VERSION_1_1) {
        LOG("the Vulkan loader is %u.%u.%u; 1.1 or newer is needed", VKV(loader));
        return 0;
    }
    sdl_ext = SDL_Vulkan_GetInstanceExtensions(&n_sdl);
    if (!sdl_ext) { LOG("SDL_Vulkan_GetInstanceExtensions: %s", SDL_GetError()); return 0; }
    for (i = 0; i < n_sdl && n < 14; i++) ext[n++] = sdl_ext[i];
    if (env("AM_VK_VALIDATE")) {
        if (has_layer("VK_LAYER_KHRONOS_validation")) layer[nlayer++] = "VK_LAYER_KHRONOS_validation";
        else LOG("AM_VK_VALIDATE: the validation layer is not installed");
        if (has_instance_ext(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
            ext[n++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
            s_have_debug_utils = 1;
        }
    }

    app.pApplicationName = "Auto Modellista Recomp";
    app.pEngineName = "automodellista_recomp";
    /* The highest version the renderer is written for: 1.3, or 1.1 when
     * forced. The device may still run lower (it reports its own). */
    app.apiVersion = want_11() || loader < VK_API_VERSION_1_3 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_3;
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = n;
    ci.ppEnabledExtensionNames = ext;
    ci.enabledLayerCount = nlayer;
    ci.ppEnabledLayerNames = layer;
    r = vkCreateInstance(&ci, NULL, &am_vk.instance);
    if (r != VK_SUCCESS) { LOG("vkCreateInstance failed (%d)", (int)r); return 0; }
    volkLoadInstanceOnly(am_vk.instance);

    if (s_have_debug_utils && vkCreateDebugUtilsMessengerEXT) {
        VkDebugUtilsMessengerCreateInfoEXT d = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
        d.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        d.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
                      | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        d.pfnUserCallback = debug_cb;
        vkCreateDebugUtilsMessengerEXT(am_vk.instance, &d, NULL, &s_messenger);
    }
    LOG("instance: loader %u.%u.%u, asked for %u.%u%s", VKV(loader),
        VK_API_VERSION_MAJOR(app.apiVersion), VK_API_VERSION_MINOR(app.apiVersion),
        nlayer ? ", validation on" : "");
    return 1;
}

/* ---- device ---------------------------------------------------------- */

static int device_has_ext(VkPhysicalDevice pd, const char *name)
{
    uint32_t n = 0, i;
    VkExtensionProperties *e;
    int found = 0;
    vkEnumerateDeviceExtensionProperties(pd, NULL, &n, NULL);
    e = (VkExtensionProperties *)calloc(n ? n : 1, sizeof *e);
    if (!e) return 0;
    vkEnumerateDeviceExtensionProperties(pd, NULL, &n, e);
    for (i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) found = 1;
    free(e);
    return found;
}

/* A queue family that draws and presents to the window's surface, or -1. */
static int queue_family(VkPhysicalDevice pd)
{
    uint32_t n = 0, i;
    VkQueueFamilyProperties *q;
    int found = -1;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, NULL);
    q = (VkQueueFamilyProperties *)calloc(n ? n : 1, sizeof *q);
    if (!q) return -1;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, q);
    for (i = 0; i < n && found < 0; i++) {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, am_vk.surface, &present);
        if ((q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) found = (int)i;
    }
    free(q);
    return found;
}

static int rank(const VkPhysicalDeviceProperties *p)
{
    switch (p->deviceType) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return 4;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 2;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:            return 1;
    default:                                     return 0;
    }
}

static int pick_device(void)
{
    uint32_t n = 0, i;
    VkPhysicalDevice *pd;
    int best = -1, best_rank = -1, best_q = -1;
    const char *want = env("AM_VK_DEVICE");

    vkEnumeratePhysicalDevices(am_vk.instance, &n, NULL);
    if (!n) { LOG("no Vulkan devices"); return 0; }
    pd = (VkPhysicalDevice *)calloc(n, sizeof *pd);
    if (!pd) return 0;
    vkEnumeratePhysicalDevices(am_vk.instance, &n, pd);
    for (i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        int q, r;
        vkGetPhysicalDeviceProperties(pd[i], &p);
        q = queue_family(pd[i]);
        r = rank(&p);
        LOG("device %u: %s, Vulkan %u.%u.%u%s", i, p.deviceName, VKV(p.apiVersion),
            q < 0 ? " (can't present here)" : p.apiVersion < VK_API_VERSION_1_1 ? " (below 1.1)"
            : !device_has_ext(pd[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME) ? " (no swap chain)" : "");
        if (q < 0 || p.apiVersion < VK_API_VERSION_1_1
            || !device_has_ext(pd[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
        if (want && (uint32_t)atoi(want) == i) r = 100;
        if (r > best_rank) { best = (int)i; best_rank = r; best_q = q; }
    }
    if (best >= 0) {
        am_vk.phys = pd[best];
        am_vk.queue_family = (uint32_t)best_q;
    }
    free(pd);
    if (best < 0) { LOG("no Vulkan 1.1 device can draw to this window"); return 0; }
    vkGetPhysicalDeviceProperties(am_vk.phys, &am_vk.props);
    vkGetPhysicalDeviceMemoryProperties(am_vk.phys, &am_vk.mem);
    return 1;
}

static int create_device(void)
{
    float prio = 1.0f;
    VkDeviceQueueCreateInfo q = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    VkDeviceCreateInfo ci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    VkPhysicalDeviceFeatures2 on2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    VkPhysicalDeviceVulkan13Features on13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    const char *ext[4];
    uint32_t n = 0;
    VkResult r;
    int dev13 = am_vk.props.apiVersion >= VK_API_VERSION_1_3 && !want_11()
             && volkGetInstanceVersion() >= VK_API_VERSION_1_3;

    if (dev13) f2.pNext = &f13;
    vkGetPhysicalDeviceFeatures2(am_vk.phys, &f2);
    am_vk.path13 = dev13 && f13.dynamicRendering && f13.synchronization2;
    am_vk.api = am_vk.path13 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_1;

    /* Only what the renderer uses: anisotropy and independent blend when
     * there; 1.3's two when on that path. */
    on2.features.samplerAnisotropy = f2.features.samplerAnisotropy;
    on2.features.independentBlend = f2.features.independentBlend;
    on2.features.fillModeNonSolid = f2.features.fillModeNonSolid;
    /* The D3D11 layer: rasteriser states with depth clip off, the vertex
     * programs' clip distances, and the texture packs' BC formats. */
    on2.features.depthClamp = f2.features.depthClamp;
    on2.features.shaderClipDistance = f2.features.shaderClipDistance;
    on2.features.textureCompressionBC = f2.features.textureCompressionBC;
    on2.features.textureCompressionASTC_LDR = f2.features.textureCompressionASTC_LDR;
    am_vk.feat_depth_clamp = f2.features.depthClamp;
    am_vk.feat_clip_distance = f2.features.shaderClipDistance && !getenv("AM_VK_NO_CLIP_DISTANCE");  /* a test setting */
    am_vk.feat_bc = f2.features.textureCompressionBC;
    am_vk.feat_astc = f2.features.textureCompressionASTC_LDR;
    am_vk.feat_aniso = f2.features.samplerAnisotropy;
    if (am_vk.path13) {
        on13.dynamicRendering = VK_TRUE;
        on13.synchronization2 = VK_TRUE;
        on2.pNext = &on13;
    }
    ext[n++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;

    q.queueFamilyIndex = am_vk.queue_family;
    q.queueCount = 1;
    q.pQueuePriorities = &prio;
    ci.pNext = &on2;
    ci.queueCreateInfoCount = 1;
    ci.pQueueCreateInfos = &q;
    ci.enabledExtensionCount = n;
    ci.ppEnabledExtensionNames = ext;
    r = vkCreateDevice(am_vk.phys, &ci, NULL, &am_vk.device);
    if (r != VK_SUCCESS) { LOG("vkCreateDevice failed (%d)", (int)r); return 0; }
    volkLoadDevice(am_vk.device);
    vkGetDeviceQueue(am_vk.device, am_vk.queue_family, 0, &am_vk.queue);
    {
        VkPipelineCacheCreateInfo pc = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
#ifdef __ANDROID__
        extern void am_vk_pipes_load(VkPipelineCacheCreateInfo *ci);       /* am_vk_shader.c */
        am_vk_pipes_load(&pc);
#endif
        vkCreatePipelineCache(am_vk.device, &pc, NULL, &am_vk.pipeline_cache);
        free((void *)pc.pInitialData);
    }
    LOG("using %s (Vulkan %u.%u.%u, driver %u.%u.%u): %s path%s", am_vk.props.deviceName,
        VKV(am_vk.props.apiVersion), VKV(am_vk.props.driverVersion),
        am_vk.path13 ? "1.3 (dynamic rendering, synchronization2)" : "1.1 (render passes)",
        want_11() ? ", forced by AM_VK_API=1.1" : "");
    return 1;
}

/* ---- swap chain ------------------------------------------------------ */

static void destroy_swapchain_views(void)
{
    uint32_t i;
    for (i = 0; i < am_vk.sc_count; i++) {
        if (am_vk.sc_view[i]) {
            am_vk_forget_view(am_vk.sc_view[i]);
            vkDestroyImageView(am_vk.device, am_vk.sc_view[i], NULL);
        }
        if (am_vk.sc_done[i]) vkDestroySemaphore(am_vk.device, am_vk.sc_done[i], NULL);
        am_vk.sc_view[i] = VK_NULL_HANDLE;
        am_vk.sc_done[i] = VK_NULL_HANDLE;
    }
    am_vk.sc_count = 0;
}

/* The game steps once a frame shown, 60 a second: on a screen that refreshes less often (an ECOPAD A30 Pro: 55 Hz,
 * its only mode) vsync would run the whole game slow. 0: the rate is not known. */
static int slow_screen(void)
{
    const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(am_vk.window));
    return m && m->refresh_rate > 1.0f && m->refresh_rate < 59.0f;
}

static VkPresentModeKHR pick_present_mode(void)
{
    VkPresentModeKHR m[16], best = VK_PRESENT_MODE_FIFO_KHR;
    uint32_t n = 16, i;
    int has_mailbox = 0, has_immediate = 0;
    if (am_vk.vsync && !slow_screen()) return VK_PRESENT_MODE_FIFO_KHR;
    vkGetPhysicalDeviceSurfacePresentModesKHR(am_vk.phys, am_vk.surface, &n, m);
    for (i = 0; i < n; i++) {
        if (m[i] == VK_PRESENT_MODE_MAILBOX_KHR) has_mailbox = 1;
        if (m[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) has_immediate = 1;
    }
    if (has_mailbox) best = VK_PRESENT_MODE_MAILBOX_KHR;
    else if (has_immediate && !am_vk.vsync) best = VK_PRESENT_MODE_IMMEDIATE_KHR;
    return best;
}

/* The window's surface is gone or about to be: Android takes it away when the app goes to the background and makes
 * another when it comes back. The next frame starts with a new surface and swap chain. */
static int s_surface_lost;
/* The most elements a shader can read of one buffer view: 65536 on small Mali GPUs. */
uint32_t am_vk_texel_elements(void) { return am_vk.props.limits.maxTexelBufferElements; }
int am_vk_clip_distance(void) { return am_vk.feat_clip_distance; }

/* The back end's one shader for every combiner program is too much for some drivers: Adreno 5xx (0.331 of 2018 on an
 * Adreno 506: a draw with it hangs the GPU), PowerVR (1.386 on a Rogue GE8320: ten seconds of compiling, then an
 * error, for each of its pipelines), and whichever else fails to make a pipeline of it (am_vk_generic_failed). Draws
 * wait for their own shader there. AM_VK_GENERIC=0: as on those; =fail: am_d3d11vk.c plays such a driver (tests). */
static volatile int s_generic_bad;
void am_vk_generic_failed(void)
{
#ifdef __ANDROID__             /* elsewhere some draws have no shader of their own (ps_variants) */
    s_generic_bad = 1;
#endif
}

static int adreno5(void) { return am_vk.props.vendorID == 0x5143u && (am_vk.props.deviceID >> 24) == 5u; }

int am_vk_no_generic(void)
{
    static int off = -1;
    if (off < 0) {
        const char *e = getenv("AM_VK_GENERIC");
        off = (e && *e == '0') || adreno5() || am_vk.props.vendorID == 0x1010u;
    }
    return off || s_generic_bad;
}

/* GPUs that draw 2x far slower than 1x: match display starts at 1x. */
int am_vk_small_gpu(void) { return adreno5() || strstr(am_vk.props.deviceName, "PowerVR Rogue") != NULL; }
void am_vk_surface_lost(void) { s_surface_lost = 1; }

static int surface_again(void)
{
    vkDeviceWaitIdle(am_vk.device);
    destroy_swapchain_views();
    if (am_vk.swapchain) vkDestroySwapchainKHR(am_vk.device, am_vk.swapchain, NULL);
    am_vk.swapchain = VK_NULL_HANDLE;
    if (am_vk.surface) vkDestroySurfaceKHR(am_vk.instance, am_vk.surface, NULL);
    am_vk.surface = VK_NULL_HANDLE;
    am_vk.sc_stale = 1;
    if (!SDL_Vulkan_CreateSurface(am_vk.window, am_vk.instance, NULL, &am_vk.surface)) {
        am_vk.surface = VK_NULL_HANDLE;
        return 0;                       /* still in the background */
    }
    s_surface_lost = 0;
    LOG("new window surface");
    return 1;
}

/* An image size or rotation the display would rather have. Android says so of every image while the screen is turned
 * from the panel's own way (a tablet held in landscape): the system turns the picture itself, and a new swap chain
 * would be told the same. A real change of size comes as a window event (am_vk_resized). */
static void suboptimal(void)
{
#ifndef __ANDROID__
    am_vk.sc_stale = 1;
#endif
}

#ifdef __ANDROID__
static void window_check(void)
{
    /* The window's true size can come late: it was made with the system's bars still up (1920x1074) and kept that size
     * when they went, the picture stretched and its bottom rows lost. So the size is asked for now and then,
     * and with it which way up the device is held. */
    static unsigned n;
    VkSurfaceCapabilitiesKHR caps;
    if (n++ % 30u == 0
        && vkGetPhysicalDeviceSurfaceCapabilitiesKHR(am_vk.phys, am_vk.surface, &caps) == VK_SUCCESS
        && caps.currentExtent.width != 0xFFFFFFFFu
        && (caps.currentExtent.width != am_vk.extent.width || caps.currentExtent.height != am_vk.extent.height
            || (am_vk.turn_on && caps.currentTransform != am_vk.transform)))
        am_vk.sc_stale = 1;
}
#endif

static int create_swapchain(void)
{
    VkSurfaceCapabilitiesKHR caps;
    VkSurfaceFormatKHR fmts[64];
    uint32_t nf = 64, i, count;
    VkSwapchainCreateInfoKHR ci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    VkSwapchainKHR old = am_vk.swapchain;
    int w = 0, h = 0;
    VkResult r;

    if (s_surface_lost) {
        if (!surface_again()) return 0;
        old = VK_NULL_HANDLE;
    }
    r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(am_vk.phys, am_vk.surface, &caps);
    if (r == VK_ERROR_SURFACE_LOST_KHR) { s_surface_lost = 1; return 0; }
    SDL_GetWindowSizeInPixels(am_vk.window, &w, &h);
    if (caps.currentExtent.width != 0xFFFFFFFFu) am_vk.extent = caps.currentExtent;
    else {
        am_vk.extent.width = (uint32_t)w;
        am_vk.extent.height = (uint32_t)h;
    }
    if (am_vk.extent.width < caps.minImageExtent.width) am_vk.extent.width = caps.minImageExtent.width;
    if (am_vk.extent.height < caps.minImageExtent.height) am_vk.extent.height = caps.minImageExtent.height;
    if (am_vk.extent.width > caps.maxImageExtent.width) am_vk.extent.width = caps.maxImageExtent.width;
    if (am_vk.extent.height > caps.maxImageExtent.height) am_vk.extent.height = caps.maxImageExtent.height;
    if (!am_vk.extent.width || !am_vk.extent.height) return 0;   /* minimised */

    /* UNORM, as the D3D11 back end presents: the game's colours are already
     * what the screen should show. */
    vkGetPhysicalDeviceSurfaceFormatsKHR(am_vk.phys, am_vk.surface, &nf, fmts);
    am_vk.sc_format = fmts[0].format;
    am_vk.sc_space = fmts[0].colorSpace;
    for (i = 0; i < nf; i++)
        if ((fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM || fmts[i].format == VK_FORMAT_R8G8B8A8_UNORM)
            && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            am_vk.sc_format = fmts[i].format;
            am_vk.sc_space = fmts[i].colorSpace;
            break;
        }

    am_vk.present_mode = pick_present_mode();
    count = caps.minImageCount + 1;
    if (caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;
    if (count > AM_VK_MAX_IMAGES) count = AM_VK_MAX_IMAGES;

    ci.surface = am_vk.surface;
    ci.minImageCount = count;
    ci.imageFormat = am_vk.sc_format;
    ci.imageColorSpace = am_vk.sc_space;
    am_vk.img_extent = am_vk.extent;
    am_vk.turn = 0;
    am_vk.transform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                    ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
#ifdef __ANDROID__
    {   /* AM_VK_TURN=0: leave it to the system (test setting) */
        const char *e = getenv("AM_VK_TURN");
        am_vk.turn_on = !(e && e[0] == '0');
        if (am_vk.turn_on) {
            am_vk.transform = caps.currentTransform;
            am_vk.turn = caps.currentTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ? 90
                       : caps.currentTransform == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR ? 180
                       : caps.currentTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR ? 270 : 0;
            if (am_vk.turn == 90 || am_vk.turn == 270) {
                am_vk.img_extent.width = am_vk.extent.height;
                am_vk.img_extent.height = am_vk.extent.width;
            }
        }
    }
#endif
    ci.imageExtent = am_vk.img_extent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = am_vk.transform;
    ci.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                      ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    ci.presentMode = am_vk.present_mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = old;

    vkDeviceWaitIdle(am_vk.device);
    destroy_swapchain_views();
    r = vkCreateSwapchainKHR(am_vk.device, &ci, NULL, &am_vk.swapchain);
    if (old) vkDestroySwapchainKHR(am_vk.device, old, NULL);
    if (r != VK_SUCCESS) {
        am_vk.swapchain = VK_NULL_HANDLE;
        LOG("vkCreateSwapchainKHR failed (%d)", (int)r);
        return 0;
    }
    am_vk.sc_count = AM_VK_MAX_IMAGES;
    vkGetSwapchainImagesKHR(am_vk.device, am_vk.swapchain, &am_vk.sc_count, am_vk.sc_image);
    for (i = 0; i < am_vk.sc_count; i++) {
        VkImageViewCreateInfo v = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        VkSemaphoreCreateInfo s = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        v.image = am_vk.sc_image[i];
        v.viewType = VK_IMAGE_VIEW_TYPE_2D;
        v.format = am_vk.sc_format;
        v.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        v.subresourceRange.levelCount = 1;
        v.subresourceRange.layerCount = 1;
        vkCreateImageView(am_vk.device, &v, NULL, &am_vk.sc_view[i]);
        vkCreateSemaphore(am_vk.device, &s, NULL, &am_vk.sc_done[i]);
    }
    am_vk.sc_stale = 0;
    LOG("swap chain %ux%u, %u images, format %d, %s", am_vk.extent.width, am_vk.extent.height,
        am_vk.sc_count, (int)am_vk.sc_format,
        am_vk.present_mode == VK_PRESENT_MODE_FIFO_KHR ? "vsync"
        : am_vk.present_mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "immediate");
    return 1;
}

void am_vk_set_vsync(int on)
{
    if (am_vk.vsync != !!on) { am_vk.vsync = !!on; am_vk.sc_stale = 1; }
}

void am_vk_resized(void) { am_vk.sc_stale = 1; }

/* ---- frames ---------------------------------------------------------- */

static int create_frames(void)
{
    int f;
    for (f = 0; f < AM_VK_FRAMES; f++) {
        VkCommandPoolCreateInfo p = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        VkCommandBufferAllocateInfo a = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        VkFenceCreateInfo fc = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        VkSemaphoreCreateInfo sc = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        p.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        p.queueFamilyIndex = am_vk.queue_family;
        if (vkCreateCommandPool(am_vk.device, &p, NULL, &s_frame[f].pool) != VK_SUCCESS) return 0;
        a.commandPool = s_frame[f].pool;
        a.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        a.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(am_vk.device, &a, &s_frame[f].cmd) != VK_SUCCESS) return 0;
        fc.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(am_vk.device, &fc, NULL, &s_frame[f].done) != VK_SUCCESS) return 0;
        if (vkCreateSemaphore(am_vk.device, &sc, NULL, &s_frame[f].acquired) != VK_SUCCESS) return 0;
    }
    for (f = 0; f <= AM_VK_FRAMES; f++) {
        VkSemaphoreCreateInfo sc = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        if (vkCreateSemaphore(am_vk.device, &sc, NULL, &s_acq[f]) != VK_SUCCESS) return 0;
    }
    return 1;
}

/* AM_VK_STATS=1: every 5 s, the time the caller's thread spent blocked
 * in Vulkan, by cause. */
static uint64_t stat_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint64_t s_blocked_ns;
double am_vk_blocked_ms(void) { return (double)s_blocked_ns / 1e6; }     /* since the start */

void am_vk_stat(int which, uint64_t ns)
{
    static const char *const names[AM_VK_STAT_N] = { "frame fence", "acquire", "present", "readback", "submit" };
    static int on = -1;
    static uint64_t sum[AM_VK_STAT_N], start;
    static unsigned n[AM_VK_STAT_N];
    uint64_t now;
    int i;
    s_blocked_ns += ns;
    if (on < 0) { const char *e = getenv("AM_VK_STATS"); on = e && *e == '1'; }
    if (!on) return;
    sum[which] += ns; n[which]++;
    now = stat_now();
    if (!start) start = now;
    if (now - start >= 5000000000ull) {
        fprintf(stderr, "  [VK] blocked in %.1f s:", (now - start) / 1e9);
        for (i = 0; i < AM_VK_STAT_N; i++)
            fprintf(stderr, " %s %.0f ms (%u)", names[i], sum[i] / 1e6, n[i]);
        fprintf(stderr, "\n");
        memset(sum, 0, sizeof sum); memset(n, 0, sizeof n);
        start = now;
    }
}

static void timing_begin(VkCommandBuffer cb);
int am_vk_begin(void)
{
    int f = (int)am_vk.frame;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };

    uint64_t t0;
    if (s_recording) return 1;
    t0 = stat_now();
    vkWaitForFences(am_vk.device, 1, &s_frame[f].done, VK_TRUE, UINT64_MAX);
    am_vk_stat(AM_VK_STAT_FENCE, stat_now() - t0);
    run_deferred(f);
    vkResetFences(am_vk.device, 1, &s_frame[f].done);
    vkResetCommandPool(am_vk.device, s_frame[f].pool, 0);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(s_frame[f].cmd, &bi);
    am_vk.cmd = s_frame[f].cmd;
    timing_begin(am_vk.cmd);
    s_recording = 1;
    return 1;
}

int am_vk_acquire(void)
{
    int tries;
    VkResult r = VK_ERROR_OUT_OF_DATE_KHR;
    VkSemaphore sem;

    if (s_acquired) return 1;
#ifdef __ANDROID__
    window_check();
#endif
    sem = s_acq[s_acq_n % (AM_VK_FRAMES + 1)];
    for (tries = 0; tries < 2; tries++) {
        if (am_vk.sc_stale || !am_vk.swapchain || s_surface_lost)
            if (!create_swapchain()) return 0;
        uint64_t t0 = stat_now();
        r = vkAcquireNextImageKHR(am_vk.device, am_vk.swapchain, UINT64_MAX,
                                  sem, VK_NULL_HANDLE, &am_vk.image);
        am_vk_stat(AM_VK_STAT_ACQUIRE, stat_now() - t0);
        if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) break;
        if (r == VK_ERROR_SURFACE_LOST_KHR) { s_surface_lost = 1; continue; }
        if (r != VK_ERROR_OUT_OF_DATE_KHR) { LOG("vkAcquireNextImageKHR failed (%d)", (int)r); return 0; }
        am_vk.sc_stale = 1;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return 0;
    if (r == VK_SUBOPTIMAL_KHR) suboptimal();
    s_acq_n++;
    s_acquired = 1;
    s_acq_waited = 0;
    return 1;
}

int am_vk_acquired(void) { return s_acquired; }

void am_vk_submit(int present)
{
    int f = (int)am_vk.frame;
    VkPipelineStageFlags wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    VkSemaphore acq = s_acq[(s_acq_n + AM_VK_FRAMES) % (AM_VK_FRAMES + 1)];   /* the last acquire's */
    VkResult r;

    if (!s_recording) return;
    present = present && s_acquired;
    vkEndCommandBuffer(am_vk.cmd);
    si.commandBufferCount = 1;
    si.pCommandBuffers = &am_vk.cmd;
    /* The acquire's semaphore is waited by the first submission after it:
     * any later work on the image is ordered behind that one. */
    if (s_acquired && !s_acq_waited) {
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &acq;
        si.pWaitDstStageMask = &wait;
        s_acq_waited = 1;
    }
    if (present) {
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &am_vk.sc_done[am_vk.image];
    }
    {
        uint64_t t0 = stat_now();
        r = vkQueueSubmit(am_vk.queue, 1, &si, s_frame[f].done);
        am_vk_stat(AM_VK_STAT_SUBMIT, stat_now() - t0);
    }
    if (r != VK_SUCCESS) LOG("vkQueueSubmit failed (%d)", (int)r);

    if (present) {
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &am_vk.sc_done[am_vk.image];
        pi.swapchainCount = 1;
        pi.pSwapchains = &am_vk.swapchain;
        pi.pImageIndices = &am_vk.image;
        {
            uint64_t t0 = stat_now();
            r = vkQueuePresentKHR(am_vk.queue, &pi);
            am_vk_stat(AM_VK_STAT_PRESENT, stat_now() - t0);
        }
        if (r == VK_SUBOPTIMAL_KHR) suboptimal();
        else if (r == VK_ERROR_OUT_OF_DATE_KHR) am_vk.sc_stale = 1;
        else if (r == VK_ERROR_SURFACE_LOST_KHR) s_surface_lost = 1;
        else if (r != VK_SUCCESS) LOG("vkQueuePresentKHR failed (%d)", (int)r);
        s_acquired = 0;
    }

    s_recording = 0;
    am_vk.cmd = VK_NULL_HANDLE;
    am_vk.frame_count++;
    am_vk.frame = (am_vk.frame + 1) % AM_VK_FRAMES;
}

void am_vk_flush_wait(void)
{
    int f = (int)am_vk.frame;
    if (!s_recording) return;
    am_vk_submit(0);
    vkWaitForFences(am_vk.device, 1, &s_frame[f].done, VK_TRUE, UINT64_MAX);
    am_vk_begin();
}

int am_vk_frame_begin(void)
{
    if (!am_vk_begin()) return 0;
    if (!am_vk_acquire()) { am_vk_submit(0); return 0; }
    return 1;
}

void am_vk_frame_end(void)
{
    am_vk_submit(1);
}

/* ---- barriers -------------------------------------------------------- */

static void layout_sync(VkImageLayout l, int src, VkPipelineStageFlags *stage, VkAccessFlags *access)
{
    switch (l) {
    case VK_IMAGE_LAYOUT_UNDEFINED:
        /* Waits on the acquire semaphore, whose wait stages are these. */
        *stage = src ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT
                     : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        *access = 0;
        break;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        *stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        *access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        break;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        *stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        *access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        break;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        *stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
        *access = VK_ACCESS_SHADER_READ_BIT;
        break;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        *stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        *access = VK_ACCESS_TRANSFER_READ_BIT;
        break;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        *stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        *access = VK_ACCESS_TRANSFER_WRITE_BIT;
        break;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
        *stage = src ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        *access = 0;
        break;
    default:
        *stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        *access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        break;
    }
}

void am_vk_barrier(VkCommandBuffer cb, VkImage image, VkImageAspectFlags aspect,
                   VkImageLayout from, VkImageLayout to)
{
    VkPipelineStageFlags ss, ds;
    VkAccessFlags sa, da;
    layout_sync(from, 1, &ss, &sa);
    layout_sync(to, 0, &ds, &da);
    if (am_vk.path13) {
        /* The synchronization2 stage and access bits below 2^32 are the
         * same numbers as the originals. */
        VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
        VkDependencyInfo d = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        b.srcStageMask = ss; b.srcAccessMask = sa;
        b.dstStageMask = ds; b.dstAccessMask = da;
        b.oldLayout = from; b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange.aspectMask = aspect;
        b.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
        b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
        d.imageMemoryBarrierCount = 1;
        d.pImageMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cb, &d);
    } else {
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        b.srcAccessMask = sa; b.dstAccessMask = da;
        b.oldLayout = from; b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange.aspectMask = aspect;
        b.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
        b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
        vkCmdPipelineBarrier(cb, ss, ds, 0, 0, NULL, 0, NULL, 1, &b);
    }
}

/* ---- passes: 1.1 render passes and framebuffers ----------------------- */

typedef struct {
    VkFormat     color, depth;
    int          color_clear, depth_clear;
    VkRenderPass pass;
} RpEntry;
static RpEntry *s_rp;
static size_t   s_nrp, s_caprp;

typedef struct {
    VkRenderPass  pass;
    VkImageView   color, depth;
    uint32_t      w, h;
    VkFramebuffer fb;
} FbEntry;
static FbEntry *s_fb;
static size_t   s_nfb, s_capfb;

static int has_stencil(VkFormat f)
{
    return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_D16_UNORM_S8_UINT;
}

static VkRenderPass render_pass(VkFormat color, VkFormat depth, int color_clear, int depth_clear)
{
    size_t i;
    VkAttachmentDescription a[2];
    VkAttachmentReference cr = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dr = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp;
    VkSubpassDependency dep[2];
    VkRenderPassCreateInfo ci = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    /* The subpass side may name graphics stages only; the outside also
     * transfers (copies and blits between passes). */
    VkPipelineStageFlags st = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
                            | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    VkPipelineStageFlags st_ext = st | VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkAccessFlags ac = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                     | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                     | VK_ACCESS_SHADER_READ_BIT;
    VkAccessFlags ac_ext = ac | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    RpEntry e;

    for (i = 0; i < s_nrp; i++)
        if (s_rp[i].color == color && s_rp[i].depth == depth
            && s_rp[i].color_clear == color_clear && s_rp[i].depth_clear == depth_clear)
            return s_rp[i].pass;

    memset(a, 0, sizeof a);
    a[0].format = color;
    a[0].samples = VK_SAMPLE_COUNT_1_BIT;
    a[0].loadOp = color_clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    a[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a[0].initialLayout = a[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    a[1].format = depth;
    a[1].samples = VK_SAMPLE_COUNT_1_BIT;
    a[1].loadOp = depth_clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    a[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a[1].stencilLoadOp = has_stencil(depth) ? a[1].loadOp : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a[1].stencilStoreOp = has_stencil(depth) ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a[1].initialLayout = a[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    memset(&sp, 0, sizeof sp);
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &cr;
    sp.pDepthStencilAttachment = depth != VK_FORMAT_UNDEFINED ? &dr : NULL;

    /* Passes over the same images follow each other: order them against
     * whatever came before and after, as the 1.3 path's barriers do. */
    memset(dep, 0, sizeof dep);
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL; dep[0].dstSubpass = 0;
    dep[1].srcSubpass = 0; dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[0].srcStageMask = st_ext; dep[0].srcAccessMask = ac_ext;
    dep[0].dstStageMask = st;     dep[0].dstAccessMask = ac;
    dep[1].srcStageMask = st;     dep[1].srcAccessMask = ac;
    dep[1].dstStageMask = st_ext; dep[1].dstAccessMask = ac_ext;

    ci.attachmentCount = depth != VK_FORMAT_UNDEFINED ? 2 : 1;
    ci.pAttachments = a;
    ci.subpassCount = 1;
    ci.pSubpasses = &sp;
    ci.dependencyCount = 2;
    ci.pDependencies = dep;
    e.color = color; e.depth = depth; e.color_clear = color_clear; e.depth_clear = depth_clear;
    if (vkCreateRenderPass(am_vk.device, &ci, NULL, &e.pass) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (s_nrp == s_caprp) {
        size_t cap = s_caprp ? s_caprp * 2 : 16;
        RpEntry *n = (RpEntry *)realloc(s_rp, cap * sizeof *n);
        if (!n) return e.pass;   /* leaks one pass; still works */
        s_rp = n; s_caprp = cap;
    }
    s_rp[s_nrp++] = e;
    return e.pass;
}

static void destroy_fb(void *fb);

static VkFramebuffer framebuffer(VkRenderPass pass, const AmVkPass *p)
{
    size_t i;
    VkImageView v[2];
    VkFramebufferCreateInfo ci = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    FbEntry e;
    for (i = 0; i < s_nfb; i++)
        if (s_fb[i].pass == pass && s_fb[i].color == p->color_view && s_fb[i].depth == p->depth_view
            && s_fb[i].w == p->extent.width && s_fb[i].h == p->extent.height)
            return s_fb[i].fb;
    v[0] = p->color_view;
    v[1] = p->depth_view;
    ci.renderPass = pass;
    ci.attachmentCount = p->depth_view ? 2 : 1;
    ci.pAttachments = v;
    ci.width = p->extent.width;
    ci.height = p->extent.height;
    ci.layers = 1;
    e.pass = pass; e.color = p->color_view; e.depth = p->depth_view;
    e.w = p->extent.width; e.h = p->extent.height;
    if (vkCreateFramebuffer(am_vk.device, &ci, NULL, &e.fb) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (s_nfb == s_capfb) {
        size_t cap = s_capfb ? s_capfb * 2 : 64;
        FbEntry *n = (FbEntry *)realloc(s_fb, cap * sizeof *n);
        if (!n) { am_vk_defer(destroy_fb, (void *)(uintptr_t)e.fb); return e.fb; }   /* used once, then freed */
        s_fb = n; s_capfb = cap;
    }
    s_fb[s_nfb++] = e;
    return e.fb;
}

static void destroy_fb(void *fb)
{
    vkDestroyFramebuffer(am_vk.device, (VkFramebuffer)(uintptr_t)fb, NULL);
}

void am_vk_forget_view(VkImageView view)
{
    size_t i = 0;
    while (i < s_nfb) {
        if (s_fb[i].color == view || s_fb[i].depth == view) {
            am_vk_defer(destroy_fb, (void *)(uintptr_t)s_fb[i].fb);
            s_fb[i] = s_fb[--s_nfb];
        } else i++;
    }
}

/* AM_VK_PASSES: how long the GPU took over each pass of a frame. */
static VkQueryPool s_tq[AM_VK_FRAMES];
static unsigned s_tq_n[AM_VK_FRAMES];
static int s_tq_on = -1;
enum { TQ_MAX = 32 };

static void timing_begin(VkCommandBuffer cb)       /* a frame's commands start; its slot's last ones are done */
{
    unsigned f = am_vk.frame, i;
    static double sum[TQ_MAX], whole;
    static unsigned frames;
    if (s_tq_on < 0) { const char *e = getenv("AM_VK_PASSES"); s_tq_on = e && atoi(e) > 0; }
    if (!s_tq_on) return;
    if (!s_tq[f]) {
        VkQueryPoolCreateInfo ci = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        ci.queryCount = TQ_MAX;
        if (vkCreateQueryPool(am_vk.device, &ci, NULL, &s_tq[f]) != VK_SUCCESS) { s_tq_on = 0; return; }
    } else if (s_tq_n[f] > 1) {
        uint64_t t[TQ_MAX];
        VkPhysicalDeviceProperties pr;
        if (vkGetQueryPoolResults(am_vk.device, s_tq[f], 0, s_tq_n[f], sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            vkGetPhysicalDeviceProperties(am_vk.phys, &pr);
            for (i = 1; i < s_tq_n[f]; i++) sum[i] += (double)(t[i] - t[i - 1]) * pr.limits.timestampPeriod / 1e6;
            whole += (double)(t[s_tq_n[f] - 1] - t[0]) * pr.limits.timestampPeriod / 1e6;
            if (++frames == 300) {
                fprintf(stderr, "[PASS] GPU ms a frame: %.2f; passes", whole / frames);
                for (i = 1; i < TQ_MAX && sum[i] > 0.0; i++) fprintf(stderr, " %.2f", sum[i] / frames);
                fputc('\n', stderr);
                memset(sum, 0, sizeof sum); whole = 0.0; frames = 0;
            }
        }
    }
    vkCmdResetQueryPool(cb, s_tq[f], 0, TQ_MAX);
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s_tq[f], 0);
    s_tq_n[f] = 1;
}

static void timing_mark(VkCommandBuffer cb)
{
    unsigned f = am_vk.frame;
    if (s_tq_on != 1 || !s_tq[f] || !s_tq_n[f] || s_tq_n[f] >= TQ_MAX) return;
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_tq[f], s_tq_n[f]++);
}

void am_vk_begin_pass(VkCommandBuffer cb, const AmVkPass *p)
{
    if (am_vk.path13) {
        VkRenderingAttachmentInfo c = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        VkRenderingAttachmentInfo d = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO };
        c.imageView = p->color_view;
        c.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        c.loadOp = p->color_clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        c.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        memcpy(c.clearValue.color.float32, p->clear_color, sizeof p->clear_color);
        ri.renderArea.extent = p->extent;
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &c;
        if (p->depth_view) {
            d.imageView = p->depth_view;
            d.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            d.loadOp = p->depth_clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            d.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            d.clearValue.depthStencil.depth = p->clear_depth;
            d.clearValue.depthStencil.stencil = p->clear_stencil;
            ri.pDepthAttachment = &d;
            if (has_stencil(p->depth_format)) ri.pStencilAttachment = &d;
        }
        vkCmdBeginRendering(cb, &ri);
    } else {
        VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        VkClearValue cv[2];
        VkRenderPass rp = render_pass(p->color_format, p->depth_view ? p->depth_format : VK_FORMAT_UNDEFINED,
                                      p->color_clear, p->depth_clear);
        memcpy(cv[0].color.float32, p->clear_color, sizeof p->clear_color);
        cv[1].depthStencil.depth = p->clear_depth;
        cv[1].depthStencil.stencil = p->clear_stencil;
        bi.renderPass = rp;
        bi.framebuffer = framebuffer(rp, p);
        bi.renderArea.extent = p->extent;
        bi.clearValueCount = p->depth_view ? 2 : 1;
        bi.pClearValues = cv;
        vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    }
}

void am_vk_end_pass(VkCommandBuffer cb)
{
    if (am_vk.path13) vkCmdEndRendering(cb);
    else vkCmdEndRenderPass(cb);
    timing_mark(cb);
}

void am_vk_pipeline_target(AmVkPipelineTarget *t, VkFormat color, VkFormat depth,
                           VkGraphicsPipelineCreateInfo *gp)
{
    memset(t, 0, sizeof *t);
    t->color_format = color;
    if (am_vk.path13) {
        t->rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        t->rendering.colorAttachmentCount = 1;
        t->rendering.pColorAttachmentFormats = &t->color_format;
        t->rendering.depthAttachmentFormat = depth;
        t->rendering.stencilAttachmentFormat = has_stencil(depth) ? depth : VK_FORMAT_UNDEFINED;
        t->rendering.pNext = gp->pNext;
        gp->pNext = &t->rendering;
        gp->renderPass = VK_NULL_HANDLE;
    } else {
        /* Load ops don't matter for compatibility: any pass of these formats. */
        t->render_pass = render_pass(color, depth, 0, 0);
        gp->renderPass = t->render_pass;
        gp->subpass = 0;
    }
}

/* ---- memory ---------------------------------------------------------- */

int am_vk_memory_type(uint32_t bits, VkMemoryPropertyFlags want)
{
    uint32_t i;
    for (i = 0; i < am_vk.mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (am_vk.mem.memoryTypes[i].propertyFlags & want) == want)
            return (int)i;
    return -1;
}

int am_vk_buffer(AmVkBuffer *b, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props)
{
    VkBufferCreateInfo ci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    VkMemoryRequirements req;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    int t;
    memset(b, 0, sizeof *b);
    ci.size = size;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(am_vk.device, &ci, NULL, &b->buffer) != VK_SUCCESS) return 0;
    vkGetBufferMemoryRequirements(am_vk.device, b->buffer, &req);
    t = am_vk_memory_type(req.memoryTypeBits, props);
    if (t < 0) { vkDestroyBuffer(am_vk.device, b->buffer, NULL); b->buffer = VK_NULL_HANDLE; return 0; }
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = (uint32_t)t;
    if (vkAllocateMemory(am_vk.device, &ai, NULL, &b->memory) != VK_SUCCESS) {
        vkDestroyBuffer(am_vk.device, b->buffer, NULL);
        b->buffer = VK_NULL_HANDLE;
        return 0;
    }
    vkBindBufferMemory(am_vk.device, b->buffer, b->memory, 0);
    b->size = size;
    if (props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
        vkMapMemory(am_vk.device, b->memory, 0, VK_WHOLE_SIZE, 0, &b->map);
    return 1;
}

void am_vk_buffer_free(AmVkBuffer *b)
{
    if (b->buffer) vkDestroyBuffer(am_vk.device, b->buffer, NULL);
    if (b->memory) vkFreeMemory(am_vk.device, b->memory, NULL);
    memset(b, 0, sizeof *b);
}

/* ---- init / shutdown ------------------------------------------------- */

int am_vk_init(SDL_Window *window, int vsync)
{
    PFN_vkGetInstanceProcAddr gipa;
    memset(&am_vk, 0, sizeof am_vk);
    am_vk.window = window;
    am_vk.vsync = vsync;

    if (!SDL_Vulkan_LoadLibrary(NULL) && !SDL_Vulkan_GetVkGetInstanceProcAddr()) {
        LOG("no Vulkan library: %s", SDL_GetError());
        return 0;
    }
    gipa = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!gipa) { LOG("no vkGetInstanceProcAddr: %s", SDL_GetError()); return 0; }
    volkInitializeCustom(gipa);

    if (!create_instance()) return 0;
    if (!SDL_Vulkan_CreateSurface(window, am_vk.instance, NULL, &am_vk.surface)) {
        LOG("SDL_Vulkan_CreateSurface: %s", SDL_GetError());
        return 0;
    }
    if (!pick_device() || !create_device() || !create_frames()) return 0;
    if (!create_swapchain()) am_vk.sc_stale = 1;   /* minimised at start: made later */
    return 1;
}

void am_vk_shutdown(void)
{
    int f;
    size_t i;
    if (!am_vk.instance) return;
    if (am_vk.device) {
        am_vk_wait_idle();
        for (i = 0; i < s_nfb; i++) vkDestroyFramebuffer(am_vk.device, s_fb[i].fb, NULL);
        s_nfb = 0;
        for (i = 0; i < s_nrp; i++) vkDestroyRenderPass(am_vk.device, s_rp[i].pass, NULL);
        s_nrp = 0;
        destroy_swapchain_views();
        if (am_vk.swapchain) vkDestroySwapchainKHR(am_vk.device, am_vk.swapchain, NULL);
        for (f = 0; f < AM_VK_FRAMES; f++) {
            if (s_frame[f].acquired) vkDestroySemaphore(am_vk.device, s_frame[f].acquired, NULL);
            if (s_acq[f]) vkDestroySemaphore(am_vk.device, s_acq[f], NULL);
            s_acq[f] = VK_NULL_HANDLE;
            if (s_frame[f].done) vkDestroyFence(am_vk.device, s_frame[f].done, NULL);
            if (s_frame[f].pool) vkDestroyCommandPool(am_vk.device, s_frame[f].pool, NULL);
            free(s_frame[f].defer);
            memset(&s_frame[f], 0, sizeof s_frame[f]);
        }
        if (s_acq[AM_VK_FRAMES]) vkDestroySemaphore(am_vk.device, s_acq[AM_VK_FRAMES], NULL);
        s_acq[AM_VK_FRAMES] = VK_NULL_HANDLE;
        s_recording = s_acquired = 0;
        if (am_vk.pipeline_cache) vkDestroyPipelineCache(am_vk.device, am_vk.pipeline_cache, NULL);
        vkDestroyDevice(am_vk.device, NULL);
    }
    if (am_vk.surface) vkDestroySurfaceKHR(am_vk.instance, am_vk.surface, NULL);
    if (s_messenger) vkDestroyDebugUtilsMessengerEXT(am_vk.instance, s_messenger, NULL);
    vkDestroyInstance(am_vk.instance, NULL);
    memset(&am_vk, 0, sizeof am_vk);
}
