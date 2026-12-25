#pragma once
// ---------------------------------------------------------------------------
//  The developer console (`~`) - vision Area 6, WS-7
// ---------------------------------------------------------------------------
//  Parses one console line into a Command. Simulation::console() applies it
//  between ticks, so a console session is part of the input stream: the
//  runtime records each line with its tick in the command log (GCL1 v3) and
//  a replay applies it at the same tick. Every effect is deterministic.
//
//    god                      Kira takes no damage (toggle, or god on|off)
//    venom_inf                Venom meter never drains, no trigger floor
//    venom_trigger            inject Venom on the next tick whatever the meter
//    set_heat <0-6>           pin the wanted ladder (0 also stands the sector down)
//    set_ai <normal|detection|alert|evasion|searching>
//    spawn_veh <car|apc|heli|tank|suv>   6 m in front of Kira
//    demolish <radius>        fail every structural member and destructible
//                             surface within radius metres (default 8)
//    give_all                 every weapon unlocked, IFF clearance tier 2
//    noclip                   fly through geometry (toggle)
//    timescale <0.05-2.0>     override the world clock (1 restores it)
//    tip <x> <z>              an unverified tip that Kira is at (x, z): anecdotal
//                             evidence (trust 0.10) for the Grid's belief map
//    help                     list the commands
//
//  Heat has six tiers here (Julian's call: six tiers with the vision's units),
//  so set_heat takes 0-6 where the vision's text says 0-5.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gridfall::console {

enum class Op : uint8_t {
    None = 0, God, VenomInf, VenomTrigger, SetHeat, SetAi, SpawnVeh, Demolish, GiveAll, Noclip, Timescale, Help, Tip,
};

// A toggle's argument: flip, or force on / off.
inline constexpr int32_t kToggle = -1;

struct Command {
    Op       op = Op::None;
    int32_t  i = kToggle;   // tier, AI state bit, vehicle type, toggle state, timescale in 1/1000
    float    f = 0.0f;      // demolish radius; tip x
    float    g = 0.0f;      // tip z
};

inline const char* help_text() {
    return "god | venom_inf | venom_trigger | set_heat <0-6> | "
           "set_ai <normal|detection|alert|evasion|searching> | spawn_veh <car|apc|heli|tank|suv> | "
           "demolish <radius> | give_all | noclip | timescale <0.05-2.0> | tip <x> <z> | help";
}

namespace detail {
inline bool eq(const std::string& a, const char* b) {
    if (a.size() != std::strlen(b)) return false;
    for (size_t k = 0; k < a.size(); ++k) {
        char c = a[k];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != b[k]) return false;
    }
    return true;
}
inline bool number(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0';
}
} // namespace detail

// Returns false with a message for anything it does not understand; the
// simulation never sees a malformed command.
inline bool parse(const char* line, Command& out, std::string* err) {
    out = Command{};
    std::string word[3];
    int n = 0;
    for (const char* s = line ? line : ""; *s;) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
        if (!*s) break;
        if (n == 3) { if (err) *err = "too many arguments"; return false; }
        while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') word[n].push_back(*s++);
        ++n;
    }
    if (n == 0) { if (err) *err = "empty command"; return false; }
    const std::string& cmd = word[0];
    const std::string& arg = word[1];
    auto bad = [&](const char* why) { if (err) *err = cmd + ": " + why; return false; };
    auto toggle = [&](Op op) {
        out.op = op;
        if (n == 1) out.i = kToggle;
        else if (detail::eq(arg, "on") || arg == "1") out.i = 1;
        else if (detail::eq(arg, "off") || arg == "0") out.i = 0;
        else return bad("expects on or off");
        return n <= 2 ? true : bad("too many arguments");
    };
    auto no_args = [&](Op op) { out.op = op; return n == 1 ? true : bad("takes no arguments"); };
    double v = 0.0;

    if (detail::eq(cmd, "god")) return toggle(Op::God);
    if (detail::eq(cmd, "venom_inf")) return toggle(Op::VenomInf);
    if (detail::eq(cmd, "noclip")) return toggle(Op::Noclip);
    if (detail::eq(cmd, "venom_trigger")) return no_args(Op::VenomTrigger);
    if (detail::eq(cmd, "give_all")) return no_args(Op::GiveAll);
    if (detail::eq(cmd, "help")) return no_args(Op::Help);
    if (detail::eq(cmd, "set_heat")) {
        if (n != 2 || !detail::number(arg, v) || v != static_cast<double>(static_cast<int>(v)) || v < 0 || v > 6)
            return bad("expects a tier 0-6");
        out.op = Op::SetHeat;
        out.i = static_cast<int32_t>(v);
        return true;
    }
    if (detail::eq(cmd, "set_ai")) {
        static const char* names[5] = {"normal", "detection", "alert", "evasion", "searching"};
        if (n == 2)
            for (int k = 0; k < 5; ++k)
                if (detail::eq(arg, names[k])) { out.op = Op::SetAi; out.i = 1 << k; return true; }
        return bad("expects normal, detection, alert, evasion or searching");
    }
    if (detail::eq(cmd, "spawn_veh")) {
        // vehicles::VehicleType: Interceptor 0, Apc 1, Tank 2, Apache 3, ArmoredSuv 4
        static const char* names[5] = {"car", "apc", "tank", "heli", "suv"};
        if (n == 2)
            for (int k = 0; k < 5; ++k)
                if (detail::eq(arg, names[k])) { out.op = Op::SpawnVeh; out.i = k; return true; }
        return bad("expects car, apc, heli, tank or suv");
    }
    if (detail::eq(cmd, "demolish")) {
        out.op = Op::Demolish;
        out.f = 8.0f;
        if (n == 1) return true;
        if (n != 2 || !detail::number(arg, v) || !(v > 0.0) || v > 200.0) return bad("expects a radius in metres (0-200]");
        out.f = static_cast<float>(v);
        return true;
    }
    if (detail::eq(cmd, "tip")) {
        double z = 0.0;
        if (n != 3 || !detail::number(arg, v) || !detail::number(word[2], z) || !(v > -1.0e4 && v < 1.0e4) ||
            !(z > -1.0e4 && z < 1.0e4))
            return bad("expects x and z in metres");
        out.op = Op::Tip;
        out.f = static_cast<float>(v);
        out.g = static_cast<float>(z);
        return true;
    }
    if (detail::eq(cmd, "timescale")) {
        if (n != 2 || !detail::number(arg, v) || v < 0.05 - 1e-9 || v > 2.0 + 1e-9) return bad("expects 0.05-2.0");
        out.op = Op::Timescale;
        out.i = static_cast<int32_t>(v * 1000.0 + 0.5);    // the clock stays integer-rational
        return true;
    }
    if (err) *err = "unknown command '" + cmd + "' (try help)";
    return false;
}

} // namespace gridfall::console
