#!/usr/bin/env python3
"""fit_minimax.py - derives the gridfall::detmath polynomial coefficients.

Clean-room provenance: every coefficient in src/core/detmath.hpp comes out of
this script; no libm coefficients are copied. The cosine kernel's compensated
1 - z/2 is the published two-sum technique (Dekker 1971) that fdlibm's cos
kernel also uses, credited in docs/THIRD_PARTY.md. The method is the textbook
weighted Remez exchange algorithm, run in float64 with numpy, followed by a float32
rounding-aware polish (each coefficient is nudged by a few float32 ulps and the
nudge is kept only if the *float32* evaluation, emulated op-for-op in the exact
order detmath.hpp uses, gets a smaller worst-case error).

    python3 tools/detmath/fit_minimax.py            # print the C++ table
    python3 tools/detmath/fit_minimax.py --check    # fail if detmath.hpp drifted

Kernels (reduced arguments only; range reduction lives in detmath.hpp):
    sin(r) ~ r + r^3 * S(r^2)          r in [0, pi/4]     S has 3 terms
    cos(r) ~ 1 - r^2/2 + r^4 * C(r^2)  r in [0, pi/4]     C has 3 terms
    atan(t)~ t + t^3 * A(t^2)          t in [0, tan(pi/8)] A has 5 terms
The objective is the maximum *relative* error of the whole kernel.
"""
from __future__ import annotations

import argparse
import math
import os
import re
import sys

import numpy as np

F32 = np.float32


def remez(F, W, a, b, degree, iters=60, grid=40001):
    """Weighted minimax fit of a polynomial P(z) of `degree` to F on [a, b]:
    minimises max |W(z) * (P(z) - F(z))|. Returns float64 coefficients
    (lowest order first) and the levelled error."""
    n = degree + 2                                  # reference points
    k = np.arange(n)
    ref = (a + b) / 2 + (b - a) / 2 * np.cos(np.pi * (n - 1 - k) / (n - 1))
    zs = np.linspace(a, b, grid)
    Fz, Wz = F(zs), W(zs)
    E = 0.0
    for _ in range(iters):
        A = np.zeros((n, n))
        for i, z in enumerate(ref):
            A[i, :degree + 1] = [z ** j for j in range(degree + 1)]
            A[i, degree + 1] = (-1) ** i / W(np.array([z]))[0]
        sol = np.linalg.solve(A, F(ref))
        c, E = sol[:degree + 1], sol[degree + 1]
        err = Wz * (np.polyval(c[::-1], zs) - Fz)
        # local extrema (plus both end points)
        idx = [0]
        for i in range(1, grid - 1):
            if (err[i] - err[i - 1]) * (err[i + 1] - err[i]) <= 0:
                idx.append(i)
        idx.append(grid - 1)
        # keep the largest of each run of equal sign, then the n largest
        runs = []
        for i in idx:
            if runs and np.sign(err[i]) == np.sign(err[runs[-1]]):
                if abs(err[i]) > abs(err[runs[-1]]):
                    runs[-1] = i
            else:
                runs.append(i)
        while len(runs) > n:
            # drop the smaller end so alternation is preserved
            if abs(err[runs[0]]) < abs(err[runs[-1]]):
                runs.pop(0)
            else:
                runs.pop()
        if len(runs) < n:
            break
        new_ref = zs[runs]
        if np.allclose(new_ref, ref, rtol=0, atol=1e-15):
            break
        ref = new_ref
    return c, abs(E)


# ---------------------------------------------------------------------------
#  target functions in the reduced variable z = r^2, with series near 0
# ---------------------------------------------------------------------------
def F_sin(z):
    r = np.sqrt(z)
    out = np.empty_like(z)
    small = z < 1e-3
    zs = z[small]
    out[small] = -1 / 6 + zs / 120 - zs ** 2 / 5040 + zs ** 3 / 362880
    rb = r[~small]
    out[~small] = (np.sin(rb) - rb) / rb ** 3
    return out


def W_sin(z):
    r = np.sqrt(np.maximum(z, 1e-30))
    return r ** 3 / np.sin(r)


def F_cos(z):
    r = np.sqrt(z)
    out = np.empty_like(z)
    small = z < 1e-3
    zs = z[small]
    out[small] = 1 / 24 - zs / 720 + zs ** 2 / 40320 - zs ** 3 / 3628800
    rb = r[~small]
    out[~small] = (np.cos(rb) - 1 + rb ** 2 / 2) / rb ** 4
    return out


def W_cos(z):
    r = np.sqrt(np.maximum(z, 0))
    return z ** 2 / np.cos(r)


def F_atan(z):
    t = np.sqrt(z)
    out = np.empty_like(z)
    small = z < 1e-3
    zs = z[small]
    out[small] = -1 / 3 + zs / 5 - zs ** 2 / 7 + zs ** 3 / 9 - zs ** 4 / 11
    tb = t[~small]
    out[~small] = (np.arctan(tb) - tb) / tb ** 3
    return out


