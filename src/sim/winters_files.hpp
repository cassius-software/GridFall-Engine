// ===========================================================================
//  sim/winters_files.hpp - "The Winters Files" campaign intel (WS-5)
//
//  Twelve redacted dossiers (content/data/winters_files.cfg) that Kira
//  recovers across the five missions. Each file is an IntelItem entity in the
//  mission that placed it; collecting it sets a bit in the campaign bitmask and
//  applies its unlock:
//
//    Weapon        breacher_12ga / grenade_40mm / structural_charge become
//                  available to a gated mission kit (equipped on the spot when
//                  the mission asked for it)
//    VenomCapacity +venom_capacity_hp on the Venom injection surge
//    EntryPoint    the mission box `entry_N` (a sealed service door, hatch or
//                  vent) is opened: a secret infiltration route
//
//  The table is pure data; the bitmask is campaign state carried mission to
//  mission (and written by the .gsav save in WS-7).
// ===========================================================================
#pragma once
#include "../core/save_fields.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/file_io.hpp"

namespace gridfall::intel {

inline constexpr uint32_t kFileCount = 12;

enum class Unlock : uint8_t { Lore = 0, Weapon = 1, VenomCapacity = 2, EntryPoint = 3 };

struct File {
    uint16_t    id = 0;                 // 1..12
    Unlock      unlock = Unlock::Lore;
    uint8_t     unlock_id = 0;
    uint8_t     mission = 0;
    std::string title;
    std::string body;
    GF_SAVE_FIELDS(id, unlock, unlock_id, mission, title, body)
};

class WintersFiles {
public:
    // Parses `key = value` lines; values are numbers or "quoted text".
    bool load(const char* path) {
        std::vector<uint8_t> buf;
        if (core::read_file_bytes(path, buf, std::size_t{1} << 20) != core::ReadStatus::Ok) return false;
        return parse(std::string(buf.begin(), buf.end()));
    }

    bool parse(const std::string& text) {
        files_.assign(kFileCount, File{});
        for (uint32_t i = 0; i < kFileCount; ++i) files_[i].id = static_cast<uint16_t>(i + 1);
        venom_capacity_hp_ = 25.0f;
        size_t pos = 0;
        bool ok = true;
        while (pos < text.size()) {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size();
            std::string line = text.substr(pos, eol - pos);
            pos = eol + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line[first] == '#') continue;
            const size_t eq = line.find('=');
            if (eq == std::string::npos) { ok = false; continue; }
            std::string key = trim(line.substr(0, eq));
            std::string val = trim(line.substr(eq + 1));
            if (!val.empty() && val.front() == '"') {
                const size_t close = val.rfind('"');
                if (close == 0) { ok = false; continue; }
                val = val.substr(1, close - 1);
            } else {
                const size_t hash = val.find('#');
                if (hash != std::string::npos) val = trim(val.substr(0, hash));
            }
            if (key == "venom_capacity_hp") { venom_capacity_hp_ = static_cast<float>(std::strtod(val.c_str(), nullptr)); continue; }
            if (key.rfind("file.", 0) != 0 || key.size() < 9) { ok = false; continue; }
            const int n = std::atoi(key.substr(5, 2).c_str());
            if (n < 1 || n > static_cast<int>(kFileCount)) { ok = false; continue; }
            File& f = files_[static_cast<uint32_t>(n - 1)];
            const std::string field = key.substr(8);
            if (field == "unlock_type") f.unlock = static_cast<Unlock>(std::atoi(val.c_str()) & 3);
            else if (field == "unlock_id") f.unlock_id = static_cast<uint8_t>(std::atoi(val.c_str()));
            else if (field == "mission") f.mission = static_cast<uint8_t>(std::atoi(val.c_str()));
            else if (field == "title") f.title = val;
            else if (field == "body") f.body = val;
            else ok = false;
        }
        loaded_ = ok;
        return ok;
    }

    [[nodiscard]] const File& file(uint32_t id) const noexcept {
        static const File kNone{};
        return (id >= 1 && id <= files_.size()) ? files_[id - 1] : kNone;
    }
    [[nodiscard]] float venom_capacity_hp() const noexcept { return venom_capacity_hp_; }
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] uint32_t count() const noexcept { return static_cast<uint32_t>(files_.size()); }

    // Is weapon `w` unlocked by the collected `mask`? Weapons no file names
    // (9 mm, carbine, blade) are always available.
    [[nodiscard]] bool weapon_unlocked(uint16_t mask, uint8_t w) const noexcept {
        bool gated = false;
        for (const File& f : files_) {
            if (f.unlock != Unlock::Weapon || f.unlock_id != w) continue;
            gated = true;
            if (mask & (1u << (f.id - 1))) return true;
        }
        return !gated;
    }
    [[nodiscard]] uint32_t venom_capacity_files(uint16_t mask) const noexcept {
        uint32_t n = 0;
        for (const File& f : files_) n += (f.unlock == Unlock::VenomCapacity && (mask & (1u << (f.id - 1)))) ? 1u : 0u;
        return n;
    }

private:
    static std::string trim(const std::string& s) {
        const size_t a = s.find_first_not_of(" \t");
        if (a == std::string::npos) return {};
        const size_t b = s.find_last_not_of(" \t");
        return s.substr(a, b - a + 1);
    }
    std::vector<File> files_;
    float venom_capacity_hp_ = 25.0f;
    bool loaded_ = false;
    GF_SAVE_FIELDS(files_, venom_capacity_hp_, loaded_)
};

} // namespace gridfall::intel
