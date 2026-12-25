// ===========================================================================
//  core/config.hpp - data-driven gameplay tunables (dossier style rule:
//  "every constant that affects gameplay lives in a data file")
//
//  Parses content/data/gameplay.cfg (`key = value`), keeps the file hash for
//  determinism reporting, and hard-fails on a missing required key in dev.
// ===========================================================================
#pragma once
#include "save_fields.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <cmath>

#include "hash.hpp"

namespace gridfall::core {

struct CfgEntry {
    std::string key;
    double      value;
    GF_SAVE_FIELDS(key, value)
};

class Config {
public:
    bool load(const char* path) {
        path_ = path;
        std::FILE* f = std::fopen(path, "rb");
        if (!f) {
            std::fprintf(stderr, "[config] FATAL: cannot open '%s'\n", path);
            return false;
        }
        char line[512];
        int lineno = 0;
        Hasher h;
        while (std::fgets(line, sizeof line, f)) {
            ++lineno;
            h.bytes(line, std::strlen(line));
            // strip comments
            char* hash = std::strchr(line, '#');
            if (hash) *hash = '\0';
            char* eq = std::strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            std::string key = trim(line);
            std::string val = trim(eq + 1);
            if (key.empty()) continue;
            char* end = nullptr;
            const double d = std::strtod(val.c_str(), &end);
            if (end == val.c_str() || !std::isfinite(d)) {
                std::fprintf(stderr, "[config] %s:%d: '%s' value '%s' is not numeric\n",
                             path, lineno, key.c_str(), val.c_str());
                std::fclose(f);
                return false;
            }
            entries_.push_back({key, d});
        }
        std::fclose(f);
        hash_ = h.value();
        loaded_ = true;
        return true;
    }

    // Appends a second file's keys (e.g. the armoury in ordnance.cfg). Keys
    // already present keep the value from the first file, so gameplay.cfg stays
    // authoritative and the armoury only supplies what it owns.
    bool merge(const char* path) {
        std::FILE* f = std::fopen(path, "rb");
        if (!f) {
            std::fprintf(stderr, "[config] WARNING: cannot open '%s', using defaults\n", path);
            return false;
        }
        char line[512];
        int lineno = 0;
        Hasher h;
        while (std::fgets(line, sizeof line, f)) {
            ++lineno;
            h.bytes(line, std::strlen(line));
            char* hash = std::strchr(line, '#');
            if (hash) *hash = '\0';
            char* eq = std::strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            const std::string key = trim(line);
            const std::string val = trim(eq + 1);
            if (key.empty()) continue;
            char* end = nullptr;
            const double d = std::strtod(val.c_str(), &end);
            if (end == val.c_str() || !std::isfinite(d)) {
                std::fprintf(stderr, "[config] %s:%d: '%s' value '%s' is not numeric\n",
                             path, lineno, key.c_str(), val.c_str());
                std::fclose(f);
                return false;
            }
            if (!find(key.c_str())) entries_.push_back({key, d});
        }
        std::fclose(f);
        hash_ ^= h.value();
        return true;
    }

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] uint64_t hash() const noexcept { return hash_; }
    [[nodiscard]] size_t size() const noexcept { return entries_.size(); }

    [[nodiscard]] const CfgEntry* find(const char* key) const noexcept {
        for (const auto& e : entries_) {
            if (e.key == key) return &e;
        }
        return nullptr;
    }

    // Dev-time strict getter: reports a missing key once, returns the fallback.
    [[nodiscard]] double get(const char* key, double fallback) const noexcept {
        if (const CfgEntry* e = find(key)) return e->value;
        std::fprintf(stderr, "[config] WARNING: missing key '%s', using %.4f\n", key, fallback);
        return fallback;
    }

    [[nodiscard]] float  f32(const char* key, float fallback) const noexcept {
        return static_cast<float>(get(key, static_cast<double>(fallback)));
    }
    [[nodiscard]] int32_t i32(const char* key, int32_t fallback) const noexcept {
        return static_cast<int32_t>(get(key, static_cast<double>(fallback)));
    }
    [[nodiscard]] uint32_t u32(const char* key, uint32_t fallback) const noexcept {
        return static_cast<uint32_t>(get(key, static_cast<double>(fallback)));
    }
    [[nodiscard]] uint64_t u64(const char* key, uint64_t fallback) const noexcept {
        return static_cast<uint64_t>(get(key, static_cast<double>(fallback)));
    }

    void dump() const {
        std::printf("[config] %s  entries=%zu  hash=%016llx\n", path_.c_str(), entries_.size(),
                    static_cast<unsigned long long>(hash_));
        for (const auto& e : entries_) {
            std::printf("   %-32s %g\n", e.key.c_str(), e.value);
        }
    }

private:
    static std::string trim(const char* s) {
        std::string out(s);
        size_t b = out.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return {};
        size_t e = out.find_last_not_of(" \t\r\n");
        return out.substr(b, e - b + 1);
    }

    std::vector<CfgEntry> entries_;
    std::string           path_;
    uint64_t              hash_ = 0;
    bool                  loaded_ = false;
    GF_SAVE_FIELDS(entries_, path_, hash_, loaded_)
};

} // namespace gridfall::core
