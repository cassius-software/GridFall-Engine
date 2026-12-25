#pragma once
// ===========================================================================
//  render/vk/vk_native_renderer.hpp - Standalone Native Vulkan 1.3/1.4 Renderer
//
//  32-bit float infinite Reverse-Z depth buffer (D32_SFLOAT, GREATER_OR_EQUAL,
//  clear = 0.0f, near = 0.05 m). Single-pass three-layer draw:
//    1. World geometry, articulated agents, corpses, vehicles, intel, tracers
//    2. Inline depth clear -> dual-wield viewmodels + muzzle flashes (no clip)
//    3. Inline depth clear -> minimalist NDC crosshair & status bars
//
//  Uses gridfall::detmath exclusively (satisfies check_detmath.sh).
//  Zero wall-clock reads (satisfies check_no_wallclock.sh).
// ===========================================================================

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "../../core/detmath.hpp"
#include "../../sim/simulation.hpp"
#include "../fp_viewmodel_rig.hpp"

namespace gridfall::vk_native {

struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
    float r, g, b;
    float mat_id; // 0 glass, 1 drywall, 2 concrete, 3 steel, 4 bedrock, 5 emissive, 6 HUD
};

struct FramePushConstants {
    float view_proj[16];
    float sun_dir_intensity[4];
    float camera_pos_time[4];
    float venom_fx[4];     // x=ev100_punch, y=muzzle_flash, z=desaturation, w=venom_blend
    float render_flags[4]; // x=output_is_unorm, y=fog_density, z=damage_flash, w=is_viewmodel
};
static_assert(sizeof(FramePushConstants) == 128, "FramePushConstants must fit 128 B Vulkan minimum");

struct HandRenderState {
    viewmodel::PoseOutput pose{};
    ballistics::WeaponId  weapon = ballistics::WeaponId::None;
    float                 flash_01 = 0.0f;
};

struct RenderFrameInput {
    float eye[3]{0.0f, 1.62f, 0.0f};
    float yaw_rad = 0.0f;
    float pitch_rad = 0.0f;
    float fov_deg = 74.0f;
    float elapsed_s = 0.0f;
    float venom_fx[4]{0.0f, 0.0f, 0.0f, 0.0f};
    float damage_flash_01 = 0.0f;
    float crosshair_spread = 0.0f;
    bool  hide_viewmodels = false;
    bool  show_paused_tint = false;
    HandRenderState left_hand{};
    HandRenderState right_hand{};
};

struct Mat4 {
    float m[16]{};

    static Mat4 identity() noexcept {
        Mat4 r{};
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
        return r;
    }

    static Mat4 mul(const Mat4& a, const Mat4& b) noexcept {
        Mat4 r{};
        for (int c = 0; c < 4; ++c) {
            for (int row = 0; row < 4; ++row) {
                float s = 0.0f;
                for (int k = 0; k < 4; ++k) s += a.m[k * 4 + row] * b.m[c * 4 + k];
                r.m[c * 4 + row] = s;
            }
        }
        return r;
    }

    // Vulkan clip-space (Y-down) infinite Reverse-Z perspective matrix.
    static Mat4 perspective_reverse_z(float fov_y_rad, float aspect, float near_m) noexcept {
        const float half = fov_y_rad * 0.5f;
        const float f = gridfall::detmath::cos(half) / std::max(1e-5f, gridfall::detmath::sin(half));
        Mat4 p{};
        p.m[0]  = f / std::max(0.01f, aspect);
        p.m[5]  = -f;          // Vulkan Y-flip (preserves CCW front faces)
        p.m[10] = 0.0f;        // infinite far -> 0.0
        p.m[11] = -1.0f;
        p.m[14] = near_m;      // near -> 1.0
        return p;
    }

    static Mat4 look_at(const float eye[3], const float center[3], const float up[3]) noexcept {
        float fx = center[0] - eye[0];
        float fy = center[1] - eye[1];
        float fz = center[2] - eye[2];
        const float fl = std::sqrt(fx * fx + fy * fy + fz * fz);
        if (fl > 1e-6f) { fx /= fl; fy /= fl; fz /= fl; }

        float sx = fy * up[2] - fz * up[1];
        float sy = fz * up[0] - fx * up[2];
        float sz = fx * up[1] - fy * up[0];
        const float sl = std::sqrt(sx * sx + sy * sy + sz * sz);
        if (sl > 1e-6f) { sx /= sl; sy /= sl; sz /= sl; }

        const float ux = sy * fz - sz * fy;
        const float uy = sz * fx - sx * fz;
        const float uz = sx * fy - sy * fx;

        Mat4 v{};
        v.m[0]  = sx;  v.m[4]  = sy;  v.m[8]  = sz;  v.m[12] = -(sx * eye[0] + sy * eye[1] + sz * eye[2]);
        v.m[1]  = ux;  v.m[5]  = uy;  v.m[9]  = uz;  v.m[13] = -(ux * eye[0] + uy * eye[1] + uz * eye[2]);
        v.m[2]  = -fx; v.m[6]  = -fy; v.m[10] = -fz; v.m[14] =  (fx * eye[0] + fy * eye[1] + fz * eye[2]);
        v.m[15] = 1.0f;
        return v;
    }
};

inline void append_box(std::vector<Vertex>& out,
                       float x0, float y0, float z0,
                       float x1, float y1, float z1,
                       float r, float g, float b, float mat_id) {
    auto quad = [&](float ax, float ay, float az,
                    float bx, float by, float bz,
                    float cx, float cy, float cz,
                    float dx, float dy, float dz,
                    float nx, float ny, float nz) {
        out.push_back({ax, ay, az, nx, ny, nz, r, g, b, mat_id});
        out.push_back({bx, by, bz, nx, ny, nz, r, g, b, mat_id});
        out.push_back({cx, cy, cz, nx, ny, nz, r, g, b, mat_id});
        out.push_back({ax, ay, az, nx, ny, nz, r, g, b, mat_id});
        out.push_back({cx, cy, cz, nx, ny, nz, r, g, b, mat_id});
        out.push_back({dx, dy, dz, nx, ny, nz, r, g, b, mat_id});
    };
    quad(x0, y0, z1, x1, y0, z1, x1, y1, z1, x0, y1, z1,  0,  0,  1); // +Z
    quad(x1, y0, z0, x0, y0, z0, x0, y1, z0, x1, y1, z0,  0,  0, -1); // -Z
    quad(x1, y0, z1, x1, y0, z0, x1, y1, z0, x1, y1, z1,  1,  0,  0); // +X
    quad(x0, y0, z0, x0, y0, z1, x0, y1, z1, x0, y1, z0, -1,  0,  0); // -X
    quad(x0, y1, z1, x1, y1, z1, x1, y1, z0, x0, y1, z0,  0,  1,  0); // +Y
    quad(x0, y0, z0, x1, y0, z0, x1, y0, z1, x0, y0, z1,  0, -1,  0); // -Y
}

