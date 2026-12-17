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

static SDL_InitState s_init;

static int glslang_up(void)
{
    if (SDL_ShouldInit(&s_init)) {
        int ok = glslang_initialize_process();
        SDL_SetInitialized(&s_init, ok ? true : false);
    }
    return SDL_GetAtomicInt(&s_init.status) == SDL_INIT_STATUS_INITIALIZED;
}

static uint32_t *compile(const char *src, size_t len, const char *name, const char *entry,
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
