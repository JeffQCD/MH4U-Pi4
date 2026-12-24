// V3DV turns the early depth test off for the rest of a job at the first draw that writes depth with VK_COMPARE_OP_ALWAYS,
// and from there on in the whole command buffer at any draw that writes gl_FragDepth (cmd_buffer_update_ez_state:
// incompatible_ez_test is never put back). The main pass began with two such draws, so none of the scene had the test:
//
// - The game clears its depth with a rectangle that always passes the test. The renderer finds it (native_gpu's
//   FirstDrawClears: it writes every pixel of the area) and begins the pass with colour and depth cleared, depth to 1.0.
// - The driver clears an area that is not whole tiles with a rectangle of its own, with ALWAYS too.
//
// Here such a pass begins at its first draw, and nothing in it says ALWAYS. The game's rectangle is the clear: in a pass (a
// job) of its own that loads, at depth 1.0 with GREATER_OR_EQUAL, which every value of a normalised format passes. Then the
// scene's pass loads that, and the rectangle is drawn in it as the game has it, with LESS_OR_EQUAL: the same as ALWAYS over
// 1.0. The same picture, depth and stencil. Off with the rest of the early test: MH4U_NO_EARLY_Z=1.
#include "depth_clear.h"

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace rpi4 {
namespace {

// the driver's
PFN_vkCreateRenderPass g_create_pass = nullptr;
PFN_vkDestroyRenderPass g_destroy_pass = nullptr;
PFN_vkCreateShaderModule g_create_module = nullptr;
PFN_vkCreateGraphicsPipelines g_create_pipelines = nullptr;
PFN_vkDestroyPipeline g_destroy_pipeline = nullptr;
PFN_vkCmdBeginRenderPass g_begin_pass = nullptr;
PFN_vkCmdEndRenderPass g_end_pass = nullptr;
PFN_vkCmdPipelineBarrier g_barrier = nullptr;
PFN_vkCmdBindPipeline g_bind = nullptr;
PFN_vkCmdSetViewport g_viewport = nullptr;
PFN_vkCmdClearAttachments g_clear = nullptr;
PFN_vkCmdDraw g_draw = nullptr;
PFN_vkCmdDrawIndexed g_draw_indexed = nullptr;

struct Twins {
    VkPipeline clear = VK_NULL_HANDLE;  // with GREATER_OR_EQUAL
    VkPipeline first = VK_NULL_HANDLE;  // with LESS_OR_EQUAL
};

struct Commands {
    VkPipeline bound = VK_NULL_HANDLE;
    VkViewport viewport{};
    // a pass the renderer has begun and the driver has not
    bool held = false;
    VkRenderPassBeginInfo info{};
    VkClearValue values[2]{};
    VkRenderPass load = VK_NULL_HANDLE;
};

std::mutex g_lock;  // (pipelines are made on the renderer's workers)
std::unordered_map<VkRenderPass, VkRenderPass> g_clearing;  // a pass that clears colour and depth -> the same, loading them
std::unordered_map<VkPipeline, Twins> g_twins;  // of the pipelines that write depth with ALWAYS
std::unordered_map<VkCommandBuffer, Commands> g_commands;
std::unordered_set<VkShaderModule> g_plain_depth;  // the modules that leave the depth as the rasterizer has it

// No depth of these is over 1.0, whatever is in the image.
bool Normalised(VkFormat f) {
    return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_X8_D24_UNORM_PACK32 || f == VK_FORMAT_D16_UNORM;
}

VKAPI_ATTR VkResult VKAPI_CALL CreatePass(VkDevice device, const VkRenderPassCreateInfo* info,
                                          const VkAllocationCallbacks* allocator, VkRenderPass* out) {
    const VkResult r = g_create_pass(device, info, allocator, out);
    if (r == VK_SUCCESS && info->attachmentCount == 2 && info->pAttachments[0].loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR &&
        info->pAttachments[1].loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR && info->subpassCount == 1 &&
        info->pSubpasses[0].pDepthStencilAttachment != nullptr &&
        info->pSubpasses[0].pDepthStencilAttachment->attachment == 1 && Normalised(info->pAttachments[1].format)) {
        VkRenderPass pass = VK_NULL_HANDLE;
        VkAttachmentDescription loaded[2] = {info->pAttachments[0], info->pAttachments[1]};
        for (VkAttachmentDescription& a : loaded) {
            a.loadOp = a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            a.initialLayout = a.finalLayout;
        }
        VkRenderPassCreateInfo load = *info;
        load.pAttachments = loaded;
        if (g_create_pass(device, &load, allocator, &pass) != VK_SUCCESS) {
            return r;
        }
        std::lock_guard lock(g_lock);
        g_clearing[*out] = pass;
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL DestroyPass(VkDevice device, VkRenderPass pass, const VkAllocationCallbacks* allocator) {
    VkRenderPass load = VK_NULL_HANDLE;
    {
        std::lock_guard lock(g_lock);
        if (const auto it = g_clearing.find(pass); it != g_clearing.end()) {
            load = it->second;
            g_clearing.erase(it);
        }
    }
    if (load != VK_NULL_HANDLE) {
        g_destroy_pass(device, load, allocator);
    }
    g_destroy_pass(device, pass, allocator);
}

// Whether a stage's depth is not the rasterizer's: the module has the DepthReplacing execution mode, or cannot be read here.
bool WritesFragDepth(const VkGraphicsPipelineCreateInfo& info) {
    std::lock_guard lock(g_lock);
    for (uint32_t i = 0; i < info.stageCount; ++i) {
        if (info.pStages[i].stage == VK_SHADER_STAGE_FRAGMENT_BIT) {
            return !g_plain_depth.contains(info.pStages[i].module);
        }
    }
    return false;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateModule(VkDevice device, const VkShaderModuleCreateInfo* info,
                                            const VkAllocationCallbacks* allocator, VkShaderModule* out) {
    const VkResult r = g_create_module(device, info, allocator, out);
    if (r != VK_SUCCESS) {
        return r;
    }
    constexpr uint32_t kHeader = 5, kOpExecutionMode = 16, kDepthReplacing = 12;
    bool replaces = false;
    const size_t words = info->codeSize / 4;
    for (size_t at = kHeader; at < words;) {
        const uint32_t op = info->pCode[at] & 0xFFFF, size = info->pCode[at] >> 16;
        if (size == 0) {
            replaces = true;
            break;
        }
        replaces |= op == kOpExecutionMode && size >= 3 && at + 2 < words && info->pCode[at + 2] == kDepthReplacing;
        at += size;
    }
    std::lock_guard lock(g_lock);
    if (replaces) {
        g_plain_depth.erase(*out);  // (a handle used again)
    } else {
        g_plain_depth.insert(*out);
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL CreatePipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                               const VkGraphicsPipelineCreateInfo* infos,
                                               const VkAllocationCallbacks* allocator, VkPipeline* out) {
    const VkResult r = g_create_pipelines(device, cache, count, infos, allocator, out);
    if (r != VK_SUCCESS) {
        return r;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const VkPipelineDepthStencilStateCreateInfo* depth = infos[i].pDepthStencilState;
        if (depth == nullptr || depth->depthTestEnable == VK_FALSE || depth->depthWriteEnable == VK_FALSE ||
            depth->depthCompareOp != VK_COMPARE_OP_ALWAYS || WritesFragDepth(infos[i])) {
            continue;
        }
        VkPipelineDepthStencilStateCreateInfo state = *depth;
        VkGraphicsPipelineCreateInfo info = infos[i];
        info.pDepthStencilState = &state;
        Twins twins;  // (the same shaders: the driver has them compiled)
        state.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        if (g_create_pipelines(device, cache, 1, &info, allocator, &twins.clear) != VK_SUCCESS) {
            continue;
        }
        state.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        if (g_create_pipelines(device, cache, 1, &info, allocator, &twins.first) != VK_SUCCESS) {
            g_destroy_pipeline(device, twins.clear, allocator);
            continue;
        }
        std::lock_guard lock(g_lock);
        g_twins[out[i]] = twins;
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL DestroyPipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* allocator) {
    Twins twins;
    {
        std::lock_guard lock(g_lock);
        if (const auto it = g_twins.find(pipeline); it != g_twins.end()) {
            twins = it->second;
            g_twins.erase(it);
        }
    }
    g_destroy_pipeline(device, twins.clear, allocator);  // (null: nothing)
    g_destroy_pipeline(device, twins.first, allocator);
    g_destroy_pipeline(device, pipeline, allocator);
}

// The commands' state. (A command buffer is recorded by one thread; the map is not. Its elements stay where they are.)
Commands& Of(VkCommandBuffer cmd) {
    std::lock_guard lock(g_lock);
    return g_commands[cmd];
}

// The held pass as the renderer asked for it.
void BeginHeld(VkCommandBuffer cmd, Commands& c) {
    if (c.held) {
        c.held = false;
        g_begin_pass(cmd, &c.info, VK_SUBPASS_CONTENTS_INLINE);
    }
}

VKAPI_ATTR void VKAPI_CALL BeginPass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
    Commands& c = Of(cmd);
    c.held = false;
    if (info->pNext == nullptr && info->clearValueCount == 2 &&
        info->pClearValues[1].depthStencil.depth == 1.0f && contents == VK_SUBPASS_CONTENTS_INLINE) {
        std::lock_guard lock(g_lock);
        if (const auto it = g_clearing.find(info->renderPass); it != g_clearing.end()) {
            c.held = true;
            c.load = it->second;
        }
    }
    if (!c.held) {
        g_begin_pass(cmd, info, contents);
        return;
    }
    c.info = *info;
    c.values[0] = info->pClearValues[0];
    c.values[1] = info->pClearValues[1];
    c.info.pClearValues = c.values;
}

VKAPI_ATTR void VKAPI_CALL EndPass(VkCommandBuffer cmd) {
    BeginHeld(cmd, Of(cmd));
    g_end_pass(cmd);
}

VKAPI_ATTR void VKAPI_CALL ClearAttachments(VkCommandBuffer cmd, uint32_t count, const VkClearAttachment* attachments,
                                            uint32_t rects, const VkClearRect* rect) {
    BeginHeld(cmd, Of(cmd));
    g_clear(cmd, count, attachments, rects, rect);
}

VKAPI_ATTR void VKAPI_CALL Bind(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) {
        Of(cmd).bound = pipeline;
    }
    g_bind(cmd, point, pipeline);
}

VKAPI_ATTR void VKAPI_CALL SetViewport(VkCommandBuffer cmd, uint32_t first, uint32_t count, const VkViewport* viewports) {
    if (first == 0 && count > 0) {
        Of(cmd).viewport = viewports[0];
    }
    g_viewport(cmd, first, count, viewports);
}

// `draw`: the driver's draw with the caller's arguments.
template <typename F>
void DrawIn(VkCommandBuffer cmd, uint32_t vertices, uint32_t instances, F draw) {
    Commands& c = Of(cmd);
    if (!c.held) {
        draw();
        return;
    }
    Twins twins;
    if (vertices <= 6 && instances == 1) {
        std::lock_guard lock(g_lock);
        if (const auto it = g_twins.find(c.bound); it != g_twins.end()) {
            twins = it->second;
        }
    }
    if (twins.clear == VK_NULL_HANDLE) {
        BeginHeld(cmd, c);
        draw();
        return;
    }
    c.held = false;
    VkRenderPassBeginInfo load = c.info;
    load.renderPass = c.load;
    load.clearValueCount = 0;
    load.pClearValues = nullptr;
    VkViewport one = c.viewport;
    one.minDepth = one.maxDepth = 1.0f;

    g_begin_pass(cmd, &load, VK_SUBPASS_CONTENTS_INLINE);
    g_bind(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, twins.clear);
    g_viewport(cmd, 0, 1, &one);
    draw();
    g_end_pass(cmd);

    constexpr VkPipelineStageFlags kStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = barrier.srcAccessMask | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    g_barrier(cmd, kStages, kStages, 0, 1, &barrier, 0, nullptr, 0, nullptr);

    g_begin_pass(cmd, &load, VK_SUBPASS_CONTENTS_INLINE);
    g_bind(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, twins.first);
    g_viewport(cmd, 0, 1, &c.viewport);
    draw();
    g_bind(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, c.bound);
}

VKAPI_ATTR void VKAPI_CALL Draw(VkCommandBuffer cmd, uint32_t vertices, uint32_t instances, uint32_t first,
                                uint32_t first_instance) {
    DrawIn(cmd, vertices, instances, [&] { g_draw(cmd, vertices, instances, first, first_instance); });
}

VKAPI_ATTR void VKAPI_CALL DrawIndexed(VkCommandBuffer cmd, uint32_t indices, uint32_t instances, uint32_t first,
                                       int32_t offset, uint32_t first_instance) {
    DrawIn(cmd, indices, instances, [&] { g_draw_indexed(cmd, indices, instances, first, offset, first_instance); });
}

template <typename F>
PFN_vkVoidFunction Take(F& driver, F ours, PFN_vkVoidFunction f) {
    driver = reinterpret_cast<F>(f);
    return reinterpret_cast<PFN_vkVoidFunction>(ours);
}

template <typename F>
PFN_vkVoidFunction Keep(F& driver, PFN_vkVoidFunction f) {
    driver = reinterpret_cast<F>(f);
    return f;
}

}  // namespace

PFN_vkVoidFunction DepthClearProc(const char* name, PFN_vkVoidFunction f) {
    static const bool off = [] {
        const char* v = std::getenv("MH4U_NO_EARLY_Z");
        return v != nullptr && *v == '1';
    }();
    if (off || f == nullptr) {
        return f;
    }
    const auto is = [name](const char* s) { return std::strcmp(name, s) == 0; };
    if (is("vkCreateRenderPass")) return Take(g_create_pass, &CreatePass, f);
    if (is("vkDestroyRenderPass")) return Take(g_destroy_pass, &DestroyPass, f);
    if (is("vkCreateShaderModule")) return Take(g_create_module, &CreateModule, f);
    if (is("vkCreateGraphicsPipelines")) return Take(g_create_pipelines, &CreatePipelines, f);
    if (is("vkDestroyPipeline")) return Take(g_destroy_pipeline, &DestroyPipeline, f);
    if (is("vkCmdBeginRenderPass")) return Take(g_begin_pass, &BeginPass, f);
    if (is("vkCmdEndRenderPass")) return Take(g_end_pass, &EndPass, f);
    if (is("vkCmdPipelineBarrier")) return Keep(g_barrier, f);
    if (is("vkCmdBindPipeline")) return Take(g_bind, &Bind, f);
    if (is("vkCmdSetViewport")) return Take(g_viewport, &SetViewport, f);
    if (is("vkCmdClearAttachments")) return Take(g_clear, &ClearAttachments, f);
    if (is("vkCmdDraw")) return Take(g_draw, &Draw, f);
    if (is("vkCmdDrawIndexed")) return Take(g_draw_indexed, &DrawIndexed, f);
    return f;
}

}  // namespace rpi4