// Appends a yaw-oriented box with right-handed basis (det = +1):
//   local +X -> right = (-cos yaw, 0, sin yaw)
//   local +Y -> up    = (0, 1, 0)
//   local -Z -> fwd   = (sin yaw, 0, cos yaw)  (so local +Z -> back = -fwd)
inline void append_obb_yaw(std::vector<Vertex>& out,
                           float cx, float cy, float cz,
                           float hx, float hy, float hz,
                           float yaw_rad,
                           float r, float g, float b, float mat_id) {
    float sy = 0.0f, cyw = 1.0f;
    gridfall::detmath::sincos(yaw_rad, sy, cyw);
    const float rx = -cyw, rz = sy;
    const float bx = -sy,  bz = -cyw;
    auto xform_p = [&](float lx, float ly, float lz, float& wx, float& wy, float& wz) {
        wx = cx + rx * lx + bx * lz;
        wy = cy + ly;
        wz = cz + rz * lx + bz * lz;
    };
    auto xform_n = [&](float nx, float ny, float nz, float& wnx, float& wny, float& wnz) {
        wnx = rx * nx + bx * nz;
        wny = ny;
        wnz = rz * nx + bz * nz;
    };
    auto quad = [&](float ax, float ay, float az,
                    float px, float py, float pz,
                    float qx, float qy, float qz,
                    float dx, float dy, float dz,
                    float nx, float ny, float nz) {
        float wnx, wny, wnz;
        xform_n(nx, ny, nz, wnx, wny, wnz);
        float vx[4], vy[4], vz[4];
        xform_p(ax, ay, az, vx[0], vy[0], vz[0]);
        xform_p(px, py, pz, vx[1], vy[1], vz[1]);
        xform_p(qx, qy, qz, vx[2], vy[2], vz[2]);
        xform_p(dx, dy, dz, vx[3], vy[3], vz[3]);
        const int idx[6] = {0, 1, 2, 0, 2, 3};
        for (int k : idx) out.push_back({vx[k], vy[k], vz[k], wnx, wny, wnz, r, g, b, mat_id});
    };
    quad(-hx, -hy,  hz,  hx, -hy,  hz,  hx,  hy,  hz, -hx,  hy,  hz,  0,  0,  1);
    quad( hx, -hy, -hz, -hx, -hy, -hz, -hx,  hy, -hz,  hx,  hy, -hz,  0,  0, -1);
    quad( hx, -hy,  hz,  hx, -hy, -hz,  hx,  hy, -hz,  hx,  hy,  hz,  1,  0,  0);
    quad(-hx, -hy, -hz, -hx, -hy,  hz, -hx,  hy,  hz, -hx,  hy, -hz, -1,  0,  0);
    quad(-hx,  hy,  hz,  hx,  hy,  hz,  hx,  hy, -hz, -hx,  hy, -hz,  0,  1,  0);
    quad(-hx, -hy, -hz,  hx, -hy, -hz,  hx, -hy,  hz, -hx, -hy,  hz,  0, -1,  0);
}

inline void append_hud_quad(std::vector<Vertex>& out,
                            float x0, float y0, float x1, float y1,
                            float z, float r, float g, float b) {
    // Vulkan NDC: x left->right [-1,1], y top->bottom [-1,1].
    // Winding: bottom-left -> bottom-right -> top-right = visually CCW.
    out.push_back({x0, y1, z, 0, 0, 1, r, g, b, 6.0f});
    out.push_back({x1, y1, z, 0, 0, 1, r, g, b, 6.0f});
    out.push_back({x1, y0, z, 0, 0, 1, r, g, b, 6.0f});
    out.push_back({x0, y1, z, 0, 0, 1, r, g, b, 6.0f});
    out.push_back({x1, y0, z, 0, 0, 1, r, g, b, 6.0f});
    out.push_back({x0, y0, z, 0, 0, 1, r, g, b, 6.0f});
}

inline void color_for_material(world::Material mat, uint8_t flags,
                               float& r, float& g, float& b, float& mat_id) noexcept {
    if (flags & world::flags::LightSource) {
        r = 1.00f; g = 0.84f; b = 0.56f;
        mat_id = 5.0f; // emissive lamp / neon
        return;
    }
    switch (mat) {
    case world::Material::Glass:    r = 0.24f; g = 0.42f; b = 0.52f; mat_id = 0.0f; break;
    case world::Material::Drywall:  r = 0.72f; g = 0.69f; b = 0.63f; mat_id = 1.0f; break;
    case world::Material::Concrete: r = 0.44f; g = 0.46f; b = 0.49f; mat_id = 2.0f; break;
    case world::Material::Steel:    r = 0.28f; g = 0.32f; b = 0.37f; mat_id = 3.0f; break;
    case world::Material::Bedrock:  r = 0.16f; g = 0.17f; b = 0.19f; mat_id = 4.0f; break;
    default:                        r = 0.50f; g = 0.50f; b = 0.50f; mat_id = 2.0f; break;
    }
    if (flags & world::flags::Destructible) {
        r = std::min(1.0f, r * 1.28f + 0.10f);
        g *= 0.78f;
        b *= 0.66f;
    } else if (flags & world::flags::Structural) {
        r *= 0.90f;
        g *= 0.94f;
        b = std::min(1.0f, b + 0.08f);
    }
}

class VkNativeRenderer {
public:
    static constexpr uint32_t kMaxFramesInFlight = 2;
    static constexpr uint32_t kMaxDynamicVerts   = 262144;
    static constexpr uint32_t kReservedOverlayVerts = 4096;

    bool init(VkInstance instance, VkSurfaceKHR surface,
              uint32_t width, uint32_t height,
              const std::string& vert_spv_path, const std::string& frag_spv_path) {
        instance_ = instance;
        surface_ = surface;
        width_ = std::max(1u, width);
        height_ = std::max(1u, height);

        if (!pick_physical_device()) return false;
        if (!create_device()) return false;
        if (!create_command_pool()) return false;
        if (!create_vertex_buffers()) return false;
        if (!create_sync_objects()) return false;
        if (!create_swapchain_and_depth()) return false;
        if (!create_render_pass()) return false;
        if (!create_pipeline(vert_spv_path, frag_spv_path)) return false;
        if (!create_framebuffers()) return false;
        return true;
    }

    const std::string& gpu_name() const noexcept { return gpu_name_; }

