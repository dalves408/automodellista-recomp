/*
 * Auto Modellista: HLSL to SPIR-V for the Vulkan renderer, through glslang.
 *
 * The shaders the D3D11 back end writes at run time (register combiners,
 * NV2A vertex programs, the fixed ones, SMAA) are HLSL; glslang reads HLSL
 * and writes SPIR-V, so the same generators serve both renderers. See
 * am_vk_shader_hlsl in am_vk.h for the binding layout.
 */
#include "am_vk.h"

#include <glslang/Include/glslang_c_interface.h>
#include <glslang/Public/resource_limits_c.h>
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ANDROID__
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static SDL_InitState s_init;

static int glslang_up(void)
{
    if (SDL_ShouldInit(&s_init)) {
        int ok = glslang_initialize_process();
        SDL_SetInitialized(&s_init, ok ? true : false);
    }
    return SDL_GetAtomicInt(&s_init.status) == SDL_INIT_STATUS_INITIALIZED;
}

#ifdef AM_SPV_OPT
uint32_t *am_vk_spirv_opt(const uint32_t *w, size_t n, size_t *out_n);   /* am_vk_opt.cpp */

/* On the 1.1 path only: the drivers old enough to need it. AM_SPV_OPT=0/1 (test setting). */
static int spv_opt(void)
{
    const char *e = getenv("AM_SPV_OPT");
    return e && *e ? *e != '0' : !am_vk.path13;
}
#endif

#ifdef __ANDROID__
/* Shaders compiled before, one file each in the app's own SaveData/shaders: on a phone one takes a tenth of a second
 * or more, the first menu needs a dozen. Named after a hash of all that goes into one; the words are checked by a
 * second hash. SPV_CACHE goes up when the compiler or its options change. AM_SHADER_CACHE=0: off. */
#define SPV_CACHE 1u
#define SPV_DIR   "SaveData/shaders"

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    while (n--) { h ^= *b++; h *= 1099511628211ull; }
    return h;
}

static int cache_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("AM_SHADER_CACHE");
        mkdir("SaveData", 0700);
        mkdir(SPV_DIR, 0700);
        on = !(e && *e == '0');
    }
    return on;
}

/* A file of n bytes with a head that says what it is for and whether it is whole. */
typedef struct { uint64_t key, sum; uint32_t n, pad; } CacheHead;

static void *cache_read(const char *path, uint64_t key, size_t *n)
{
    CacheHead h;
    void *p = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fread(&h, sizeof h, 1, f) == 1 && h.key == key && h.n && h.n < (64u << 20) && (p = malloc(h.n))
        && (fread(p, 1, h.n, f) != h.n || fnv(14695981039346656037ull, p, h.n) != h.sum)) { free(p); p = NULL; }
    fclose(f);
    if (p) *n = h.n;
    return p;
}

static void cache_write(const char *path, uint64_t key, const void *p, size_t n)
{
    CacheHead h = { key, fnv(14695981039346656037ull, p, n), (uint32_t)n, 0 };
    char tmp[300];
    FILE *f;
    int ok;
    snprintf(tmp, sizeof tmp, "%s.%d", path, (int)gettid());
    if (!(f = fopen(tmp, "wb"))) return;
    ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(p, 1, n, f) == n;
    if (fclose(f) || !ok || rename(tmp, path)) remove(tmp);
}

/* The driver's own pipeline cache, for this very driver. */
static uint64_t pipe_key(void)
{
    uint64_t k = fnv(14695981039346656037ull, am_vk.props.pipelineCacheUUID, VK_UUID_SIZE);
    uint32_t v[4] = { am_vk.props.vendorID, am_vk.props.deviceID, am_vk.props.driverVersion, SPV_CACHE };
    return fnv(k, v, sizeof v);
}

void am_vk_pipes_load(VkPipelineCacheCreateInfo *ci)
{
    size_t n = 0;
    ci->pInitialData = cache_on() ? cache_read(SPV_DIR "/pipelines", pipe_key(), &n) : NULL;
    ci->initialDataSize = n;
}

