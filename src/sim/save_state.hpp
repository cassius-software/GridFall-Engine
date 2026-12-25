#pragma once
// ---------------------------------------------------------------------------
//  .gsav - deterministic save / load of a whole Simulation (WS-7)
// ---------------------------------------------------------------------------
//  A save is the complete state of a run, not a replay: every member listed
//  by GF_SAVE_FIELDS (src/core/save_fields.hpp) on Simulation and on the
//  classes it owns, recursively - the ECS pools, collision world, navmesh,
//  structural graph, mission program and its progress, AI scratch, projectile
//  and vehicle pools, heat / escalation, Kira's Venom and recoil state, the
//  Winters Files table and campaign mask, the acoustics registry, the trace
//  so far and the in-memory stealth checkpoint (itself a Simulation, saved
//  recursively). Loading needs no content files: the save carries the config,
//  the mission bytecode and the geometry it was made with.
//
//  Contract (gate 26): save at tick T, load into a fresh Simulation, run both
//  to T + 300 with the same commands, and state_hash() is identical on every
//  tick. The loaded state must also hash to the value recorded in the header
//  before a single tick runs.
//
//  File layout (little-endian):
//    "GSAV" u16 version u16 flags u32 endian-tag u64 layout-fingerprint
//    u64 tick u64 state_hash u16 winters_mask u16 reserved u32 reserved
//    u64 raw_bytes u64 packed_bytes u64 payload_fnv   then the packed payload
//  The payload is the archive below, packed with a byte-run codec (the ECS
//  pools are fixed 4096-slot arrays and mostly empty).
//
//  Trivially copyable members are written as their bytes, so a save belongs
//  to one ABI: the layout fingerprint (sizes and field offsets of every saved
//  type) is checked on load and an incompatible build is refused by name.
//
//  No exceptions (-fno-exceptions): every failure is a false return plus a
//  message.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "../core/file_io.hpp"
#include "simulation.hpp"

namespace gridfall::save {

inline constexpr char     kMagic[4]  = {'G', 'S', 'A', 'V'};
inline constexpr uint16_t kVersion   = 1;
inline constexpr uint32_t kEndianTag = 0x01020304u;
inline constexpr size_t   kHeaderBytes = 4 + 2 + 2 + 4 + 8 + 8 + 8 + 2 + 2 + 4 + 8 + 8 + 8;

// ---- type traits ----------------------------------------------------------
template <class T> struct is_vector : std::false_type {};
template <class T, class Al> struct is_vector<std::vector<T, Al>> : std::true_type {};
template <class T> struct is_std_array : std::false_type {};
template <class T, size_t N> struct is_std_array<std::array<T, N>> : std::true_type {};
template <class T> inline constexpr bool always_false = false;

struct ProbeArchive {
    template <class S, class... F> void fields(S*, const char*, F&...) {}
};
template <class T, class = void> struct has_fields : std::false_type {};
template <class T>
struct has_fields<T, std::void_t<decltype(std::declval<T&>().gf_save(std::declval<ProbeArchive&>()))>>
    : std::true_type {};

// One generic visit for every archive. Order of the tests matters:
// ai::AiContext is trivially copyable but carries five pointers into the
// Simulation that are re-pointed every tick, so it gets its own rule.
template <class A, class T>
void io(A& a, T& v) {
    if constexpr (std::is_same_v<T, ai::AiContext>) a.ai_context(v);
    else if constexpr (has_fields<T>::value) { v.gf_save(a); }
    else if constexpr (std::is_same_v<T, std::shared_ptr<const sim::Simulation>>) a.checkpoint(v);
    else if constexpr (std::is_same_v<T, std::string>) a.string(v);
    else if constexpr (is_vector<T>::value) a.vector(v);
    else if constexpr (std::is_trivially_copyable_v<T>) a.raw(&v, sizeof(T));
    else if constexpr (is_std_array<T>::value || std::is_array_v<T>) { for (auto& e : v) io(a, e); }
    else static_assert(always_false<T>, "persistent type needs GF_SAVE_FIELDS (src/core/save_fields.hpp)");
}

// ---- writer -----------------------------------------------------------------
struct Writer {
    std::vector<uint8_t> out;

