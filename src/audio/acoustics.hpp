// ===========================================================================
//  audio/acoustics.hpp - deterministic acoustic raycasting + hitstop ducking
//                        (WS-6)
//
//  For every sound the simulation emits, this computes what Kira hears:
//
//    direct_gain             linear gain at her ears: source level x inverse
//                            distance x the transmission of every wall on the
//                            straight line, or - when a wall is in the way and
//                            an opening exists - the best diffracted path
//                            through an open portal
//    occluded_lowpass_hz     the low-pass the occluders impose (20 kHz = clear)
//    room_size_reverb_decay  RT60 (s) of the space the sound excites, from a
//                            six-ray shoebox probe and Sabine's formula with
//                            air absorption
//    lfe_sub_gain / lfe_hz   the 40-60 Hz sub-bass send: gunshots, explosions,
//                            structural collapses, executions and the Venom
//                            heartbeat; low frequencies lose a quarter of the
//                            decibels a wall takes from the mains
//
//  Geometry: the 2D DDA walks the GeometryWorld hash grid (4 m cells) along the
//  segment and slab-tests every candidate box in 3D, so the same occluder set
//  is found whatever the cell layout. Portals are boxes that can open - every
//  destructible, structural or SoundPortal box plus anything the mission
//  toggles - and a portal is open exactly when its box is inactive, so a
//  StructuralGraph `AcousticPortalOpen` event (a member destroyed) or an
//  opened entry door is heard through the moment it happens.
//
//  Hitstop ducking: a lethal CQC execution or a structural failure ducks the
//  ambient and music buses by -24 dB for 120 ms (on the master clock, not the
//  Venom-dilated one); the transient and its LFE land when the duck ends.
//
//  Maths: + - * / and sqrt only (no transcendental calls), so the output is
//  bit-identical on every compiler the detmath lock covers. Linear factors
//  below are 10^(-dB/20) and 10^(-dB/80), precomputed; a test re-derives them.
//  None of this feeds back into gameplay, so it is not part of state_hash().
// ===========================================================================
#pragma once
#include "../core/save_fields.hpp"

#include <array>
#include <cstdint>
#include <vector>
#include <algorithm>

#include "../world/geometry_world.hpp"

