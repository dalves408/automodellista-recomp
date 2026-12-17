/*
 * vk_smoke: checks the Vulkan core (src/vk) on this machine.
 *
 * Opens an SDL3 window, brings Vulkan up (1.3 path, or 1.1 with
 * AM_VK_API=1.1), compiles an HLSL vertex and pixel shader through glslang,
 * draws a triangle with a depth buffer into an offscreen image each frame,
 * copies that to the swap chain and presents. After the last frame it reads
 * the centre pixel back and checks it is the triangle's colour.
 *
 *   vk_smoke [frames]      default 120; 0 runs until the window is closed
 *
 * Exit code 0 when the pixel matches.
 */
#include "am_vk.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char HLSL[] =
    "cbuffer Frame : register(b0) { float4 tint; float4 offset; };\n"
    "struct VOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
    "VOut vs_main(uint id : SV_VertexID) {\n"
    "    /* D3D clip space: y up. A big triangle over the centre, z 0.5. */\n"
    "    float2 p[3] = { float2(-0.8, -0.8), float2(0.0, 0.8), float2(0.8, -0.8) };\n"
    "    VOut o; o.pos = float4(p[id] + offset.xy, 0.5, 1.0);\n"
    "    o.col = float4(id == 0, id == 1, id == 2, 1.0);\n"
    "    return o;\n"
    "}\n"
    "float4 ps_main(VOut i) : SV_Target { return float4(tint.rgb, 1.0); }\n";

typedef struct { float tint[4], offset[4]; } FrameConsts;

static VkFormat depth_format(void)
{
    VkFormat c[] = { VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D32_SFLOAT };
    int i;
    for (i = 0; i < 3; i++) {
        VkFormatProperties p;
        vkGetPhysicalDeviceFormatProperties(am_vk.phys, c[i], &p);
        if (p.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) return c[i];
    }
    return VK_FORMAT_UNDEFINED;
}

typedef struct { VkImage image; VkDeviceMemory mem; VkImageView view; } Img;

static int make_image(Img *im, VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImageAspectFlags aspect)
{
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    VkMemoryRequirements req;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = f;
    ci.extent.width = w; ci.extent.height = h; ci.extent.depth = 1;
    ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    if (vkCreateImage(am_vk.device, &ci, NULL, &im->image) != VK_SUCCESS) return 0;
    vkGetImageMemoryRequirements(am_vk.device, im->image, &req);
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = (uint32_t)am_vk_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(am_vk.device, &ai, NULL, &im->mem) != VK_SUCCESS) return 0;
    vkBindImageMemory(am_vk.device, im->image, im->mem, 0);
    vi.image = im->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = f;
    vi.subresourceRange.aspectMask = aspect;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    return vkCreateImageView(am_vk.device, &vi, NULL, &im->view) == VK_SUCCESS;
}

static void free_image(Img *im)
{
    if (im->view) { am_vk_forget_view(im->view); vkDestroyImageView(am_vk.device, im->view, NULL); }
    if (im->image) vkDestroyImage(am_vk.device, im->image, NULL);
    if (im->mem) vkFreeMemory(am_vk.device, im->mem, NULL);
    memset(im, 0, sizeof *im);
}