    void resize(uint32_t width, uint32_t height) {
        width_ = width;
        height_ = height;
        if (width == 0 || height == 0 || !device_) return;
        VkSurfaceCapabilitiesKHR sc{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &sc) == VK_SUCCESS) {
            if (sc.currentExtent.width == 0 || sc.currentExtent.height == 0) return;
        }
        vkDeviceWaitIdle(device_);
        destroy_swapchain_dependents();
        if (create_swapchain_and_depth()) {
            create_framebuffers();
        }
    }

    bool render_frame(const sim::Simulation& sim, const RenderFrameInput& in) {
        if (!device_ || width_ == 0 || height_ == 0) return true;
        if (!swapchain_ || extent_.width == 0 || extent_.height == 0) {
            resize(width_, height_);
            if (!swapchain_ || extent_.width == 0 || extent_.height == 0) return true;
        }

        vkWaitForFences(device_, 1, &in_flight_[frame_idx_], VK_TRUE, UINT64_MAX);

        uint32_t image_idx = 0;
        const VkResult acq = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX,
                                                   img_avail_[frame_idx_], VK_NULL_HANDLE, &image_idx);
        if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
            resize(width_, height_);
            return true;
        }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) return false;

        vkResetFences(device_, 1, &in_flight_[frame_idx_]);

        // 1. Build 3 layers into one contiguous staging vector
        scratch_verts_.clear();
        constexpr uint32_t kMaxWorldVerts = kMaxDynamicVerts - kReservedOverlayVerts;
        build_world_geometry(sim, in.elapsed_s, kMaxWorldVerts, scratch_verts_);
        const uint32_t world_count = std::min<uint32_t>(static_cast<uint32_t>(scratch_verts_.size()), kMaxWorldVerts);
        scratch_verts_.resize(world_count);

        if (!in.hide_viewmodels) {
            append_viewmodel_hand(in.left_hand,  in.eye, in.yaw_rad, in.pitch_rad, true,  scratch_verts_);
            append_viewmodel_hand(in.right_hand, in.eye, in.yaw_rad, in.pitch_rad, false, scratch_verts_);
        }
        const uint32_t vm_end = std::min<uint32_t>(static_cast<uint32_t>(scratch_verts_.size()), kMaxDynamicVerts - 1024);
        const uint32_t vm_count = (vm_end > world_count) ? (vm_end - world_count) : 0u;
        scratch_verts_.resize(world_count + vm_count);

        build_hud_overlay(sim, in, scratch_verts_);
        const uint32_t total_count = std::min<uint32_t>(static_cast<uint32_t>(scratch_verts_.size()), kMaxDynamicVerts);
        const uint32_t hud_count = (total_count > world_count + vm_count) ? (total_count - world_count - vm_count) : 0u;

        if (total_count > 0 && vb_mapped_[frame_idx_]) {
            std::memcpy(vb_mapped_[frame_idx_], scratch_verts_.data(), static_cast<size_t>(total_count) * sizeof(Vertex));
        }

        // 2. Camera matrices
        float sp = 0.0f, cp = 1.0f, sy = 0.0f, cy = 1.0f;
        gridfall::detmath::sincos(in.pitch_rad, sp, cp);
        gridfall::detmath::sincos(in.yaw_rad, sy, cy);
        const float center[3] = {in.eye[0] + sy * cp, in.eye[1] + sp, in.eye[2] + cy * cp};
        const float up[3]     = {0.0f, 1.0f, 0.0f};
        const float aspect = static_cast<float>(extent_.width) / static_cast<float>(std::max(1u, extent_.height));
        const Mat4 proj = Mat4::perspective_reverse_z(in.fov_deg * 0.0174532925f, aspect, 0.05f);
        const Mat4 view = Mat4::look_at(in.eye, center, up);
        const Mat4 vp   = Mat4::mul(proj, view);
        const Mat4 idm  = Mat4::identity();

        const bool out_unorm = !is_srgb_format(swap_format_);
        const float flash_peak = std::max(in.left_hand.flash_01, in.right_hand.flash_01);

        FramePushConstants pc{};
        std::memcpy(pc.view_proj, vp.m, sizeof(pc.view_proj));
        pc.sun_dir_intensity[0] = 0.42f;
        pc.sun_dir_intensity[1] = 0.82f;
        pc.sun_dir_intensity[2] = 0.39f;
        pc.sun_dir_intensity[3] = 1.18f;
        pc.camera_pos_time[0]   = in.eye[0];
        pc.camera_pos_time[1]   = in.eye[1];
        pc.camera_pos_time[2]   = in.eye[2];
        pc.camera_pos_time[3]   = in.elapsed_s;
        pc.venom_fx[0]          = in.venom_fx[0];
        pc.venom_fx[1]          = flash_peak;
        pc.venom_fx[2]          = in.venom_fx[2];
        pc.venom_fx[3]          = in.venom_fx[3];
        pc.render_flags[0]      = out_unorm ? 1.0f : 0.0f;
        pc.render_flags[1]      = 0.011f;
        pc.render_flags[2]      = in.damage_flash_01;
        pc.render_flags[3]      = 0.0f;

        // 3. Record command buffer
        VkCommandBuffer cmd = cmds_[frame_idx_];
        vkResetCommandBuffer(cmd, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(cmd, &bi);

        const float vb = in.venom_fx[3] * 0.65f;
        float sky_r = 0.22f * (1.0f - vb) + 0.04f * vb;
        float sky_g = 0.28f * (1.0f - vb) + 0.14f * vb;
        float sky_b = 0.36f * (1.0f - vb) + 0.10f * vb;
        if (out_unorm) {
            auto to_srgb = [](float c) { return std::pow(std::clamp(c, 0.0f, 1.0f), 1.0f / 2.2f); };
            sky_r = to_srgb(sky_r); sky_g = to_srgb(sky_g); sky_b = to_srgb(sky_b);
        }

        VkClearValue clears[2]{};
        clears[0].color = {{sky_r, sky_g, sky_b, 1.0f}};
        clears[1].depthStencil = {0.0f, 0}; // Reverse-Z clears to 0.0

        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass = render_pass_;
        rp.framebuffer = framebuffers_[image_idx];
        rp.renderArea = {{0, 0}, extent_};
        rp.clearValueCount = 2;
        rp.pClearValues = clears;

        vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp_state{0.0f, 0.0f, static_cast<float>(extent_.width), static_cast<float>(extent_.height), 0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, extent_};
        vkCmdSetViewport(cmd, 0, 1, &vp_state);
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        if (total_count > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vbufs_[frame_idx_], &off);

            VkClearAttachment clear_depth{};
            clear_depth.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            clear_depth.clearValue.depthStencil = {0.0f, 0};
            VkClearRect clear_rect{{{0, 0}, extent_}, 0, 1};

            // Layer 1: world
            if (world_count > 0) {
                vkCmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(pc), &pc);
                vkCmdDraw(cmd, world_count, 1, 0, 0);
            }
            // Layer 2: dual-wield viewmodels (depth cleared so weapons never clip into walls)
            if (vm_count > 0) {
                vkCmdClearAttachments(cmd, 1, &clear_depth, 1, &clear_rect);
                pc.render_flags[3] = 1.0f;
                vkCmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(pc), &pc);
                vkCmdDraw(cmd, vm_count, 1, world_count, 0);
            }
            // Layer 3: NDC crosshair & status bars
            if (hud_count > 0) {
                vkCmdClearAttachments(cmd, 1, &clear_depth, 1, &clear_rect);
                std::memcpy(pc.view_proj, idm.m, sizeof(pc.view_proj));
                pc.render_flags[3] = 1.0f;
                vkCmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(pc), &pc);
                vkCmdDraw(cmd, hud_count, 1, world_count + vm_count, 0);
            }
        }

        vkCmdEndRenderPass(cmd);
        vkEndCommandBuffer(cmd);

        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &img_avail_[frame_idx_];
        si.pWaitDstStageMask = &wait_stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &render_done_[image_idx];
        if (vkQueueSubmit(gfx_queue_, 1, &si, in_flight_[frame_idx_]) != VK_SUCCESS) return false;

        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &render_done_[image_idx];
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain_;
        pi.pImageIndices = &image_idx;
        const VkResult pres = vkQueuePresentKHR(gfx_queue_, &pi);
        if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
            resize(width_, height_);
        }

        frame_idx_ = (frame_idx_ + 1) % kMaxFramesInFlight;
        return true;
    }

    void shutdown() {
        if (!device_) return;
        vkDeviceWaitIdle(device_);
        destroy_swapchain_dependents();
        if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
        if (pipeline_layout_) vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr);
        if (render_pass_) vkDestroyRenderPass(device_, render_pass_, nullptr);
        for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            if (img_avail_[i]) vkDestroySemaphore(device_, img_avail_[i], nullptr);
            if (in_flight_[i]) vkDestroyFence(device_, in_flight_[i], nullptr);
            if (vb_mapped_[i]) { vkUnmapMemory(device_, vmem_[i]); vb_mapped_[i] = nullptr; }
            if (vbufs_[i]) vkDestroyBuffer(device_, vbufs_[i], nullptr);
            if (vmem_[i]) vkFreeMemory(device_, vmem_[i], nullptr);
        }
        if (cmd_pool_) vkDestroyCommandPool(device_, cmd_pool_, nullptr);
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }

private:
    static bool is_srgb_format(VkFormat f) noexcept {
        return f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8A8_SRGB ||
               f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
    }

    static const char* device_type_name(VkPhysicalDeviceType t) noexcept {
        switch (t) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return "discrete";
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return "virtual";
        case VK_PHYSICAL_DEVICE_TYPE_CPU:            return "cpu";
        default:                                     return "other";
        }
    }

    void build_world_geometry(const sim::Simulation& sim, float elapsed_s,
                              uint32_t max_verts, std::vector<Vertex>& out) const {
        const auto& geo = sim.geometry();
        const uint32_t n = geo.count();
        for (uint32_t i = 0; i < n && out.size() + 108 <= max_verts; ++i) {
            if (!geo.active(i)) continue;
            const auto mn = geo.box_min(i);
            const auto mx = geo.box_max(i);
            const uint8_t fl = geo.box_flags(i);
            const float eps = 0.0003f * static_cast<float>(i & 3u);
            float r = 0.5f, g = 0.5f, b = 0.5f, mat_id = 2.0f;
            color_for_material(geo.material(i), fl, r, g, b, mat_id);
            append_box(out, mn.x, mn.y, mn.z,
                       mx.x, mx.y + ((mx.y - mn.y) > 0.2f ? eps : 0.0f), mx.z,
                       r, g, b, mat_id);
            // Subtle hazard band on destructible structural columns/walls
            if ((fl & world::flags::Destructible) && (fl & world::flags::Structural) &&
                (mx.y - mn.y) > 1.5f) {
                const float by = mn.y + 1.1f;
                append_box(out, mn.x - 0.015f, by, mn.z - 0.015f,
                           mx.x + 0.015f, by + 0.14f, mx.z + 0.015f,
                           0.92f, 0.28f, 0.14f, 1.0f);
            }
        }

        // Articulated agents & corpses
        const auto& agents = sim.world().pool<ecs::AgentState>();
        const bool pulse = (static_cast<int>(elapsed_s * 6.0f) & 1) != 0;
        for (uint32_t i = 0; i < agents.count && out.size() + 360 <= max_verts; ++i) {
            const ecs::Entity e{agents.dense_entity[i], agents.dense_generation[i]};
            if (e == sim.player_entity()) continue;
            const auto* xf = sim.world().get<ecs::Transform>(e);
            const auto* hp = sim.world().get<ecs::Health>(e);
            if (!xf || !hp) continue;
            const float ax = xf->pos[0], ay = xf->pos[1], az = xf->pos[2];
            const auto* per = sim.world().get<ecs::Perception>(e);
            const float facing = per ? per->facing : 0.0f;

            if (hp->current <= 0.0f) {
                const auto* cp = sim.world().get<ecs::Corpse>(e);
                const float ch = (cp && cp->lowered) ? 0.11f : 0.16f;
                append_obb_yaw(out, ax, ay + ch, az, 0.28f, ch, 0.62f, facing,
                               0.16f, 0.15f, 0.16f, 1.0f);
                continue;
            }

            const auto* boss = sim.world().get<ecs::Boss>(e);
            if (boss && boss->camo != 0) continue; // optically camouflaged

            const bool is_atu   = agents.data[i].is_atu != 0;
            const bool is_delta = hp->team == 2;
            const bool radio_on = per && per->radio_timer_ticks > 0;
            const bool alerted  = per && (per->state == 0x04 || per->suspicion >= 0.9f);

            float tr = 0.20f, tg = 0.28f, tb = 0.44f; // Grid navy
            float vr = 0.95f, vg = 0.72f, vb = 0.22f; // visor amber
            float scale = 1.0f;
            if (is_delta) {
                tr = 0.20f; tg = 0.26f; tb = 0.17f;
                vr = 0.35f; vg = 1.00f; vb = 0.45f;
            } else if (is_atu) {
                tr = 0.16f; tg = 0.14f; tb = 0.16f;
                vr = 1.00f; vg = 0.18f; vb = 0.16f;
            }
            if (boss) {
                if (boss->kind == 2) { scale = 1.15f; tr = boss->stripped ? 0.45f : 0.56f; tg = boss->stripped ? 0.14f : 0.58f; tb = 0.62f; vr = 1.0f; vg = 0.60f; vb = 0.12f; }
                else if (boss->kind == 3) { tr = 0.26f; tg = 0.28f; tb = 0.22f; vr = 0.98f; vg = 0.82f; vb = 0.30f; }
                else { tr = 0.14f; tg = 0.16f; tb = 0.22f; vr = 0.25f; vg = 0.92f; vb = 1.00f; }
            }
            if (alerted) { vr = 1.00f; vg = 0.22f; vb = 0.16f; }
            if (radio_on && pulse) { vr = 1.00f; vg = 0.92f; vb = 0.20f; }

            // Legs, torso, head, facing visor, carried rifle
            append_obb_yaw(out, ax, ay + 0.44f * scale, az, 0.21f * scale, 0.44f * scale, 0.14f * scale, facing,
                           tr * 0.72f, tg * 0.72f, tb * 0.72f, 1.0f);
            append_obb_yaw(out, ax, ay + 1.15f * scale, az, 0.26f * scale, 0.32f * scale, 0.17f * scale, facing,
                           tr, tg, tb, 3.0f);
            append_obb_yaw(out, ax, ay + 1.62f * scale, az, 0.13f * scale, 0.14f * scale, 0.13f * scale, facing,
                           tr * 0.85f, tg * 0.85f, tb * 0.85f, 3.0f);
            float sy = 0.0f, cy = 1.0f;
            gridfall::detmath::sincos(facing, sy, cy);
            append_obb_yaw(out, ax + sy * 0.13f * scale, ay + 1.64f * scale, az + cy * 0.13f * scale,
                           0.10f * scale, 0.03f * scale, 0.025f * scale, facing,
                           vr, vg, vb, 5.0f);
            // Radio call beacon above head
            if (radio_on && pulse) {
                append_box(out, ax - 0.08f, ay + 2.02f * scale, az - 0.08f,
                           ax + 0.08f, ay + 2.18f * scale, az + 0.08f,
                           1.0f, 0.65f, 0.10f, 5.0f);
            }
            // Rifle held forward-right
            const float rx = -cy * 0.24f * scale + sy * 0.28f * scale;
            const float rz =  sy * 0.24f * scale + cy * 0.28f * scale;
            append_obb_yaw(out, ax + rx, ay + 1.18f * scale, az + rz,
                           0.035f, 0.045f, 0.36f * scale, facing, 0.12f, 0.13f, 0.15f, 3.0f);
        }

        // Vehicles (Interceptor, APC, Tank, Apache, Armored SUV)
        const auto& veh = sim.vehicles();
        const uint32_t mounted = sim.mounted_vehicle();
        for (uint32_t i = 0; i < vehicles::kMaxVehicles && out.size() + 360 <= max_verts; ++i) {
            if (!veh.active[i] || i == mounted) continue;
            const float vx = veh.pos[i].x, vy = veh.pos[i].y, vz = veh.pos[i].z;
            const float yaw = veh.yaw[i];
            const bool wrecked = veh.health[i] <= 0.0f;
            const auto vt = veh.type_at(i);
            float hx = 1.0f, hz = 2.1f, hh = 0.60f;
            float r = 0.16f, g = 0.20f, b = 0.28f;
            if (vt == vehicles::VehicleType::Apc)        { hx = 1.40f; hz = 3.10f; hh = 0.85f; r = 0.20f; g = 0.24f; b = 0.22f; }
            else if (vt == vehicles::VehicleType::Tank)  { hx = 1.70f; hz = 3.40f; hh = 0.72f; r = 0.24f; g = 0.26f; b = 0.20f; }
            else if (vt == vehicles::VehicleType::Apache){ hx = 0.85f; hz = 2.80f; hh = 0.62f; r = 0.14f; g = 0.16f; b = 0.18f; }
            else if (vt == vehicles::VehicleType::ArmoredSuv) { hx = 1.05f; hz = 2.50f; hh = 0.68f; r = 0.14f; g = 0.16f; b = 0.22f; }
            if (wrecked) { r = 0.14f; g = 0.12f; b = 0.11f; }

            append_obb_yaw(out, vx, vy + hh + 0.25f, vz, hx, hh, hz, yaw, r, g, b, 3.0f);
            // Cabin or turret
            if (vt == vehicles::VehicleType::Tank) {
                append_obb_yaw(out, vx, vy + 1.95f, vz, 1.05f, 0.36f, 1.35f, yaw, r * 1.15f, g * 1.15f, b * 1.15f, 3.0f);
                float sy = 0.0f, cy = 1.0f;
                gridfall::detmath::sincos(yaw, sy, cy);
                append_obb_yaw(out, vx + sy * 2.5f, vy + 1.98f, vz + cy * 2.5f, 0.10f, 0.10f, 2.0f, yaw, 0.18f, 0.20f, 0.18f, 3.0f);
            } else if (vt == vehicles::VehicleType::Apache) {
                append_obb_yaw(out, vx, vy + 1.75f, vz, 4.6f, 0.03f, 0.16f, yaw + veh.rotor[i], 0.18f, 0.19f, 0.20f, 3.0f);
                append_obb_yaw(out, vx, vy + 1.75f, vz, 0.16f, 0.03f, 4.6f, yaw + veh.rotor[i], 0.18f, 0.19f, 0.20f, 3.0f);
            } else {
                append_obb_yaw(out, vx, vy + hh * 2.0f + 0.50f, vz, hx * 0.82f, 0.34f, hz * 0.48f, yaw,
                               r * 0.85f, g * 0.90f, b * 1.0f, 0.0f);
            }
            // Headlights
            if (!wrecked && vt != vehicles::VehicleType::Apache) {
                float sy = 0.0f, cy = 1.0f;
                gridfall::detmath::sincos(yaw, sy, cy);
                append_obb_yaw(out, vx + sy * (hz + 0.02f), vy + 0.72f, vz + cy * (hz + 0.02f),
                               hx * 0.70f, 0.08f, 0.03f, yaw, 1.0f, 0.94f, 0.78f, 5.0f);
            }
        }

        // Winters Files intel pickups (bobbing golden dossiers)
        const auto& intel = sim.world().pool<ecs::IntelItem>();
        for (uint32_t i = 0; i < intel.count && out.size() + 72 <= max_verts; ++i) {
            if (intel.data[i].collected) continue;
            const ecs::Entity e{intel.dense_entity[i], intel.dense_generation[i]};
            const auto* xf = sim.world().get<ecs::Transform>(e);
            if (!xf) continue;
            const float bob = gridfall::detmath::sin(elapsed_s * 2.8f + static_cast<float>(i)) * 0.08f;
            append_obb_yaw(out, xf->pos[0], xf->pos[1] + 0.85f + bob, xf->pos[2],
                           0.22f, 0.03f, 0.28f, elapsed_s * 1.2f, 1.0f, 0.82f, 0.26f, 5.0f);
            append_box(out, xf->pos[0] - 0.025f, xf->pos[1] + 0.1f, xf->pos[2] - 0.025f,
                       xf->pos[0] + 0.025f, xf->pos[1] + 1.85f, xf->pos[2] + 0.025f,
                       0.95f, 0.76f, 0.22f, 5.0f);
        }

        // Live projectile tracers (stretched along horizontal flight yaw)
        const auto& proj = sim.projectiles();
        for (uint32_t i = 0; i < ballistics::kMaxProjectiles && out.size() + 36 <= max_verts; ++i) {
            if (!proj.active[i]) continue;
            const float px = proj.pos[i].x, py = proj.pos[i].y, pz = proj.pos[i].z;
            const float vx = proj.vel[i].x, vz = proj.vel[i].z;
            const float tyaw = (vx * vx + vz * vz > 1.0f) ? gridfall::detmath::atan2(vx, vz) : 0.0f;
            const bool player_round = (proj.faction[i] == 0);
            const float r = player_round ? 0.55f : 1.00f;
            const float g = player_round ? 0.92f : 0.42f;
            const float b = player_round ? 1.00f : 0.18f;
            append_obb_yaw(out, px, py, pz, 0.028f, 0.028f, 0.45f, tyaw, r, g, b, 5.0f);
        }
    }

    static void append_viewmodel_hand(const HandRenderState& hand,
                                      const float eye[3], float yaw_rad, float pitch_rad,
                                      bool is_left, std::vector<Vertex>& out) {
        if (hand.weapon == ballistics::WeaponId::None) return;

        std::array<viewmodel::RigVertex, viewmodel::kMaxViewmodelVerts> vm_v{};
        size_t vc = 0;
        const bool is_blade = (hand.weapon == ballistics::WeaponId::CqcBlade);
        const bool is_sidearm = (hand.weapon == ballistics::WeaponId::Suppressed9mm);
        const bool suppressed = (hand.weapon == ballistics::WeaponId::Suppressed9mm);

        if (is_blade) {
            // Sleek tactical blade in view space (-Z forward)
            viewmodel::append_rig_box(vm_v, vc, -0.014f, -0.022f, -0.04f,  0.014f, 0.022f,  0.08f, 0.14f, 0.14f, 0.16f, 2.0f);
            viewmodel::append_rig_box(vm_v, vc, -0.026f, -0.028f, -0.06f,  0.026f, 0.028f, -0.04f, 0.24f, 0.25f, 0.28f, 3.0f);
            viewmodel::append_rig_box(vm_v, vc, -0.006f, -0.014f, -0.26f,  0.006f, 0.018f, -0.06f, 0.72f, 0.76f, 0.80f, 3.0f);
            viewmodel::append_rig_box(vm_v, vc, -0.004f, -0.008f, -0.32f,  0.004f, 0.010f, -0.26f, 0.82f, 0.86f, 0.90f, 3.0f);
        } else {
            const auto kind = is_sidearm ? viewmodel::WeaponModelKind::Sidearm2039
                                         : viewmodel::WeaponModelKind::Carbine2039;
            vc = viewmodel::build_weapon_mesh(kind, suppressed, hand.pose, vm_v);
            if (hand.flash_01 > 0.05f && vc + 36 <= viewmodel::kMaxViewmodelVerts) {
                const float mz = is_sidearm ? (suppressed ? -0.34f : -0.20f) : (suppressed ? -0.72f : -0.56f);
                const float ms = (is_sidearm ? 0.055f : 0.095f) * hand.flash_01;
                viewmodel::append_rig_box(vm_v, vc, -ms, 0.012f - ms, mz - ms * 1.4f,
                                          ms, 0.012f + ms, mz + ms * 0.4f,
                                          1.0f, 0.84f, 0.36f, 4.0f);
            }
        }

        // Right-handed camera basis matching Mat4::look_at (det([right, up_v, -fwd]) = +1)
        float sp = 0.0f, cp = 1.0f, sy = 0.0f, cy = 1.0f;
        gridfall::detmath::sincos(pitch_rad, sp, cp);
        gridfall::detmath::sincos(yaw_rad, sy, cy);
        const float fwd[3]   = {sy * cp, sp, cy * cp};
        const float right[3] = {-cy, 0.0f, sy};
        const float up_v[3]  = {-sy * sp, cp, -cy * sp};

        // Local pose Euler angles (mirrored yaw/roll & off_x for left hand)
        const float side = is_left ? -1.0f : 1.0f;
        const float ox = side * std::fabs(hand.pose.off_x) + (is_left ? -0.01f : 0.01f);
        const float oy = hand.pose.off_y - (is_blade ? 0.03f : 0.0f);
        const float oz = hand.pose.off_z + (is_sidearm ? 0.02f : 0.0f);

        float sr = 0.0f, cr = 1.0f, sxp = 0.0f, cxp = 1.0f, syp = 0.0f, cyp = 1.0f;
        gridfall::detmath::sincos(hand.pose.roll_rad * side, sr, cr);
        gridfall::detmath::sincos(hand.pose.pitch_rad, sxp, cxp);
        gridfall::detmath::sincos(hand.pose.yaw_rad * side, syp, cyp);

        auto rot_local = [&](float x, float y, float z, float& rx, float& ry, float& rz) {
            const float x1 = x * cr - y * sr;
            const float y1 = x * sr + y * cr;
            const float z1 = z;
            const float x2 = x1;
            const float y2 = y1 * cxp - z1 * sxp;
            const float z2 = y1 * sxp + z1 * cxp;
            rx = x2 * cyp + z2 * syp;
            ry = y2;
            rz = -x2 * syp + z2 * cyp;
        };

        for (size_t i = 0; i < vc; ++i) {
            const auto& s = vm_v[i];
            float lx, ly, lz, lnx, lny, lnz;
            rot_local(s.px, s.py, s.pz, lx, ly, lz);
            rot_local(s.nx, s.ny, s.nz, lnx, lny, lnz);
            lx += ox; ly += oy; lz += oz;
            // Local -Z maps to +fwd (so +lz maps to -fwd)
            const float wx = eye[0] + right[0] * lx + up_v[0] * ly - fwd[0] * lz;
            const float wy = eye[1] + right[1] * lx + up_v[1] * ly - fwd[1] * lz;
            const float wz = eye[2] + right[2] * lx + up_v[2] * ly - fwd[2] * lz;
            const float wnx = right[0] * lnx + up_v[0] * lny - fwd[0] * lnz;
            const float wny = right[1] * lnx + up_v[1] * lny - fwd[1] * lnz;
            const float wnz = right[2] * lnx + up_v[2] * lny - fwd[2] * lnz;
            // Remap fp_viewmodel_rig's optic/flash mat_id 4.0 -> 5.0 (emissive)
            const float mid = (s.mat_id > 3.5f) ? 5.0f : s.mat_id;
            out.push_back({wx, wy, wz, wnx, wny, wnz, s.r, s.g, s.b, mid});
        }
    }

    void build_hud_overlay(const sim::Simulation& sim, const RenderFrameInput& in,
                           std::vector<Vertex>& out) const {
        const float w = static_cast<float>(std::max(1u, extent_.width));
        const float h = static_cast<float>(std::max(1u, extent_.height));
        const float px = 2.0f / w;
        const float py = 2.0f / h;

        // 1. Dynamic crosshair (hidden when dead or mouse unlocked)
        if (!in.show_paused_tint && sim.player_health() > 0.0f) {
            const float gap = 5.0f + in.crosshair_spread * 16.0f;
            const float len = 8.0f;
            const float cr = sim.venom_active() ? 0.25f : 0.94f;
            const float cg = sim.venom_active() ? 1.00f : 0.96f;
            const float cb = sim.venom_active() ? 0.58f : 0.98f;
            auto tick = [&](float x0, float y0, float x1, float y1) {
                append_hud_quad(out, (x0 - 1.0f) * px, (y0 - 1.0f) * py, (x1 + 1.0f) * px, (y1 + 1.0f) * py, 0.2f, 0.04f, 0.05f, 0.06f);
                append_hud_quad(out, x0 * px, y0 * py, x1 * px, y1 * py, 0.4f, cr, cg, cb);
            };
            tick(-(gap + len), -1.0f, -gap, 1.0f);
            tick(gap, -1.0f, gap + len, 1.0f);
            tick(-1.0f, -(gap + len), 1.0f, -gap);
            tick(-1.0f, gap, 1.0f, gap + len);
            if (sim.venom_active()) tick(-1.5f, -1.5f, 1.5f, 1.5f);
        }

        // 2. Bottom-left: HP & Venom bars (in NDC, y = +1 is bottom)
        const float bx0 = -1.0f + 26.0f * px;
        const float bw  = 220.0f * px;
        const float hp_max = std::max(1.0f, sim.player_health_max());
        const float hp_f   = std::clamp(sim.player_health() / hp_max, 0.0f, 1.0f);
        const float oc_f   = std::clamp(sim.player_overcharge() / 100.0f, 0.0f, 1.0f);
        const float vm_f   = std::clamp(sim.venom_meter(), 0.0f, 1.0f);

        auto bar = [&](float y_bot_px, float bar_h_px, float frac, float r, float g, float b) {
            const float y1 = 1.0f - y_bot_px * py;
            const float y0 = y1 - bar_h_px * py;
            append_hud_quad(out, bx0 - 2.0f * px, y0 - 2.0f * py, bx0 + bw + 2.0f * px, y1 + 2.0f * py, 0.2f, 0.05f, 0.06f, 0.08f);
            append_hud_quad(out, bx0, y0, bx0 + bw, y1, 0.3f, 0.14f, 0.16f, 0.19f);
            if (frac > 0.001f) {
                append_hud_quad(out, bx0, y0, bx0 + bw * frac, y1, 0.45f, r, g, b);
            }
        };
        const float hr = (hp_f > 0.5f) ? 0.92f : (hp_f > 0.25f ? 1.0f : 0.96f);
        const float hg = (hp_f > 0.5f) ? 0.95f : (hp_f > 0.25f ? 0.68f : 0.22f);
        const float hb = (hp_f > 0.5f) ? 0.96f : 0.18f;
        bar(44.0f, 12.0f, hp_f, hr, hg, hb);
        if (oc_f > 0.001f) {
            const float y1 = 1.0f - 44.0f * py;
            append_hud_quad(out, bx0, y1 - 3.0f * py, bx0 + bw * oc_f, y1, 0.55f, 0.30f, 0.90f, 1.0f);
        }
        const float vr = sim.venom_active() ? 0.22f : 0.16f;
        const float vg = sim.venom_active() ? 1.00f : 0.72f;
        const float vb = sim.venom_active() ? 0.50f : 0.42f;
        bar(24.0f, 8.0f, vm_f, vr, vg, vb);

        // 3. Top-right: 6 escalation pips
        const uint32_t tier = sim.heat_tier();
        for (uint32_t i = 0; i < 6; ++i) {
            const float x1 = 1.0f - (24.0f + static_cast<float>(5 - i) * 20.0f) * px;
            const float x0 = x1 - 14.0f * px;
            const float y0 = -1.0f + 22.0f * py;
            const float y1 = y0 + 10.0f * py;
            const bool lit = (i < tier);
            const float pr = lit ? (tier >= 5 ? 1.0f : 0.98f) : 0.18f;
            const float pg = lit ? (tier >= 5 ? 0.18f : 0.70f) : 0.20f;
            const float pb = lit ? 0.14f : 0.24f;
            append_hud_quad(out, x0 - px, y0 - py, x1 + px, y1 + py, 0.2f, 0.04f, 0.05f, 0.06f);
            append_hud_quad(out, x0, y0, x1, y1, 0.4f, pr, pg, pb);
        }

        // 4. Top-left: mission objective pips
        const auto& objs = sim.mission().objectives();
        const size_t omax = std::min<size_t>(objs.size(), 12);
        for (size_t i = 0; i < omax; ++i) {
            const float x0 = -1.0f + (26.0f + static_cast<float>(i) * 18.0f) * px;
            const float x1 = x0 + 12.0f * px;
            const float y0 = -1.0f + 22.0f * py;
            const float y1 = y0 + 10.0f * py;
            const auto st = objs[i].state;
            float or_ = 0.22f, og = 0.24f, ob = 0.28f;
            if (st == mission::ObjState::Done)   { or_ = 0.24f; og = 0.92f; ob = 0.52f; }
            if (st == mission::ObjState::Active) { or_ = 1.00f; og = 0.78f; ob = 0.24f; }
            append_hud_quad(out, x0 - px, y0 - py, x1 + px, y1 + py, 0.2f, 0.04f, 0.05f, 0.06f);
            append_hud_quad(out, x0, y0, x1, y1, 0.4f, or_, og, ob);
        }

        // 5. Center unlock indicator bar when mouse is released via Esc
        if (in.show_paused_tint) {
            append_hud_quad(out, -44.0f * px, -4.0f * py, 44.0f * px, 4.0f * py, 0.5f, 0.95f, 0.78f, 0.28f);
        }
    }

    static std::vector<char> read_binary(const std::string& path) {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return {};
        const auto sz = f.tellg();
        if (sz <= 0) return {};
        std::vector<char> buf(static_cast<size_t>(sz));
        f.seekg(0, std::ios::beg);
        f.read(buf.data(), sz);
        return buf;
    }

    uint32_t find_mem_type(uint32_t type_bits, VkMemoryPropertyFlags props) const {
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(phys_, &mp);
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
            if ((type_bits & (1u << i)) && ((mp.memoryTypes[i].propertyFlags & props) == props)) return i;
        }
        return UINT32_MAX;
    }

    bool pick_physical_device() {
        uint32_t cnt = 0;
        vkEnumeratePhysicalDevices(instance_, &cnt, nullptr);
        if (cnt == 0) {
            std::fprintf(stderr, "[vk] No Vulkan physical devices found.\n");
            return false;
        }
        std::vector<VkPhysicalDevice> devs(cnt);
        vkEnumeratePhysicalDevices(instance_, &cnt, devs.data());

        int best_score = -1;
        VkPhysicalDevice best_pd = VK_NULL_HANDLE;
        uint32_t best_qf = 0;
        VkPhysicalDeviceProperties best_props{};

        for (VkPhysicalDevice pd : devs) {
            uint32_t qcnt = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcnt, nullptr);
            std::vector<VkQueueFamilyProperties> qs(qcnt);
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcnt, qs.data());
            int chosen_q = -1;
            for (uint32_t qi = 0; qi < qcnt; ++qi) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(pd, qi, surface_, &present);
                if ((qs[qi].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                    chosen_q = static_cast<int>(qi);
                    break;
                }
            }
            if (chosen_q < 0) continue;

            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(pd, &props);
            int score = 1;
            if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)        score = 1000;
            else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 200;
            else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU)    score = 50;
            else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)            score = 10;

            std::fprintf(stdout, "[vk] Candidate GPU: %s (%s, Vulkan %u.%u.%u, score=%d)\n",
                         props.deviceName, device_type_name(props.deviceType),
                         VK_API_VERSION_MAJOR(props.apiVersion),
                         VK_API_VERSION_MINOR(props.apiVersion),
                         VK_API_VERSION_PATCH(props.apiVersion), score);
            if (score > best_score) {
                best_score = score;
                best_pd = pd;
                best_qf = static_cast<uint32_t>(chosen_q);
                best_props = props;
            }
        }
        if (best_pd == VK_NULL_HANDLE) return false;
        phys_ = best_pd;
        gfx_family_ = best_qf;
        gpu_name_ = best_props.deviceName;
        std::fprintf(stdout, "[vk] Selected GPU:  %s (%s)\n",
                     gpu_name_.c_str(), device_type_name(best_props.deviceType));
        std::fflush(stdout);
        return true;
    }

    bool create_device() {
        const float prio = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = gfx_family_;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;
        const char* exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = exts;
        if (vkCreateDevice(phys_, &dci, nullptr, &device_) != VK_SUCCESS) return false;
        vkGetDeviceQueue(device_, gfx_family_, 0, &gfx_queue_);
        return true;
    }

    bool create_command_pool() {
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = gfx_family_;
        if (vkCreateCommandPool(device_, &pci, nullptr, &cmd_pool_) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = cmd_pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = kMaxFramesInFlight;
        return vkAllocateCommandBuffers(device_, &ai, cmds_.data()) == VK_SUCCESS;
    }

    bool create_vertex_buffers() {
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(kMaxDynamicVerts) * sizeof(Vertex);
        for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bci.size = bytes;
            bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
            bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (vkCreateBuffer(device_, &bci, nullptr, &vbufs_[i]) != VK_SUCCESS) return false;
            VkMemoryRequirements mr{};
            vkGetBufferMemoryRequirements(device_, vbufs_[i], &mr);
            const uint32_t mt = find_mem_type(mr.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if (mt == UINT32_MAX) return false;
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.allocationSize = mr.size;
            mai.memoryTypeIndex = mt;
            if (vkAllocateMemory(device_, &mai, nullptr, &vmem_[i]) != VK_SUCCESS) return false;
            vkBindBufferMemory(device_, vbufs_[i], vmem_[i], 0);
            vkMapMemory(device_, vmem_[i], 0, bytes, 0, &vb_mapped_[i]);
        }
        scratch_verts_.reserve(65536);
        return true;
    }

    bool create_sync_objects() {
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            if (vkCreateSemaphore(device_, &sci, nullptr, &img_avail_[i]) != VK_SUCCESS) return false;
            if (vkCreateFence(device_, &fci, nullptr, &in_flight_[i]) != VK_SUCCESS) return false;
        }
        return true;
    }

    bool create_swapchain_and_depth() {
        VkSurfaceCapabilitiesKHR sc{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &sc) != VK_SUCCESS) return false;
        extent_ = (sc.currentExtent.width != UINT32_MAX)
                ? sc.currentExtent
                : VkExtent2D{std::clamp(width_, sc.minImageExtent.width, sc.maxImageExtent.width),
                             std::clamp(height_, sc.minImageExtent.height, sc.maxImageExtent.height)};
        if (extent_.width == 0 || extent_.height == 0) return false;

        uint32_t fcnt = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fcnt, nullptr);
        if (fcnt == 0) return false;
        std::vector<VkSurfaceFormatKHR> fmts(fcnt);
        vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fcnt, fmts.data());
        swap_format_ = fmts[0].format;
        VkColorSpaceKHR cs = fmts[0].colorSpace;
        for (const auto& f : fmts) {
            if (f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) {
                swap_format_ = f.format;
                cs = f.colorSpace;
                break;
            }
        }

        uint32_t img_count = sc.minImageCount + 1;
        if (sc.maxImageCount > 0 && img_count > sc.maxImageCount) img_count = sc.maxImageCount;

        VkSwapchainCreateInfoKHR sw{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sw.surface = surface_;
        sw.minImageCount = img_count;
        sw.imageFormat = swap_format_;
        sw.imageColorSpace = cs;
        sw.imageExtent = extent_;
        sw.imageArrayLayers = 1;
        sw.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        sw.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sw.preTransform = sc.currentTransform;
        sw.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        sw.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sw.clipped = VK_TRUE;
        if (vkCreateSwapchainKHR(device_, &sw, nullptr, &swapchain_) != VK_SUCCESS) return false;

        vkGetSwapchainImagesKHR(device_, swapchain_, &img_count, nullptr);
        swap_images_.resize(img_count);
        vkGetSwapchainImagesKHR(device_, swapchain_, &img_count, swap_images_.data());
        swap_views_.resize(img_count);
        for (uint32_t i = 0; i < img_count; ++i) {
            VkImageViewCreateInfo iv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            iv.image = swap_images_[i];
            iv.viewType = VK_IMAGE_VIEW_TYPE_2D;
            iv.format = swap_format_;
            iv.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (vkCreateImageView(device_, &iv, nullptr, &swap_views_[i]) != VK_SUCCESS) return false;
        }

        VkSemaphoreCreateInfo rsci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        render_done_.assign(img_count, VK_NULL_HANDLE);
        for (uint32_t i = 0; i < img_count; ++i) {
            if (vkCreateSemaphore(device_, &rsci, nullptr, &render_done_[i]) != VK_SUCCESS) return false;
        }

        VkImageCreateInfo di{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        di.imageType = VK_IMAGE_TYPE_2D;
        di.format = VK_FORMAT_D32_SFLOAT;
        di.extent = {extent_.width, extent_.height, 1};
        di.mipLevels = 1;
        di.arrayLayers = 1;
        di.samples = VK_SAMPLE_COUNT_1_BIT;
        di.tiling = VK_IMAGE_TILING_OPTIMAL;
        di.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        if (vkCreateImage(device_, &di, nullptr, &depth_img_) != VK_SUCCESS) return false;
        VkMemoryRequirements mr{};
        vkGetImageMemoryRequirements(device_, depth_img_, &mr);
        const uint32_t mt = find_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mt == UINT32_MAX) return false;
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = mt;
        if (vkAllocateMemory(device_, &mai, nullptr, &depth_mem_) != VK_SUCCESS) return false;
        vkBindImageMemory(device_, depth_img_, depth_mem_, 0);
        VkImageViewCreateInfo dv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        dv.image = depth_img_;
        dv.viewType = VK_IMAGE_VIEW_TYPE_2D;
        dv.format = VK_FORMAT_D32_SFLOAT;
        dv.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device_, &dv, nullptr, &depth_view_) != VK_SUCCESS) return false;
        if (!logged_swap_) {
            logged_swap_ = true;
            std::fprintf(stdout, "[vk] Swapchain: %ux%u, images=%u, format=%d (sRGB=%s)\n",
                         extent_.width, extent_.height, img_count,
                         static_cast<int>(swap_format_), is_srgb_format(swap_format_) ? "yes" : "no");
            std::fflush(stdout);
        }
        return true;
    }

    bool create_render_pass() {
        VkAttachmentDescription atts[2]{};
        atts[0].format = swap_format_;
        atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        atts[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        atts[1].format = VK_FORMAT_D32_SFLOAT;
        atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference cref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference dref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &cref;
        sub.pDepthStencilAttachment = &dref;

        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = 2;
        rp.pAttachments = atts;
        rp.subpassCount = 1;
        rp.pSubpasses = &sub;
        rp.dependencyCount = 1;
        rp.pDependencies = &dep;
        return vkCreateRenderPass(device_, &rp, nullptr, &render_pass_) == VK_SUCCESS;
    }

    VkShaderModule make_shader(const std::vector<char>& code) const {
        if (code.empty()) return VK_NULL_HANDLE;
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize = code.size();
        sm.pCode = reinterpret_cast<const uint32_t*>(code.data());
        VkShaderModule m = VK_NULL_HANDLE;
        vkCreateShaderModule(device_, &sm, nullptr, &m);
        return m;
    }

    bool create_pipeline(const std::string& vert_path, const std::string& frag_path) {
        VkShaderModule vs = make_shader(read_binary(vert_path));
        VkShaderModule fs = make_shader(read_binary(frag_path));
        if (!vs || !fs) {
            std::fprintf(stderr, "[vk] Failed to load SPIR-V shaders: %s / %s\n", vert_path.c_str(), frag_path.c_str());
            if (vs) vkDestroyShaderModule(device_, vs, nullptr);
            if (fs) vkDestroyShaderModule(device_, fs, nullptr);
            return false;
        }

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr};

        VkVertexInputBindingDescription bind{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attrs[4] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(Vertex, px))},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(Vertex, nx))},
            {2, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(Vertex, r))},
            {3, 0, VK_FORMAT_R32_SFLOAT,       static_cast<uint32_t>(offsetof(Vertex, mat_id))},
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 4;
        vi.pVertexAttributeDescriptions = attrs;

        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = 1;
        vp.scissorCount = 1;

        VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        ds.dynamicStateCount = 2;
        ds.pDynamicStates = dyn_states;

        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_BACK_BIT;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        dss.depthTestEnable = VK_TRUE;
        dss.depthWriteEnable = VK_TRUE;
        dss.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        VkPipelineColorBlendAttachmentState cba{};
        cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &cba;

        VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FramePushConstants)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &pcr;
        if (vkCreatePipelineLayout(device_, &pl, nullptr, &pipeline_layout_) != VK_SUCCESS) {
            vkDestroyShaderModule(device_, vs, nullptr);
            vkDestroyShaderModule(device_, fs, nullptr);
            return false;
        }

        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pDepthStencilState = &dss;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &ds;
        gp.layout = pipeline_layout_;
        gp.renderPass = render_pass_;
        const VkResult ok = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp, nullptr, &pipeline_);
        vkDestroyShaderModule(device_, vs, nullptr);
        vkDestroyShaderModule(device_, fs, nullptr);
        return ok == VK_SUCCESS;
    }

    bool create_framebuffers() {
        framebuffers_.resize(swap_views_.size());
        for (size_t i = 0; i < swap_views_.size(); ++i) {
            VkImageView atts[2] = {swap_views_[i], depth_view_};
            VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fb.renderPass = render_pass_;
            fb.attachmentCount = 2;
            fb.pAttachments = atts;
            fb.width = extent_.width;
            fb.height = extent_.height;
            fb.layers = 1;
            if (vkCreateFramebuffer(device_, &fb, nullptr, &framebuffers_[i]) != VK_SUCCESS) return false;
        }
        return true;
    }

    void destroy_swapchain_dependents() {
        for (auto fb : framebuffers_) if (fb) vkDestroyFramebuffer(device_, fb, nullptr);
        framebuffers_.clear();
        if (depth_view_) { vkDestroyImageView(device_, depth_view_, nullptr); depth_view_ = VK_NULL_HANDLE; }
        if (depth_img_)  { vkDestroyImage(device_, depth_img_, nullptr); depth_img_ = VK_NULL_HANDLE; }
        if (depth_mem_)  { vkFreeMemory(device_, depth_mem_, nullptr); depth_mem_ = VK_NULL_HANDLE; }
        for (auto s : render_done_) if (s) vkDestroySemaphore(device_, s, nullptr);
        render_done_.clear();
        for (auto v : swap_views_) if (v) vkDestroyImageView(device_, v, nullptr);
        swap_views_.clear();
        if (swapchain_)  { vkDestroySwapchainKHR(device_, swapchain_, nullptr); swapchain_ = VK_NULL_HANDLE; }
    }

    VkInstance       instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR     surface_  = VK_NULL_HANDLE;
    VkPhysicalDevice phys_     = VK_NULL_HANDLE;
    VkDevice         device_   = VK_NULL_HANDLE;
    VkQueue          gfx_queue_ = VK_NULL_HANDLE;
    uint32_t         gfx_family_ = 0;
    uint32_t         width_ = 1280, height_ = 720;
    std::string      gpu_name_ = "unknown";
    bool             logged_swap_ = false;

    VkSwapchainKHR   swapchain_ = VK_NULL_HANDLE;
    VkFormat         swap_format_ = VK_FORMAT_B8G8R8A8_SRGB;
    VkExtent2D       extent_{1280, 720};
    std::vector<VkImage>       swap_images_;
    std::vector<VkImageView>   swap_views_;
    std::vector<VkFramebuffer> framebuffers_;
    VkImage          depth_img_ = VK_NULL_HANDLE;
    VkDeviceMemory   depth_mem_ = VK_NULL_HANDLE;
    VkImageView      depth_view_ = VK_NULL_HANDLE;

    VkRenderPass     render_pass_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline       pipeline_ = VK_NULL_HANDLE;

    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, kMaxFramesInFlight> cmds_{};
    std::array<VkSemaphore, kMaxFramesInFlight> img_avail_{};
    std::vector<VkSemaphore> render_done_;
    std::array<VkFence, kMaxFramesInFlight> in_flight_{};
    std::array<VkBuffer, kMaxFramesInFlight> vbufs_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> vmem_{};
    std::array<void*, kMaxFramesInFlight> vb_mapped_{};
    uint32_t frame_idx_ = 0;

    mutable std::vector<Vertex> scratch_verts_;
};

} // namespace gridfall::vk_native