namespace gridfall::audio {

using math::Vec3;

enum class Sound : uint8_t {
    None = 0,
    Gunshot = 1,      // carbine / marksman rifle / autocannon: crack + body + sub
    Suppressed = 2,   // suppressed 9 mm: no crack, no real sub
    Shotgun = 3,      // breacher 12 ga
    Launcher = 4,     // 40 mm launch thump
    Explosion = 5,
    Collapse = 6,     // structural member failure (ducks)
    Execution = 7,    // environmental execution slam (ducks)
    Takedown = 8,     // ghost takedown: a body lowered
    Heartbeat = 9,    // Venom heartbeat pulse
    Snap = 10,        // supersonic round passing Kira's head
    Casing = 11,      // spent brass on the floor
    Radio = 12,       // a Grid radio call keying up
    Rotor = 13,       // rotorcraft blades
    Flashbang = 14,
    Count = 15
};

struct SoundSpec {
    float    level;        // linear source level at 1 m (12 ga blast = 1.0)
    float    lfe;          // sub-bass content 0..1
    float    lfe_hz;       // sub fundamental, inside 40..60 Hz
    uint8_t  ducks;        // hitstop: duck ambient/music before the transient
    uint32_t delay_sub;    // extra start delay in subticks (1/60,000 s)
};

// Indexed by Sound. Casings land ~0.35 s after the shot.
inline constexpr std::array<SoundSpec, static_cast<size_t>(Sound::Count)> kSounds{{
    {0.00f, 0.00f,  0.0f, 0, 0},      // None
    {0.85f, 0.80f, 50.0f, 0, 0},      // Gunshot
    {0.22f, 0.10f, 58.0f, 0, 0},      // Suppressed
    {1.00f, 0.90f, 46.0f, 0, 0},      // Shotgun
    {0.55f, 0.50f, 44.0f, 0, 0},      // Launcher
    {1.00f, 1.00f, 42.0f, 0, 0},      // Explosion
    {0.95f, 1.00f, 45.0f, 1, 0},      // Collapse
    {0.70f, 0.75f, 48.0f, 1, 0},      // Execution
    {0.08f, 0.00f,  0.0f, 0, 0},      // Takedown
    {0.60f, 0.90f, 55.0f, 0, 0},      // Heartbeat
    {0.50f, 0.00f,  0.0f, 0, 0},      // Snap
    {0.10f, 0.00f,  0.0f, 0, 21000},  // Casing
    {0.30f, 0.00f,  0.0f, 0, 0},      // Radio
    {0.90f, 0.35f, 40.0f, 0, 0},      // Rotor
    {1.00f, 0.60f, 52.0f, 0, 0},      // Flashbang
}};

[[nodiscard]] inline const SoundSpec& spec(Sound s) noexcept {
    const size_t i = static_cast<size_t>(s);
    return kSounds[i < kSounds.size() ? i : 0];
}

// Per-material acoustics. loss_db is the mid-band transmission loss of one
// wall; trans = 10^(-loss/20); trans_lf = 10^(-loss/80) (a wall takes a
// quarter of the decibels from the sub band); absorption is the Sabine
// coefficient of the surface (rough, with typical contents).
struct MaterialAcoustics {
    float loss_db;
    float trans;
    float trans_lf;
    float cutoff_hz;
    float absorption;
};

inline constexpr std::array<MaterialAcoustics, static_cast<size_t>(world::Material::Count)> kMaterials{{
    { 8.0f, 0.398107171f, 0.794328235f, 5000.0f, 0.10f},   // Glass
    {12.0f, 0.251188643f, 0.707945784f, 2000.0f, 0.12f},   // Drywall
    {30.0f, 0.031622777f, 0.421696503f,  500.0f, 0.10f},   // Concrete
    {26.0f, 0.050118723f, 0.473151259f,  700.0f, 0.08f},   // Steel
    {50.0f, 0.003162278f, 0.237137371f,  150.0f, 0.08f},   // Bedrock
}};

inline constexpr float kClearHz          = 20000.0f;
inline constexpr float kRefDistance      = 1.0f;      // m, inverse-distance reference
inline constexpr float kLfeRefDistance   = 2.0f;      // m, the sub band carries further
inline constexpr float kMultiWallCutoff  = 0.7f;      // each extra wall lowers the cutoff
inline constexpr float kDiffraction      = 0.707945784f;  // -3 dB for bending through a portal
inline constexpr float kPortalReach      = 30.0f;     // m beyond the direct distance
inline constexpr float kProbeOpenM       = 6.0f;      // a ray that escapes = an open face this far out
inline constexpr float kProbeMaxM        = 40.0f;
inline constexpr float kAirAbsorption    = 0.003f;    // m^-1 (Sabine 4mV term)
inline constexpr float kMinRt60          = 0.15f;
inline constexpr float kMaxRt60          = 6.0f;
inline constexpr uint32_t kMaxOccluders  = 32;

// Hitstop: -24 dB for 120 ms, then a 60 ms release back to unity.
inline constexpr float    kDuckDb         = -24.0f;
inline constexpr float    kDuckGain       = 0.063095734f;   // 10^(-24/20)
inline constexpr uint32_t kDuckHoldSub    = 7200;            // 120 ms of 1/60,000 s
inline constexpr uint32_t kDuckReleaseSub = 3600;            // 60 ms

struct Result {
    float    direct_gain = 0.0f;
    float    occluded_lowpass_hz = kClearHz;
    float    room_size_reverb_decay = kMinRt60;
    float    lfe_sub_gain = 0.0f;
    float    lfe_hz = 0.0f;
    float    distance = 0.0f;
    uint8_t  path = 0;          // 0 clear line, 1 through walls, 2 via an open portal
    uint8_t  walls = 0;         // occluders on the straight line
    uint32_t portal_box = world::kNoBox;
};

// One emitted sound with what Kira hears of it. delay_sub counts from the
// tick it was emitted (hitstop slams and casings start late).
struct Cue {
    uint64_t tick = 0;
    Sound    kind = Sound::None;
    Vec3     pos{};
    Result   r{};
    uint32_t delay_sub = 0;
};

struct Occlusion {
    uint32_t count = 0;
    float    trans = 1.0f;
    float    trans_lf = 1.0f;
    float    cutoff = kClearHz;
};

class Acoustics {
public:
    // Registers every box that can open. Call after the world is built.
    void build(const world::GeometryWorld& geo) {
        portals_.clear();
        constexpr uint8_t kOpenable = world::flags::Destructible | world::flags::Structural |
                                      world::flags::SoundPortal;
        for (uint32_t i = 0; i < geo.count(); ++i) {
            if ((geo.box_flags(i) & kOpenable) || !geo.active(i)) portals_.push_back(i);
        }
    }
    // Registers one more box that can open: an entry door the mission
    // unseals, a pane placed at run time, or the box of a StructuralGraph
    // AcousticPortalOpen event. Idempotent.
    void add_portal(uint32_t box) {
        if (box == world::kNoBox) return;
        if (std::find(portals_.begin(), portals_.end(), box) == portals_.end()) portals_.push_back(box);
    }
    [[nodiscard]] const std::vector<uint32_t>& portals() const noexcept { return portals_; }