static void *pipes_save(void *arg)
{
    size_t n = 0;
    void *p;
    (void)arg;
    if (vkGetPipelineCacheData(am_vk.device, am_vk.pipeline_cache, &n, NULL) == VK_SUCCESS && n && (p = malloc(n))) {
        if (vkGetPipelineCacheData(am_vk.device, am_vk.pipeline_cache, &n, p) == VK_SUCCESS)
            cache_write(SPV_DIR "/pipelines", pipe_key(), p, n);
        free(p);
    }
    return NULL;
}

/* Once a frame, with the number of pipelines made so far: saved when none has been added for five seconds. */
void am_vk_pipes_frame(unsigned made)
{
    static unsigned saved, last, still;
    pthread_t t;
    if (made != last) { last = made; still = 0; return; }
    if (made == saved || ++still < 300 || !cache_on()) return;
    saved = made;
    if (!pthread_create(&t, NULL, pipes_save, NULL)) pthread_detach(t);
}
#endif

static uint32_t *compile_now(const char *src, size_t len, const char *name, const char *entry,
                         VkShaderStageFlagBits stage, const unsigned shift[3], size_t *nwords, char **log);

static uint32_t *compile(const char *src, size_t len, const char *name, const char *entry,
                         VkShaderStageFlagBits stage, const unsigned shift[3], size_t *nwords, char **log)
{
#ifdef __ANDROID__
    if (cache_on()) {
        uint32_t v[6] = { SPV_CACHE, (uint32_t)stage, shift[0], shift[1], shift[2], 0 };
        uint64_t k;
        uint32_t *w;
        size_t n = 0;
        char path[96];
#ifdef AM_SPV_OPT
        v[5] = (uint32_t)spv_opt();
#endif
        k = fnv(fnv(fnv(14695981039346656037ull, v, sizeof v), entry, strlen(entry) + 1), src, len);
        snprintf(path, sizeof path, SPV_DIR "/%016llx", (unsigned long long)k);
        if (log) *log = NULL;
        if ((w = (uint32_t *)cache_read(path, k, &n))) { *nwords = n / 4; return w; }
        if ((w = compile_now(src, len, name, entry, stage, shift, nwords, log))) cache_write(path, k, w, *nwords * 4);
        return w;
    }
#endif
    return compile_now(src, len, name, entry, stage, shift, nwords, log);
}

