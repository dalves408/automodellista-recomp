/*
 * Auto Modellista, Android: SPIR-V through SPIRV-Tools' optimizer (the NDK's copy) before the driver sees it.
 *
 * glslang writes its SPIR-V plainly: every parameter copied, nothing folded. An Adreno 506's driver of 2018 (Vulkan
 * 1.1.66, a Moto G5 Plus) fails to link some of the combiners' shaders in that form, and takes 8 s for the generic
 * one; optimized they all link, in half the time or less.
 */
#include <spirv-tools/optimizer.hpp>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

/* The optimized words (free), or NULL: keep the original. */
extern "C" uint32_t *am_vk_spirv_opt(const uint32_t *w, size_t n, size_t *out_n)
{
    spvtools::Optimizer opt(SPV_ENV_VULKAN_1_1);
    spvtools::OptimizerOptions o;
    std::vector<uint32_t> out;
    uint32_t *r;
    opt.RegisterPerformancePasses();
    o.set_run_validator(false);
    if (!opt.Run(w, n, &out, o) || out.empty()) return nullptr;
    r = static_cast<uint32_t *>(std::malloc(out.size() * sizeof *r));
    if (!r) return nullptr;
    std::memcpy(r, out.data(), out.size() * sizeof *r);
    *out_n = out.size();
    return r;
}