    // Every active solid box on the segment a->b, combined in box-id order so
    // the result does not depend on traversal order.
    [[nodiscard]] static Occlusion occlusion(const world::GeometryWorld& geo, Vec3 a, Vec3 b,
                                             uint32_t ignore = world::kNoBox) noexcept {
        Occlusion o{};
        const Vec3 d = b - a;
        const float len = math::length(d);
        if (len < 1e-4f) return o;
        const Vec3 nd = d * (1.0f / len);
        const Vec3 inv_d{1.0f / (std::fabs(nd.x) < 1e-9f ? 1e-9f : nd.x),
                         1.0f / (std::fabs(nd.y) < 1e-9f ? 1e-9f : nd.y),
                         1.0f / (std::fabs(nd.z) < 1e-9f ? 1e-9f : nd.z), 0.0f};
        std::array<uint32_t, kMaxOccluders> ids{};
        uint32_t n = 0;
        auto test_cell = [&](int cx, int cz) {
            for (const uint32_t id : geo.cell_at(cx, cz)) {
                if (id == ignore || !geo.active(id) || !(geo.box_flags(id) & world::flags::Solid)) continue;
                bool seen = false;
                for (uint32_t k = 0; k < n; ++k) seen = seen || ids[k] == id;
                if (seen) continue;
                float te = 0.0f;
                int axis = 0;
                if (!geo.ray_box(id, a, inv_d, len, te, axis)) continue;
                if (n < kMaxOccluders) ids[n++] = id;
            }
        };
        // 2D DDA over the 4 m hash cells the segment crosses
        int cx = world::GeometryWorld::cell_x(a.x);
        int cz = world::GeometryWorld::cell_z(a.z);
        const int ex = world::GeometryWorld::cell_x(b.x);
        const int ez = world::GeometryWorld::cell_z(b.z);
        const int sx = nd.x >= 0.0f ? 1 : -1;
        const int sz = nd.z >= 0.0f ? 1 : -1;
        auto boundary = [](int c, int s) {
            const float base = world::kGridOrigin + static_cast<float>(c) * world::kGridCellSize;
            return s > 0 ? base + world::kGridCellSize : base;
        };
        float tx = std::fabs(nd.x) < 1e-9f ? 1e30f : (boundary(cx, sx) - a.x) / nd.x;
        float tz = std::fabs(nd.z) < 1e-9f ? 1e30f : (boundary(cz, sz) - a.z) / nd.z;
        const float dx = std::fabs(nd.x) < 1e-9f ? 1e30f : std::fabs(world::kGridCellSize / nd.x);
        const float dz = std::fabs(nd.z) < 1e-9f ? 1e30f : std::fabs(world::kGridCellSize / nd.z);
        for (int guard = 0; guard < 4 * world::kGridDim; ++guard) {
            test_cell(cx, cz);
            if (cx == ex && cz == ez) break;
            if (tx > len && tz > len) break;
            if (tx < tz) { cx += sx; tx += dx; }
            else         { cz += sz; tz += dz; }
        }
        std::sort(ids.begin(), ids.begin() + n);
        for (uint32_t k = 0; k < n; ++k) {
            const MaterialAcoustics& m = kMaterials[static_cast<size_t>(geo.material(ids[k]))];
            o.trans *= m.trans;
            o.trans_lf *= m.trans_lf;
            o.cutoff = (o.count == 0) ? m.cutoff_hz : std::min(o.cutoff, m.cutoff_hz) * kMultiWallCutoff;
            ++o.count;
        }
        return o;
    }