    void raw(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    }
    void u64(uint64_t v) { raw(&v, 8); }
    template <class S, class... F> void fields(S*, const char*, F&... f) { (io(*this, f), ...); }
    void string(std::string& s) { u64(s.size()); raw(s.data(), s.size()); }
    template <class T> void vector(std::vector<T>& v) {
        u64(v.size());
        if constexpr (std::is_trivially_copyable_v<T> && !has_fields<T>::value && !std::is_same_v<T, ai::AiContext>)
            raw(v.data(), v.size() * sizeof(T));
        else
            for (auto& e : v) io(*this, e);
    }
    void checkpoint(std::shared_ptr<const sim::Simulation>& p) {
        const uint8_t present = p ? 1 : 0;
        raw(&present, 1);
        if (p) io(*this, const_cast<sim::Simulation&>(*p));
    }
    void ai_context(ai::AiContext& c) {
        ai::AiContext t = c;      // the pointers are re-bound on load and every tick
        t.geo = nullptr; t.nav = nullptr; t.smoke = nullptr;
        t.global_steer_add = nullptr; t.global_steer_mul = nullptr;
        raw(&t, sizeof t);
    }
};

// ---- reader -----------------------------------------------------------------
struct Reader {
    const uint8_t* p = nullptr;
    size_t n = 0, at = 0;
    bool ok = true;
    std::string error;

    void fail(const char* why) {
        if (ok) { ok = false; error = why; }
    }
    void raw(void* dst, size_t len) {
        if (!ok || len > n - at) { fail("payload ends early"); std::memset(dst, 0, len); return; }
        std::memcpy(dst, p + at, len);
        at += len;
    }
    uint64_t u64() { uint64_t v = 0; raw(&v, 8); return v; }
    template <class S, class... F> void fields(S*, const char*, F&... f) { (io(*this, f), ...); }
    void string(std::string& s) {
        const uint64_t len = u64();
        if (!ok || len > n - at) { fail("string longer than the payload"); s.clear(); return; }
        s.assign(reinterpret_cast<const char*>(p + at), static_cast<size_t>(len));
        at += static_cast<size_t>(len);
    }
    template <class T> void vector(std::vector<T>& v) {
        const uint64_t count = u64();
        if (!ok || count > n - at) { fail("vector longer than the payload"); v.clear(); return; }
        if constexpr (std::is_trivially_copyable_v<T> && !has_fields<T>::value && !std::is_same_v<T, ai::AiContext>) {
            if (count * sizeof(T) > n - at) { fail("vector longer than the payload"); v.clear(); return; }
            v.resize(static_cast<size_t>(count));
            raw(v.data(), v.size() * sizeof(T));
        } else {
            v.clear();
            v.resize(static_cast<size_t>(count));
            for (auto& e : v) { io(*this, e); if (!ok) return; }
        }
    }
    void checkpoint(std::shared_ptr<const sim::Simulation>& out) {
        uint8_t present = 0;
        raw(&present, 1);
        if (!ok || present == 0) { out.reset(); return; }
        if (present != 1) { fail("bad checkpoint flag"); return; }
        auto snap = std::make_shared<sim::Simulation>();
        io(*this, *snap);
        snap->rebind_after_load();
        out = std::move(snap);
    }
    void ai_context(ai::AiContext& c) { raw(&c, sizeof c); }   // pointers come back null
};

// ---- layout pass: every byte saved or padding --------------------------------
//  Visits a default Simulation. For each class with GF_SAVE_FIELDS it sorts
//  the listed members by offset and requires that any byte not covered is
//  alignment padding: a gap before a member must be smaller than that
//  member's alignment, and the tail smaller than the class's alignment. A
//  member someone adds without listing it leaves a gap at least its own size
//  and fails, named by the member before it. It also folds every saved type's
//  size and member offsets into the layout fingerprint.
struct Layout {
    struct Range { size_t off, size, align; uint32_t idx; };
    std::vector<std::string> errors;
    std::vector<const void*> seen;
    core::Hasher fp{};
    uint32_t classes = 0, members = 0;

