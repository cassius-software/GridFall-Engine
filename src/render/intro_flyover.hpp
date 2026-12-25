#pragma once
// ---------------------------------------------------------------------------
//  Clean-Room, Zero-Allocation Intro Flyover Descriptor (3-Stage Cold Open)
// ---------------------------------------------------------------------------
//  1 unit = 1.0 metre. Stages:
//    1) Harsh-daylight city flyover over the Grid (Catmull-Rom / linear spline)
//    2) Fourth-wall character/situation pass synced to vo_intro_coldopen.wav
//    3) Seamless drop straight into Kira's first-person AR eye camera on the
//       "Action." timestamp. Skippable on any button; strictly NO third-person
//       camera is permitted once active gameplay begins.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <array>
#include <cstdint>

namespace gridfall::render {

enum class FlyoverStage : uint8_t {
    DaylightCityFlyover = 0, // Stage 1
    FourthWallPass      = 1, // Stage 2 (synced to content/audio/vo_intro_coldopen.wav)
    FirstPersonDrop     = 2, // Stage 3 ("Action." smash cut -> Kira AR eye camera)
    GameplayFirstPerson = 3, // Active gameplay: strictly first-person locked
};

struct FlyoverKeyframe {
    float time_s = 0.0f;
    float pos_x = 0.0f, pos_y = 0.0f, pos_z = 0.0f; // metres (1 unit = 1.0 m)
    float yaw_rad = 0.0f, pitch_rad = 0.0f;
    float fov_deg = 62.0f;
    FlyoverStage stage = FlyoverStage::DaylightCityFlyover;
};

struct FlyoverSample {
    float pos_x = 0.0f, pos_y = 0.0f, pos_z = 0.0f;
    float yaw_rad = 0.0f, pitch_rad = 0.0f;
    float fov_deg = 72.0f;
    FlyoverStage stage = FlyoverStage::GameplayFirstPerson;
    bool third_person_allowed = false; // ALWAYS false in GameplayFirstPerson
    bool finished = false;
};

class IntroFlyover {
public:
    static constexpr size_t kNumKeys = 4;
    static constexpr float kActionTimestampS = 14.0f; // "Action." smash-cut cue

    std::array<FlyoverKeyframe, kNumKeys> keys{{
        { 0.0f, -24.0f, 18.0f, -32.0f,  0.65f, -0.32f, 58.0f, FlyoverStage::DaylightCityFlyover},
        { 6.0f,  -8.0f,  9.5f, -14.0f,  0.42f, -0.18f, 60.0f, FlyoverStage::DaylightCityFlyover},
        {11.5f,  -2.2f,  2.1f,  -4.8f,  0.18f, -0.05f, 64.0f, FlyoverStage::FourthWallPass},
        {kActionTimestampS, 0.0f, 1.62f, 0.0f, 0.0f, 0.0f, 72.0f, FlyoverStage::FirstPersonDrop},
    }};

    float elapsed_s = 0.0f;
    bool  skipped   = false;

    void skip() noexcept {
        skipped = true;
        elapsed_s = kActionTimestampS;
    }

    [[nodiscard]] FlyoverSample evaluate(float dt_s, bool any_skip_button) noexcept {
        if (any_skip_button && elapsed_s < kActionTimestampS) skip();
        if (!skipped) elapsed_s += std::max(0.0f, dt_s);

        if (elapsed_s >= kActionTimestampS) {
            FlyoverSample done{};
            done.pos_y = 1.62f; // real-world eye height (m)
            done.fov_deg = 72.0f;
            done.stage = FlyoverStage::GameplayFirstPerson;
            done.third_person_allowed = false;
            done.finished = true;
            return done;
        }

        size_t i = 0;
        while (i + 1 < kNumKeys && elapsed_s > keys[i + 1].time_s) ++i;
        const auto& a = keys[i];
        const auto& b = keys[std::min(i + 1, kNumKeys - 1)];
        const float span = std::max(1e-4f, b.time_s - a.time_s);
        const float t = std::clamp((elapsed_s - a.time_s) / span, 0.0f, 1.0f);

        FlyoverSample out{};
        out.pos_x     = a.pos_x     + (b.pos_x     - a.pos_x)     * t;
        out.pos_y     = a.pos_y     + (b.pos_y     - a.pos_y)     * t;
        out.pos_z     = a.pos_z     + (b.pos_z     - a.pos_z)     * t;
        out.yaw_rad   = a.yaw_rad   + (b.yaw_rad   - a.yaw_rad)   * t;
        out.pitch_rad = a.pitch_rad + (b.pitch_rad - a.pitch_rad) * t;
        out.fov_deg   = a.fov_deg   + (b.fov_deg   - a.fov_deg)   * t;
        out.stage     = a.stage;
        out.third_person_allowed = false; // strictly locked off once gameplay begins
        out.finished  = false;
        return out;
    }
};

} // namespace gridfall::render