    // RT60 of the space around p: six axis rays give a shoebox, Sabine gives
    // 0.161 V / (sum(S_i a_i) + 4 m V). An escaping ray is an open face 6 m
    // out with absorption 1.
    [[nodiscard]] static float room_rt60(const world::GeometryWorld& geo, Vec3 p) noexcept {
        static constexpr float kDirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, -1, 0}};
        float dist[6], alpha[6];
        for (int i = 0; i < 6; ++i) {
            const world::Hit h = geo.raycast(p, {kDirs[i][0], kDirs[i][1], kDirs[i][2], 0.0f}, kProbeMaxM);
            if (h.hit) {
                dist[i] = std::max(0.05f, h.t);
                alpha[i] = kMaterials[h.material < kMaterials.size() ? h.material : 2].absorption;
            } else {
                dist[i] = kProbeOpenM;
                alpha[i] = 1.0f;
            }
        }
        const float lx = dist[0] + dist[1], lz = dist[2] + dist[3], ly = dist[4] + dist[5];
        const float v = lx * ly * lz;
        const float ax = ly * lz, az = ly * lx, ay = lx * lz;      // face areas
        const float a = ax * (alpha[0] + alpha[1]) + az * (alpha[2] + alpha[3]) + ay * (alpha[4] + alpha[5]) +
                        4.0f * kAirAbsorption * v;
        const float rt = a > 1e-6f ? 0.161f * v / a : kMaxRt60;
        return std::clamp(rt, kMinRt60, kMaxRt60);
    }

    // What a listener at `lis` hears of sound `s` emitted at `src`.
    [[nodiscard]] Result evaluate(const world::GeometryWorld& geo, Vec3 src, Vec3 lis, Sound s,
                                  float level_scale = 1.0f) const noexcept {
        const SoundSpec& sp = spec(s);
        Result r{};
        r.distance = math::distance(src, lis);
        r.room_size_reverb_decay = room_rt60(geo, src);
        r.lfe_hz = sp.lfe > 0.0f ? sp.lfe_hz : 0.0f;
        const float level = sp.level * level_scale;
        const float dist_gain = kRefDistance / std::max(kRefDistance, r.distance);
        const float dist_lf = kLfeRefDistance / std::max(kLfeRefDistance, r.distance);

        const Occlusion o = occlusion(geo, src, lis);
        r.walls = static_cast<uint8_t>(std::min<uint32_t>(o.count, 255u));
        r.direct_gain = level * dist_gain * o.trans;
        r.occluded_lowpass_hz = o.cutoff;
        r.lfe_sub_gain = sp.lfe * level_scale * dist_lf * o.trans_lf;
        r.path = o.count == 0 ? 0 : 1;

        if (o.count > 0) {
            // diffraction through the best open portal: the aperture point is
            // the point of the opening (inset from its edges) closest to the
            // midpoint of the line
            const Vec3 mid = (src + lis) * 0.5f;
            for (const uint32_t box : portals_) {
                if (geo.active(box)) continue;                 // closed
                const Vec3 mn = geo.box_min(box), mx = geo.box_max(box);
                // inset 0.3 m (or to the centre of a thin opening) so the
                // legs do not graze the jambs of the wall around it
                auto inset = [](float v, float lo, float hi) {
                    const float m = std::min(0.3f, 0.5f * (hi - lo));
                    return std::clamp(v, lo + m, hi - m);
                };
                const Vec3 ap{inset(mid.x, mn.x, mx.x), inset(mid.y, mn.y, mx.y), inset(mid.z, mn.z, mx.z), 0.0f};
                const float d1 = math::distance(src, ap), d2 = math::distance(ap, lis);
                const float path = d1 + d2;
                if (path > r.distance + kPortalReach || d1 < 1e-3f || d2 < 1e-3f) continue;
                const float best_possible = level * (kRefDistance / std::max(kRefDistance, path)) * kDiffraction;
                if (best_possible <= r.direct_gain) continue;
                if (occlusion(geo, src, ap).count != 0 || occlusion(geo, ap, lis).count != 0) continue;
                const Vec3 u1 = (ap - src) * (1.0f / d1), u2 = (lis - ap) * (1.0f / d2);
                const float bend = 0.5f + 0.5f * math::dot(u1, u2);       // 1 straight through, 0 doubled back
                const float g = best_possible * (0.5f + 0.5f * bend);
                if (g <= r.direct_gain) continue;
                r.direct_gain = g;
                r.occluded_lowpass_hz = kClearHz * (0.15f + 0.85f * bend);
                r.lfe_sub_gain = std::max(r.lfe_sub_gain,
                                          sp.lfe * level_scale * (kLfeRefDistance / std::max(kLfeRefDistance, path)));
                r.path = 2;
                r.portal_box = box;
            }
        }
        r.direct_gain = std::min(r.direct_gain, 1.0f);
        r.lfe_sub_gain = std::min(r.lfe_sub_gain, 1.0f);
        return r;
    }