    template <class T> static const void* type_key() { static const char k = 0; return &k; }
    template <class T> bool first_time() {
        const void* k = type_key<T>();
        if (std::find(seen.begin(), seen.end(), k) != seen.end()) return false;
        seen.push_back(k);
        return true;
    }
    static std::string name_at(const char* names, uint32_t idx) {
        uint32_t i = 0;
        const char* s = names;
        while (*s && i < idx) { if (*s == ',') ++i; ++s; }
        while (*s == ' ' || *s == '\n') ++s;
        std::string out;
        while (*s && *s != ',') { if (*s != ' ' && *s != '\n') out.push_back(*s); ++s; }
        return out;
    }
    template <class S, class Fd>
    static void add(std::vector<Range>& r, const S* self, const Fd& f, uint32_t idx) {
        const auto off = static_cast<size_t>(reinterpret_cast<const char*>(&f) - reinterpret_cast<const char*>(self));
        r.push_back({off, sizeof(Fd), alignof(Fd), idx});
    }
    template <class S, class... F>
    void fields(S* self, const char* names, F&... f) {
        if (first_time<S>()) {
            std::vector<Range> r;
            uint32_t idx = 0;
            (add(r, self, f, idx++), ...);
            std::sort(r.begin(), r.end(), [](const Range& a, const Range& b) { return a.off < b.off; });
            fp.u64(sizeof(S)); fp.u64(alignof(S));
            size_t end = 0;
            const char* prev = "(start)";
            std::string prev_name = prev;
            for (const Range& x : r) {
                fp.u64(x.off); fp.u64(x.size);
                if (x.off < end) {
                    errors.push_back(std::to_string(sizeof(S)) + "-byte class: member '" + name_at(names, x.idx) +
                                     "' overlaps '" + prev_name + "' (listed twice?)");
                } else if (x.off - end >= x.align) {
                    errors.push_back("class with members {" + std::string(names).substr(0, 60) + "...}: " +
                                     std::to_string(x.off - end) + " bytes after '" + prev_name +
                                     "' are not saved (a member missing from GF_SAVE_FIELDS)");
                }
                end = std::max(end, x.off + x.size);
                prev_name = name_at(names, x.idx);
            }
            if (sizeof(S) - end >= alignof(S))
                errors.push_back("class with members {" + std::string(names).substr(0, 60) + "...}: " +
                                 std::to_string(sizeof(S) - end) + " bytes after its last listed member '" +
                                 prev_name + "' are not saved");
            ++classes;
            members += static_cast<uint32_t>(sizeof...(F));
        }
        (io(*this, f), ...);
    }
    void raw(const void*, size_t n) { fp.u64(n); }
    void string(std::string&) {}
    template <class T> void vector(std::vector<T>&) {
        if constexpr (!std::is_trivially_copyable_v<T> || has_fields<T>::value) {
            if (first_time<std::vector<T>>()) { T probe{}; io(*this, probe); }
        } else {
            fp.u64(sizeof(T));
        }
    }
    void checkpoint(std::shared_ptr<const sim::Simulation>&) {}
    void ai_context(ai::AiContext&) { fp.u64(sizeof(ai::AiContext)); }
};

struct LayoutReport {
    std::vector<std::string> errors;
    uint64_t fingerprint = 0;
    uint32_t classes = 0, members = 0;
};

inline LayoutReport check_layout() {
    auto probe = std::make_unique<sim::Simulation>();
    Layout l;
    io(l, *probe);
    LayoutReport r;
    r.errors = std::move(l.errors);
    r.fingerprint = l.fp.h;
    r.classes = l.classes;
    r.members = l.members;
    return r;
}

inline uint64_t layout_fingerprint() {
    static const uint64_t fp = check_layout().fingerprint;
    return fp;
}

// ---- byte-run codec ---------------------------------------------------------
//  token c < 0x80: c + 1 literal bytes follow; c >= 0x80: the next byte
//  repeated (c - 0x80) + 3 times (3..130).
inline std::vector<uint8_t> pack(const std::vector<uint8_t>& in) {
    std::vector<uint8_t> out;
    out.reserve(in.size() / 4 + 16);
    size_t i = 0, lit = 0;
    const size_t n = in.size();
    auto flush = [&](size_t upto) {
        while (lit < upto) {
            const size_t len = std::min<size_t>(128, upto - lit);
            out.push_back(static_cast<uint8_t>(len - 1));
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(lit),
                       in.begin() + static_cast<std::ptrdiff_t>(lit + len));
            lit += len;
        }
    };
    while (i < n) {
        size_t run = 1;
        while (i + run < n && run < 130 && in[i + run] == in[i]) ++run;
        if (run >= 3) {
            flush(i);
            out.push_back(static_cast<uint8_t>(0x80 + (run - 3)));
            out.push_back(in[i]);
            i += run;
            lit = i;
        } else {
            i += run;
        }
    }
    flush(n);
    return out;
}