static uint32_t *compile_now(const char *src, size_t len, const char *name, const char *entry,
                         VkShaderStageFlagBits stage, const unsigned shift[3], size_t *nwords, char **log)
{
    glslang_input_t in;
    glslang_shader_t *sh;
    glslang_program_t *prog;
    glslang_stage_t gs = stage == VK_SHADER_STAGE_VERTEX_BIT ? GLSLANG_STAGE_VERTEX : GLSLANG_STAGE_FRAGMENT;
    uint32_t *out = NULL;
    char *text;
    int messages = GLSLANG_MSG_SPV_RULES_BIT | GLSLANG_MSG_VULKAN_RULES_BIT | GLSLANG_MSG_READ_HLSL_BIT;

    if (log) *log = NULL;
    if (!glslang_up()) { fprintf(stderr, "  [VK] glslang failed to start\n"); return NULL; }
    /* glslang wants a terminated string; the generators hand over lengths. */
    text = (char *)malloc(len + 1);
    if (!text) return NULL;
    memcpy(text, src, len);
    text[len] = 0;

    memset(&in, 0, sizeof in);
    in.language = GLSLANG_SOURCE_HLSL;
    in.stage = gs;
    in.client = GLSLANG_CLIENT_VULKAN;
    in.client_version = GLSLANG_TARGET_VULKAN_1_1;   /* runs on both paths */
    in.target_language = GLSLANG_TARGET_SPV;
    in.target_language_version = GLSLANG_TARGET_SPV_1_3;
    in.code = text;
    in.default_version = 100;
    in.default_profile = GLSLANG_NO_PROFILE;
    in.messages = (glslang_messages_t)messages;
    in.resource = glslang_default_resource();

    sh = glslang_shader_create(&in);
    if (!sh) { free(text); return NULL; }
    glslang_shader_set_entry_point(sh, "main");
    glslang_shader_set_source_entry_point(sh, entry);
    glslang_shader_shift_binding(sh, GLSLANG_RESOURCE_TYPE_UBO, shift[0]);
    glslang_shader_shift_binding(sh, GLSLANG_RESOURCE_TYPE_TEXTURE, shift[1]);
    glslang_shader_shift_binding(sh, GLSLANG_RESOURCE_TYPE_SAMPLER, shift[2]);
    glslang_shader_set_options(sh, GLSLANG_SHADER_AUTO_MAP_BINDINGS | GLSLANG_SHADER_AUTO_MAP_LOCATIONS);
    /* D3D's clip space has y up, Vulkan's down. */
    if (gs == GLSLANG_STAGE_VERTEX) glslang_shader_set_invert_y(sh, true);

    if (!glslang_shader_preprocess(sh, &in) || !glslang_shader_parse(sh, &in)) {
        const char *m = glslang_shader_get_info_log(sh);
        if (log) *log = strdup(m ? m : "?");
        else fprintf(stderr, "  [VK] shader %s (%s) failed:\n%s\n", name ? name : "?", entry, m);
        glslang_shader_delete(sh);
        free(text);
        return NULL;
    }
    prog = glslang_program_create();
    glslang_program_add_shader(prog, sh);
    if (!glslang_program_link(prog, messages) || !glslang_program_map_io(prog)) {
        const char *m = glslang_program_get_info_log(prog);
        if (log) *log = strdup(m ? m : "?");
        else fprintf(stderr, "  [VK] shader %s (%s) failed to link:\n%s\n", name ? name : "?", entry, m);
    } else {
        size_t n;
        glslang_program_SPIRV_generate(prog, gs);
        n = glslang_program_SPIRV_get_size(prog);
        if (glslang_program_SPIRV_get_messages(prog))
            fprintf(stderr, "  [VK] shader %s: %s\n", name ? name : "?", glslang_program_SPIRV_get_messages(prog));
        out = (uint32_t *)malloc(n * sizeof *out);
        if (out) {
            memcpy(out, glslang_program_SPIRV_get_ptr(prog), n * sizeof *out);
            *nwords = n;
#ifdef AM_SPV_OPT
            if (spv_opt()) {
                uint32_t *o = am_vk_spirv_opt(out, n, &n);
                if (o) { free(out); out = o; *nwords = n; }
            }
#endif
        }
    }
    glslang_program_delete(prog);
    glslang_shader_delete(sh);
    free(text);
    return out;
}

uint32_t *am_vk_hlsl_spirv(const char *src, size_t len, const char *name, const char *entry,
                           VkShaderStageFlagBits stage, size_t *n, char **log)
{
    static const unsigned vs[3] = { 0, 48, 56 }, fs[3] = { 8, 16, 32 };
    return compile(src, len, name, entry, stage, stage == VK_SHADER_STAGE_VERTEX_BIT ? vs : fs, n, log);
}

VkShaderModule am_vk_shader_hlsl(const char *src, size_t len, const char *name,
                                 const char *entry, VkShaderStageFlagBits stage)
{
    static const unsigned shift[3] = { AM_VK_BIND_CBUFFER, AM_VK_BIND_TEXTURE, AM_VK_BIND_SAMPLER };
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    VkShaderModule mod = VK_NULL_HANDLE;
    size_t n = 0;
    uint32_t *w = compile(src, len, name, entry, stage, shift, &n, NULL);
    if (!w) return VK_NULL_HANDLE;
    ci.codeSize = n * sizeof *w;
    ci.pCode = w;
    if (vkCreateShaderModule(am_vk.device, &ci, NULL, &mod) != VK_SUCCESS)
        mod = VK_NULL_HANDLE;
    free(w);
    return mod;
}
