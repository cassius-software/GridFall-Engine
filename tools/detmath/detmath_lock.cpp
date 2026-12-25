// tools/detmath/detmath_lock.cpp - standalone build of the detmath hash lock.
//
// Gate 20 compiles this file with every compiler / flag set it can find and
// requires each binary to print the hash pinned in content/golden/detmath.hash.
//   detmath_lock            -> prints "detmath_lock <hash> <samples>"
//   detmath_lock --expect H -> exit 1 unless the hash equals H
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/detmath_lock.hpp"

int main(int argc, char** argv) {
    const gridfall::detmath::LockResult r = gridfall::detmath::lock_sweep();
    std::printf("detmath_lock %016llx %u\n", static_cast<unsigned long long>(r.hash), r.samples);
    if (argc >= 3 && std::strcmp(argv[1], "--expect") == 0) {
        const unsigned long long want = std::strtoull(argv[2], nullptr, 16);
        if (want != r.hash) {
            std::printf("MISMATCH: expected %016llx\n", want);
            return 1;
        }
    }
    return 0;
}