inline bool unpack(const uint8_t* p, size_t n, size_t expect, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(expect);
    size_t i = 0;
    while (i < n) {
        const uint8_t c = p[i++];
        if (c < 0x80) {
            const size_t len = static_cast<size_t>(c) + 1;
            if (len > n - i || out.size() + len > expect) return false;
            out.insert(out.end(), p + i, p + i + len);
            i += len;
        } else {
            if (i >= n) return false;
            const size_t len = static_cast<size_t>(c - 0x80) + 3;
            if (out.size() + len > expect) return false;
            out.insert(out.end(), len, p[i++]);
        }
    }
    return out.size() == expect;
}

inline uint64_t fnv64(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 0x100000001b3ull; }
    return h;
}

// ---- public API -------------------------------------------------------------
struct Info {
    uint64_t tick = 0, state_hash = 0, layout = 0, raw_bytes = 0, packed_bytes = 0;
    uint16_t winters_mask = 0;
};

template <class T> inline void put(std::vector<uint8_t>& o, T v) {
    const auto* b = reinterpret_cast<const uint8_t*>(&v);
    o.insert(o.end(), b, b + sizeof(T));
}
template <class T> inline T get(const uint8_t* p, size_t& at) {
    T v;
    std::memcpy(&v, p + at, sizeof(T));
    at += sizeof(T);
    return v;
}

inline std::vector<uint8_t> serialize(const sim::Simulation& s, Info* info = nullptr) {
    Writer w;
    w.out.reserve(1u << 22);
    io(w, const_cast<sim::Simulation&>(s));
    const std::vector<uint8_t> packed = pack(w.out);

    Info i;
    i.tick = s.tick_count();
    i.state_hash = s.state_hash();
    i.layout = layout_fingerprint();
    i.raw_bytes = w.out.size();
    i.packed_bytes = packed.size();
    i.winters_mask = s.winters_files();

    std::vector<uint8_t> file(kHeaderBytes + packed.size());
    size_t off = 0;
    auto write_at = [&](const void* src, size_t n) {
        if (n > 0) std::memcpy(file.data() + off, src, n);
        off += n;
    };
    auto put_at = [&](auto v) { write_at(&v, sizeof(v)); };
    write_at(kMagic, 4);
    put_at(static_cast<uint16_t>(kVersion));
    put_at(static_cast<uint16_t>(0));
    put_at(static_cast<uint32_t>(kEndianTag));
    put_at(static_cast<uint64_t>(i.layout));
    put_at(static_cast<uint64_t>(i.tick));
    put_at(static_cast<uint64_t>(i.state_hash));
    put_at(static_cast<uint16_t>(i.winters_mask));
    put_at(static_cast<uint16_t>(0));
    put_at(static_cast<uint32_t>(0));
    put_at(static_cast<uint64_t>(i.raw_bytes));
    put_at(static_cast<uint64_t>(i.packed_bytes));
    put_at(static_cast<uint64_t>(fnv64(packed.data(), packed.size())));
    write_at(packed.data(), packed.size());
    if (info) *info = i;
    return file;
}