def W_atan(z):
    t = np.sqrt(np.maximum(z, 1e-30))
    return t ** 3 / np.arctan(t)


# ---------------------------------------------------------------------------
#  float32 emulation of the exact detmath.hpp evaluation order
# ---------------------------------------------------------------------------
def horner32(c, z):
    acc = F32(c[-1]) * np.ones_like(z)
    for coef in reversed(c[:-1]):
        acc = (acc * z + F32(coef)).astype(F32)
    return acc


def k_sin32(c, r):
    z = (r * r).astype(F32)
    return (r + ((r * z).astype(F32) * horner32(c, z)).astype(F32)).astype(F32)


def k_cos32(c, r):
    z = (r * r).astype(F32)
    half_z = (F32(0.5) * z).astype(F32)
    lead = (F32(1.0) - half_z).astype(F32)
    lost = (((F32(1.0) - lead) - half_z).astype(F32))   # exact rounding error of lead (Dekker two-sum)
    poly = ((z * z).astype(F32) * horner32(c, z)).astype(F32)
    return (lead + (poly + lost).astype(F32)).astype(F32)


def k_atan32(c, t):
    z = (t * t).astype(F32)
    return (t + ((t * z).astype(F32) * horner32(c, z)).astype(F32)).astype(F32)


def ulp32(x):
    x = np.abs(x.astype(np.float64))
    e = np.floor(np.log2(np.maximum(x, 1e-38)))
    return np.ldexp(1.0, (e - 23).astype(int))


def max_ulp(kernel, c, xs32, ref64):
    got = kernel(c, xs32).astype(np.float64)
    return float(np.max(np.abs(got - ref64) / ulp32(ref64)))


def polish(kernel, c, xs32, ref64, rounds=3, span=4):
    best = [F32(v) for v in c]
    best_err = max_ulp(kernel, best, xs32, ref64)
    for _ in range(rounds):
        improved = False
        for i in range(len(best)):
            for step in range(-span, span + 1):
                if step == 0:
                    continue
                trial = list(best)
                trial[i] = np.nextafter(best[i], F32(np.inf) if step > 0 else F32(-np.inf), dtype=F32)
                for _ in range(abs(step) - 1):
                    trial[i] = np.nextafter(trial[i], F32(np.inf) if step > 0 else F32(-np.inf), dtype=F32)
                e = max_ulp(kernel, trial, xs32, ref64)
                if e < best_err - 1e-9:
                    best, best_err, improved = trial, e, True
        if not improved:
            break
    return best, best_err


def fit_all(samples=400001):
    out = {}
    q = math.pi / 4
    # dense float32 sample sets on the reduced domains
    r32 = np.linspace(np.float32(1e-4), F32(q), samples, dtype=F32)
    t_hi = math.tan(math.pi / 8)
    t32 = np.linspace(np.float32(1e-4), F32(t_hi), samples, dtype=F32)

    c, e = remez(F_sin, W_sin, 1e-10, q * q, 2)
    out["sin"] = polish(k_sin32, c, r32, np.sin(r32.astype(np.float64))) + (e,)
    c, e = remez(F_cos, W_cos, 1e-10, q * q, 2)
    out["cos"] = polish(k_cos32, c, r32, np.cos(r32.astype(np.float64))) + (e,)
    c, e = remez(F_atan, W_atan, 1e-10, t_hi * t_hi, 4)
    out["atan"] = polish(k_atan32, c, t32, np.arctan(t32.astype(np.float64))) + (e,)
    return out


def fmt(v):
    s = repr(float(F32(v)))
    # shortest float32 round-trip literal
    for digits in range(6, 12):
        cand = f"{float(F32(v)):.{digits}e}"
        if F32(float(cand)) == F32(v):
            s = cand
            break
    return s + "f"


def emit(out):
    lines = []
    for name, key in (("kSin", "sin"), ("kCos", "cos"), ("kAtan", "atan")):
        coefs, ulp, levelled = out[key]
        body = ", ".join(fmt(v) for v in coefs)
        lines.append(f"inline constexpr float {name}[{len(coefs)}] = {{{body}}};"
                     f"  // remez rel.err {levelled:.2e}, float32 kernel max {ulp:.2f} ulp")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true",
                    help="exit 1 unless src/core/detmath.hpp carries exactly these coefficients")
    args = ap.parse_args()
    out = fit_all()
    table = emit(out)
    if not args.check:
        print(table)
        return 0
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    with open(os.path.join(root, "src", "core", "detmath.hpp"), encoding="utf-8") as fh:
        text = fh.read()
    ok = True
    for line in table.splitlines():
        decl = line.split("  //")[0]
        if decl not in text:
            print(f"detmath.hpp drifted from the fitter: missing\n  {decl}")
            ok = False
    print("detmath coefficients match the Remez fit" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
