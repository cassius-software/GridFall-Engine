// ===========================================================================
//  core/hash.hpp - deterministic state hashing (FNV-1a 64 + avalanche)
//  Used by the replay/determinism gate (dossier 8.5) and the crash reporter.
//
//  Published algorithms, both in the public domain: FNV-1a (Fowler, Noll and
//  Vo; 64-bit offset basis and prime) and the 64-bit finaliser of MurmurHash3
//  (fmix64, Austin Appleby). Credited in docs/THIRD_PARTY.md.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <cstddef>
#include <type_traits>

namespace gridfall::core {

struct Hasher {
    uint64_t h = 0xcbf29ce484222325ull;

    inline void bytes(const void* data, size_t n) noexcept {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < n; ++i) {
            h ^= static_cast<uint64_t>(p[i]);
            h *= 0x100000001b3ull;
        }
    }

    template <class T>
    inline void pod(const T& v) noexcept {
        static_assert(std::is_trivially_copyable_v<T>, "state hash requires trivially copyable types");
        bytes(&v, sizeof(T));
    }

    inline void u32(uint32_t v) noexcept { bytes(&v, sizeof v); }
    inline void i32(int32_t v) noexcept  { bytes(&v, sizeof v); }
    inline void u64(uint64_t v) noexcept { bytes(&v, sizeof v); }
    inline void f32(float v) noexcept {
        uint32_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        bytes(&bits, sizeof bits);
    }

    // final avalanche (MurmurHash3's fmix64) so small inputs still diffusely change
    [[nodiscard]] inline uint64_t value() const noexcept {
        uint64_t x = h;
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdull;
        x ^= x >> 33;
        x *= 0xc4ceb9fe1a85ec53ull;
        x ^= x >> 33;
        return x;
    }
};

[[nodiscard]] inline uint64_t mix_u64(uint64_t a, uint64_t b) noexcept {
    Hasher h;
    h.u64(a);
    h.u64(b);
    return h.value();
}

} // namespace gridfall::core