private:
    std::vector<uint32_t> portals_;
    GF_SAVE_FIELDS(portals_)
};

// Supersonic crack geometry: the closest point of a round's line of flight to
// the listener's head. Returns true (and the point + miss distance) when the
// round passes ahead of the muzzle within [0.25, 2.5] m - closer than that is
// a hit, heard as one; further is just a distant shot.
[[nodiscard]] inline bool snap_point(Vec3 origin, Vec3 dir, Vec3 head, Vec3& point, float& miss) noexcept {
    const float len = math::length(dir);
    if (len < 1e-6f) return false;
    const Vec3 u = dir * (1.0f / len);
    const float t = math::dot(head - origin, u);
    if (t <= 1.0f) return false;
    point = origin + u * t;
    miss = math::distance(point, head);
    return miss >= 0.25f && miss <= 2.5f;
}
inline constexpr float kSpeedOfSound = 343.0f;   // m/s: only supersonic rounds crack

// Hitstop ducking of the ambient + music buses, on the master clock.
class Hitstop {
public:
    // Starts (or restarts) a duck at `now`; returns the delay in subticks
    // until the transient may slam.
    uint32_t trigger(uint64_t now_sub) noexcept {
        start_ = now_sub;
        active_ = true;
        ++count_;
        return kDuckHoldSub;
    }
    // Linear gain of the ducked buses at `now`.
    [[nodiscard]] float ambient_gain(uint64_t now_sub) const noexcept {
        if (!active_ || now_sub < start_) return 1.0f;
        const uint64_t e = now_sub - start_;
        if (e < kDuckHoldSub) return kDuckGain;
        if (e >= kDuckHoldSub + kDuckReleaseSub) return 1.0f;
        const float k = static_cast<float>(e - kDuckHoldSub) / static_cast<float>(kDuckReleaseSub);
        return kDuckGain + (1.0f - kDuckGain) * k;
    }
    [[nodiscard]] bool ducking(uint64_t now_sub) const noexcept {
        return active_ && now_sub >= start_ && now_sub - start_ < kDuckHoldSub;
    }
    [[nodiscard]] uint32_t count() const noexcept { return count_; }
    [[nodiscard]] uint64_t start() const noexcept { return start_; }

private:
    uint64_t start_ = 0;
    bool     active_ = false;
    uint32_t count_ = 0;
};

} // namespace gridfall::audio