inline bool read_header(const uint8_t* data, size_t n, Info& i, uint64_t& payload_fnv, std::string* err) {
    auto bad = [&](const std::string& why) { if (err) *err = why; return false; };
    if (n < kHeaderBytes) return bad("not a .gsav file (too short)");
    if (std::memcmp(data, kMagic, 4) != 0) return bad("not a .gsav file (bad magic)");
    size_t at = 4;
    const auto version = get<uint16_t>(data, at);
    get<uint16_t>(data, at);
    const auto endian = get<uint32_t>(data, at);
    if (version != kVersion) return bad("unsupported .gsav version " + std::to_string(version));
    if (endian != kEndianTag) return bad(".gsav written on a machine of the other byte order");
    i.layout = get<uint64_t>(data, at);
    i.tick = get<uint64_t>(data, at);
    i.state_hash = get<uint64_t>(data, at);
    i.winters_mask = get<uint16_t>(data, at);
    get<uint16_t>(data, at);
    get<uint32_t>(data, at);
    i.raw_bytes = get<uint64_t>(data, at);
    i.packed_bytes = get<uint64_t>(data, at);
    payload_fnv = get<uint64_t>(data, at);
    if (i.packed_bytes != n - kHeaderBytes) return bad("truncated .gsav (payload size does not match)");
    if (i.raw_bytes > (1ull << 31)) return bad("corrupt .gsav header");
    return true;
}

// Loads into `out` (any Simulation; every saved member is overwritten).
inline bool deserialize(sim::Simulation& out, const uint8_t* data, size_t n, std::string* err, Info* info = nullptr) {
    Info i;
    uint64_t want_fnv = 0;
    if (!read_header(data, n, i, want_fnv, err)) return false;
    char hex[160];
    if (i.layout != layout_fingerprint()) {
        std::snprintf(hex, sizeof hex, "saved by an incompatible build (layout %016llx, this build %016llx)",
                      static_cast<unsigned long long>(i.layout), static_cast<unsigned long long>(layout_fingerprint()));
        if (err) *err = hex;
        return false;
    }
    const uint8_t* payload = data + kHeaderBytes;
    if (fnv64(payload, static_cast<size_t>(i.packed_bytes)) != want_fnv) {
        if (err) *err = "corrupt .gsav (payload checksum mismatch)";
        return false;
    }
    std::vector<uint8_t> raw;
    if (!unpack(payload, static_cast<size_t>(i.packed_bytes), static_cast<size_t>(i.raw_bytes), raw)) {
        if (err) *err = "corrupt .gsav (payload does not unpack)";
        return false;
    }
    Reader r;
    r.p = raw.data();
    r.n = raw.size();
    io(r, out);
    if (r.ok && r.at != r.n) r.fail("payload has trailing bytes");
    if (!r.ok) { if (err) *err = "corrupt .gsav (" + r.error + ")"; return false; }
    out.rebind_after_load();
    if (out.tick_count() != i.tick || out.state_hash() != i.state_hash || out.winters_files() != i.winters_mask) {
        std::snprintf(hex, sizeof hex, "loaded state hashes to %016llx at tick %llu, header says %016llx at tick %llu",
                      static_cast<unsigned long long>(out.state_hash()), static_cast<unsigned long long>(out.tick_count()),
                      static_cast<unsigned long long>(i.state_hash), static_cast<unsigned long long>(i.tick));
        if (err) *err = hex;
        return false;
    }
    if (info) *info = i;
    return true;
}

inline bool write_file(const sim::Simulation& s, const char* path, std::string* err, Info* info = nullptr) {
    const std::vector<uint8_t> bytes = serialize(s, info);
    std::FILE* f = std::fopen(path, "wb");
    if (!f) { if (err) *err = std::string("cannot write ") + path; return false; }
    const size_t wrote = std::fwrite(bytes.data(), 1, bytes.size(), f);
    const bool closed = std::fclose(f) == 0;
    if (wrote != bytes.size() || !closed) { if (err) *err = std::string("short write to ") + path; return false; }
    return true;
}

inline bool read_file(sim::Simulation& out, const char* path, std::string* err, Info* info = nullptr) {
    std::vector<uint8_t> bytes;
    if (core::read_file_bytes(path, bytes, std::size_t{1} << 30) != core::ReadStatus::Ok) {
        if (err) *err = std::string("cannot read ") + path;
        return false;
    }
    return deserialize(out, bytes.data(), bytes.size(), err, info);
}

} // namespace gridfall::save