int main(int argc, char **argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 120, n = 0, quit = 0, rc = 1;
    const uint32_t W = 640, H = 480;
    SDL_Window *win;
    VkShaderModule vs, ps;
    VkFormat df;
    Img color = { 0 }, depth = { 0 };
    VkDescriptorSetLayout dsl;
    VkPipelineLayout pl;
    VkPipeline pipe;
    VkDescriptorPool pool;
    VkDescriptorSet set[AM_VK_FRAMES];
    AmVkBuffer ubo[AM_VK_FRAMES], rb;
    int f;
    VkImageAspectFlags daspect;

    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 2; }
    win = SDL_CreateWindow("vk_smoke", (int)W, (int)H, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 2; }
    if (!am_vk_init(win, 1)) return 3;

    vs = am_vk_shader_hlsl(HLSL, sizeof HLSL - 1, "smoke", "vs_main", VK_SHADER_STAGE_VERTEX_BIT);
    ps = am_vk_shader_hlsl(HLSL, sizeof HLSL - 1, "smoke", "ps_main", VK_SHADER_STAGE_FRAGMENT_BIT);
    if (!vs || !ps) return 4;

    df = depth_format();
    daspect = VK_IMAGE_ASPECT_DEPTH_BIT | (df != VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    if (!make_image(&color, VK_FORMAT_R8G8B8A8_UNORM, W, H,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT)
        || !make_image(&depth, df, W, H, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, daspect)) {
        fprintf(stderr, "offscreen images failed\n");
        return 5;
    }

    {   /* descriptor layout: b0 for both stages */
        VkDescriptorSetLayoutBinding b = { AM_VK_BIND_CBUFFER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
        VkDescriptorSetLayoutCreateInfo dl = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        VkDescriptorPoolSize ps_ = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, AM_VK_FRAMES };
        VkDescriptorPoolCreateInfo dp = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dl.bindingCount = 1; dl.pBindings = &b;
        vkCreateDescriptorSetLayout(am_vk.device, &dl, NULL, &dsl);
        pli.setLayoutCount = 1; pli.pSetLayouts = &dsl;
        vkCreatePipelineLayout(am_vk.device, &pli, NULL, &pl);
        dp.maxSets = AM_VK_FRAMES; dp.poolSizeCount = 1; dp.pPoolSizes = &ps_;
        vkCreateDescriptorPool(am_vk.device, &dp, NULL, &pool);
        for (f = 0; f < AM_VK_FRAMES; f++) {
            VkDescriptorSetAllocateInfo da = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            VkDescriptorBufferInfo bi;
            VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            am_vk_buffer(&ubo[f], sizeof(FrameConsts), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            da.descriptorPool = pool; da.descriptorSetCount = 1; da.pSetLayouts = &dsl;
            vkAllocateDescriptorSets(am_vk.device, &da, &set[f]);
            bi.buffer = ubo[f].buffer; bi.offset = 0; bi.range = sizeof(FrameConsts);
            w.dstSet = set[f]; w.dstBinding = AM_VK_BIND_CBUFFER; w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w.pBufferInfo = &bi;
            vkUpdateDescriptorSets(am_vk.device, 1, &w, 0, NULL);
        }
    }

    {   /* pipeline: viewport and scissor dynamic */
        VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                                  { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
        VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        VkPipelineColorBlendAttachmentState ba;
        VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        VkGraphicsPipelineCreateInfo gp = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        AmVkPipelineTarget tgt;
        st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = vs; st[0].pName = "main";
        st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = ps; st[1].pName = "main";
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        vp.viewportCount = 1; vp.scissorCount = 1;
        rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        ds.depthTestEnable = VK_TRUE; ds.depthWriteEnable = VK_TRUE; ds.depthCompareOp = VK_COMPARE_OP_LESS;
        memset(&ba, 0, sizeof ba);
        ba.colorWriteMask = 0xF;
        cb.attachmentCount = 1; cb.pAttachments = &ba;
        dy.dynamicStateCount = 2; dy.pDynamicStates = dyn;
        gp.stageCount = 2; gp.pStages = st;
        gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
        gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb; gp.pDynamicState = &dy; gp.layout = pl;
        am_vk_pipeline_target(&tgt, VK_FORMAT_R8G8B8A8_UNORM, df, &gp);
        if (vkCreateGraphicsPipelines(am_vk.device, am_vk.pipeline_cache, 1, &gp, NULL, &pipe) != VK_SUCCESS) {
            fprintf(stderr, "pipeline failed\n");
            return 6;
        }
    }
    am_vk_buffer(&rb, 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

    while (!quit && (frames <= 0 || n < frames)) {
        SDL_Event ev;
        FrameConsts *k;
        VkCommandBuffer c;
        AmVkPass pass;
        VkViewport v = { 0, 0, (float)W, (float)H, 0, 1 };
        VkRect2D sc = { { 0, 0 }, { W, H } };
        VkImageBlit bl;
        int last = frames > 0 && n == frames - 1;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) quit = 1;
            if (ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) am_vk_resized();
        }
        if (!am_vk_frame_begin()) { SDL_Delay(10); continue; }
        c = am_vk.cmd;
        k = (FrameConsts *)ubo[am_vk.frame].map;
        k->tint[0] = 1.0f; k->tint[1] = 0.5f; k->tint[2] = (float)(n % 60) / 60.0f * (last ? 0 : 1); k->tint[3] = 1;
        k->offset[0] = k->offset[1] = 0;

        am_vk_barrier(c, color.image, VK_IMAGE_ASPECT_COLOR_BIT, n ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                      : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        if (!n) am_vk_barrier(c, depth.image, daspect, VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        memset(&pass, 0, sizeof pass);
        pass.color_view = color.view; pass.color_format = VK_FORMAT_R8G8B8A8_UNORM; pass.color_clear = 1;
        pass.clear_color[0] = 0.0f; pass.clear_color[1] = 0.1f; pass.clear_color[2] = 0.3f; pass.clear_color[3] = 1;
        pass.depth_view = depth.view; pass.depth_format = df; pass.depth_clear = 1; pass.clear_depth = 1.0f;
        pass.extent.width = W; pass.extent.height = H;
        am_vk_begin_pass(c, &pass);
        vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set[am_vk.frame], 0, NULL);
        vkCmdSetViewport(c, 0, 1, &v);
        vkCmdSetScissor(c, 0, 1, &sc);
        vkCmdDraw(c, 3, 1, 0, 0);
        am_vk_end_pass(c);

        am_vk_barrier(c, color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        am_vk_barrier(c, am_vk.sc_image[am_vk.image], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        memset(&bl, 0, sizeof bl);
        bl.srcSubresource.aspectMask = bl.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bl.srcSubresource.layerCount = bl.dstSubresource.layerCount = 1;
        bl.srcOffsets[1].x = (int32_t)W; bl.srcOffsets[1].y = (int32_t)H; bl.srcOffsets[1].z = 1;
        bl.dstOffsets[1].x = (int32_t)am_vk.extent.width; bl.dstOffsets[1].y = (int32_t)am_vk.extent.height;
        bl.dstOffsets[1].z = 1;
        vkCmdBlitImage(c, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, am_vk.sc_image[am_vk.image],
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
        am_vk_barrier(c, am_vk.sc_image[am_vk.image], VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        if (last) {
            VkBufferImageCopy cp;
            memset(&cp, 0, sizeof cp);
            cp.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            cp.imageSubresource.layerCount = 1;
            cp.imageOffset.x = (int32_t)W / 2; cp.imageOffset.y = (int32_t)H / 2;
            cp.imageExtent.width = 1; cp.imageExtent.height = 1; cp.imageExtent.depth = 1;
            vkCmdCopyImageToBuffer(c, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.buffer, 1, &cp);
        }
        am_vk_frame_end();
        n++;
    }
    am_vk_wait_idle();
    if (frames > 0) {
        const uint8_t *px = (const uint8_t *)rb.map;
        /* tint (1, 0.5, 0) on the last frame: R 255, G 127/128, B 0 */
        int ok = px[0] == 255 && (px[1] == 127 || px[1] == 128) && px[2] == 0;
        fprintf(stderr, "vk_smoke: %d frames on the %s path; centre pixel %02X%02X%02X: %s\n", n,
                am_vk.path13 ? "1.3" : "1.1", px[0], px[1], px[2], ok ? "OK" : "WRONG");
        rc = ok ? 0 : 1;
    } else rc = 0;

    vkDestroyPipeline(am_vk.device, pipe, NULL);
    vkDestroyPipelineLayout(am_vk.device, pl, NULL);
    vkDestroyDescriptorPool(am_vk.device, pool, NULL);
    vkDestroyDescriptorSetLayout(am_vk.device, dsl, NULL);
    for (f = 0; f < AM_VK_FRAMES; f++) am_vk_buffer_free(&ubo[f]);
    am_vk_buffer_free(&rb);
    vkDestroyShaderModule(am_vk.device, vs, NULL);
    vkDestroyShaderModule(am_vk.device, ps, NULL);
    free_image(&color);
    free_image(&depth);
    am_vk_shutdown();
    SDL_DestroyWindow(win);
    SDL_Quit();
    return rc;
}
