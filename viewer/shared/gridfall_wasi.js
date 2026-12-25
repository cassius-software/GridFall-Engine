// ===========================================================================
//  GRIDFALL in-browser WASI host (WS-8) - viewer/shared/gridfall_wasi.js
// ---------------------------------------------------------------------------
//  Runs the C++ simulation (src/main.cpp compiled to wasm32-wasi) inside a web
//  page or Node, with no server: a small WASI preview-1 host written for this
//  project from the published WASI ABI. The file system is an in-memory map of
//  the content files the runtime reads; anything it writes (the trace, the
//  command log, the launch log) lands back in that map.
//
//  Deterministic by construction: the clock is a counter and random_get is a
//  fixed xorshift stream, so the host cannot leak wall-clock time or entropy
//  into a run (the simulation itself never asks for either).
//
//  Copyright Julian Cassius Subban / JCS Technologies.
// ===========================================================================
"use strict";

const GFWasi = (() => {
  const E = { SUCCESS: 0, BADF: 8, EXIST: 20, INVAL: 28, ISDIR: 31, NOENT: 44, NOSYS: 52, NOTDIR: 54, SPIPE: 70 };
  const FT = { CHAR: 2, DIR: 3, FILE: 4 };

  class Exit { constructor(code) { this.code = code; } }

  function normalise(p) {
    const out = [];
    for (const part of String(p).split("/")) {
      if (!part || part === ".") continue;
      if (part === "..") { out.pop(); continue; }
      out.push(part);
    }
    return out.join("/");
  }

  // files: { "content/data/gameplay.cfg": Uint8Array, ... }
  // createHost() builds the import object; start(instance) runs _start and
  // collects the result. Split so a page can instantiate asynchronously
  // (browsers refuse synchronous compiles of large modules on the main thread).
  function createHost(opts) {
    const o = opts || {};
    const args = ["gridfall"].concat(o.args || []);
    const fs = new Map();
    for (const [k, v] of Object.entries(o.files || {})) fs.set(normalise(k), v instanceof Uint8Array ? v : new Uint8Array(v));
    const dirs = new Set([""]);
    const addDirs = (p) => { const parts = p.split("/"); for (let i = 1; i < parts.length; i++) dirs.add(parts.slice(0, i).join("/")); };
    for (const k of fs.keys()) addDirs(k);
    let stdout = "", stderr = "";
    const dec = new TextDecoder();
    const enc = new TextEncoder();
    const fds = new Map([[0, { kind: "stdin" }], [1, { kind: "stdout" }], [2, { kind: "stderr" }],
                         [3, { kind: "dir", path: "" }]]);
    let nextFd = 4, clock = 1700000000000000000n, rng = 0x9E3779B9 >>> 0, calls = 0;
    let mem = null;
    const dv = () => new DataView(mem.buffer);
    const u8 = () => new Uint8Array(mem.buffer);
    const str = (ptr, len) => dec.decode(u8().subarray(ptr, ptr + len));
    const opened = [];

    const fileStat = (ptr, type, size) => {
      const d = dv();
      for (let i = 0; i < 64; i += 8) d.setBigUint64(ptr + i, 0n, true);
      d.setBigUint64(ptr + 8, BigInt(calls + 1), true);        // ino
      d.setUint8(ptr + 16, type);
      d.setBigUint64(ptr + 24, 1n, true);                     // nlink
      d.setBigUint64(ptr + 32, BigInt(size), true);
    };
    const grow = (f, need) => {
      if (f.data.length >= need) return;
      const n = new Uint8Array(Math.max(need, f.data.length * 2, 4096));
      n.set(f.data.subarray(0, f.size));
      f.data = n;
    };
    const flush = (f) => { fs.set(f.path, f.data.slice(0, f.size)); addDirs(f.path); };

    const wasi = {
      args_sizes_get(argcPtr, bufPtr) {
        const d = dv();
        d.setUint32(argcPtr, args.length, true);
        d.setUint32(bufPtr, args.reduce((n, a) => n + enc.encode(a).length + 1, 0), true);
        return E.SUCCESS;
      },
      args_get(argvPtr, bufPtr) {
        const d = dv(), m = u8();
        let p = bufPtr;
        args.forEach((a, i) => {
          d.setUint32(argvPtr + i * 4, p, true);
          const b = enc.encode(a);
          m.set(b, p); m[p + b.length] = 0; p += b.length + 1;
        });
        return E.SUCCESS;
      },
      environ_sizes_get(cPtr, bPtr) { const d = dv(); d.setUint32(cPtr, 0, true); d.setUint32(bPtr, 0, true); return E.SUCCESS; },
      environ_get() { return E.SUCCESS; },
      clock_res_get(_id, ptr) { dv().setBigUint64(ptr, 1000n, true); return E.SUCCESS; },
      clock_time_get(_id, _prec, ptr) { clock += 1000000n; dv().setBigUint64(ptr, clock, true); return E.SUCCESS; },
      random_get(ptr, len) {
        const m = u8();
        for (let i = 0; i < len; i++) { rng ^= rng << 13; rng >>>= 0; rng ^= rng >>> 17; rng ^= rng << 5; rng >>>= 0; m[ptr + i] = rng & 255; }
        return E.SUCCESS;
      },
      proc_exit(code) { throw new Exit(code); },
      sched_yield() { return E.SUCCESS; },
      fd_prestat_get(fd, ptr) {
        if (fd !== 3) return E.BADF;
        const d = dv();
        d.setUint8(ptr, 0); d.setUint32(ptr + 4, 1, true);      // a directory named "."
        return E.SUCCESS;
      },
      fd_prestat_dir_name(fd, ptr, len) {
        if (fd !== 3) return E.BADF;
        if (len >= 1) u8()[ptr] = 46;
        return E.SUCCESS;
      },
      fd_fdstat_get(fd, ptr) {
        const f = fds.get(fd);
        if (!f) return E.BADF;
        const d = dv();
        d.setUint8(ptr, f.kind === "dir" ? FT.DIR : f.kind === "file" ? FT.FILE : FT.CHAR);
        d.setUint16(ptr + 2, f.append ? 1 : 0, true);
        d.setBigUint64(ptr + 8, 0xFFFFFFFFFFFFFFFFn, true);
        d.setBigUint64(ptr + 16, 0xFFFFFFFFFFFFFFFFn, true);
        return E.SUCCESS;
      },
      fd_fdstat_set_flags(fd, flags) { const f = fds.get(fd); if (!f) return E.BADF; f.append = !!(flags & 1); return E.SUCCESS; },
      fd_filestat_get(fd, ptr) {
        const f = fds.get(fd);
        if (!f) return E.BADF;
        fileStat(ptr, f.kind === "dir" ? FT.DIR : f.kind === "file" ? FT.FILE : FT.CHAR, f.kind === "file" ? f.size : 0);
        return E.SUCCESS;
      },
      path_filestat_get(fd, _flags, pPtr, pLen, ptr) {
        const base = fds.get(fd);
        if (!base || base.kind !== "dir") return E.BADF;
        const p = normalise((base.path ? base.path + "/" : "") + str(pPtr, pLen));
        if (fs.has(p)) { fileStat(ptr, FT.FILE, fs.get(p).length); return E.SUCCESS; }
        if (dirs.has(p)) { fileStat(ptr, FT.DIR, 0); return E.SUCCESS; }
        return E.NOENT;
      },
      path_open(fd, _dirflags, pPtr, pLen, oflags, _rb, _ri, fdflags, outPtr) {
        const base = fds.get(fd);
        if (!base || base.kind !== "dir") return E.BADF;
        const p = normalise((base.path ? base.path + "/" : "") + str(pPtr, pLen));
        const CREAT = 1, DIRECTORY = 2, EXCL = 4, TRUNC = 8;
        calls++;
        if (dirs.has(p) && !fs.has(p)) {
          const nfd = nextFd++;
          fds.set(nfd, { kind: "dir", path: p });
          dv().setUint32(outPtr, nfd, true);
          return E.SUCCESS;
        }
        if (oflags & DIRECTORY) return E.NOTDIR;
        let exists = fs.has(p);
        if (exists && (oflags & EXCL) && (oflags & CREAT)) return E.EXIST;
        if (!exists && !(oflags & CREAT)) { opened.push({ path: p, ok: false }); return E.NOENT; }
        let data = exists ? fs.get(p) : new Uint8Array(0);
        if (oflags & TRUNC) data = new Uint8Array(0);
        if (!exists || (oflags & TRUNC)) { fs.set(p, data); addDirs(p); exists = true; }
        const f = { kind: "file", path: p, data: new Uint8Array(data), size: data.length, pos: 0, append: !!(fdflags & 1), dirty: false };
        const nfd = nextFd++;
        fds.set(nfd, f);
        opened.push({ path: p, ok: true, write: !!(oflags & (CREAT | TRUNC)) || f.append });
        dv().setUint32(outPtr, nfd, true);
        return E.SUCCESS;
      },
      fd_close(fd) {
        const f = fds.get(fd);
        if (!f || fd < 3) return f ? E.SUCCESS : E.BADF;
        if (f.kind === "file" && f.dirty) flush(f);
        fds.delete(fd);
        return E.SUCCESS;
      },
      fd_read(fd, iovs, n, outPtr) {
        const f = fds.get(fd);
        if (!f) return E.BADF;
        const d = dv(), m = u8();
        let total = 0;
        if (f.kind !== "file") { d.setUint32(outPtr, 0, true); return f.kind === "dir" ? E.ISDIR : E.SUCCESS; }
        for (let i = 0; i < n; i++) {
          const buf = d.getUint32(iovs + i * 8, true), len = d.getUint32(iovs + i * 8 + 4, true);
          const k = Math.max(0, Math.min(len, f.size - f.pos));
          m.set(f.data.subarray(f.pos, f.pos + k), buf);
          f.pos += k; total += k;
          if (k < len) break;
        }
        d.setUint32(outPtr, total, true);
        return E.SUCCESS;
      },
      fd_pread(fd, iovs, n, offset, outPtr) {
        const f = fds.get(fd);
        if (!f || f.kind !== "file") return E.BADF;
        const save = f.pos; f.pos = Number(offset);
        const r = wasi.fd_read(fd, iovs, n, outPtr);
        f.pos = save;
        return r;
      },
      fd_write(fd, iovs, n, outPtr) {
        const f = fds.get(fd);
        if (!f) return E.BADF;
        const d = dv(), m = u8();
        let total = 0;
        for (let i = 0; i < n; i++) {
          const buf = d.getUint32(iovs + i * 8, true), len = d.getUint32(iovs + i * 8 + 4, true);
          const bytes = m.subarray(buf, buf + len);
          if (f.kind === "stdout") stdout += dec.decode(bytes, { stream: true });
          else if (f.kind === "stderr") stderr += dec.decode(bytes, { stream: true });
          else if (f.kind === "file") {
            if (f.append) f.pos = f.size;
            grow(f, f.pos + len);
            f.data.set(bytes, f.pos);
            f.pos += len; f.size = Math.max(f.size, f.pos); f.dirty = true;
          } else return E.BADF;
          total += len;
        }
        d.setUint32(outPtr, total, true);
        return E.SUCCESS;
      },
      fd_pwrite(fd, iovs, n, offset, outPtr) {
        const f = fds.get(fd);
        if (!f || f.kind !== "file") return E.BADF;
        const save = f.pos, app = f.append; f.pos = Number(offset); f.append = false;
        const r = wasi.fd_write(fd, iovs, n, outPtr);
        f.pos = save; f.append = app;
        return r;
      },
      fd_seek(fd, offset, whence, outPtr) {
        const f = fds.get(fd);
        if (!f) return E.BADF;
        if (f.kind !== "file") return E.SPIPE;
        const off = Number(offset);
        const np = whence === 0 ? off : whence === 1 ? f.pos + off : f.size + off;
        if (np < 0) return E.INVAL;
        f.pos = np;
        dv().setBigUint64(outPtr, BigInt(np), true);
        return E.SUCCESS;
      },
      fd_tell(fd, outPtr) {
        const f = fds.get(fd);
        if (!f || f.kind !== "file") return E.BADF;
        dv().setBigUint64(outPtr, BigInt(f.pos), true);
        return E.SUCCESS;
      },
      fd_sync(fd) { const f = fds.get(fd); if (f && f.kind === "file" && f.dirty) flush(f); return E.SUCCESS; },
      fd_datasync(fd) { return wasi.fd_sync(fd); },
      fd_readdir(_fd, _buf, _len, _cookie, outPtr) { dv().setUint32(outPtr, 0, true); return E.SUCCESS; },
      path_create_directory(fd, pPtr, pLen) {
        const base = fds.get(fd);
        if (!base || base.kind !== "dir") return E.BADF;
        dirs.add(normalise((base.path ? base.path + "/" : "") + str(pPtr, pLen)));
        return E.SUCCESS;
      },
      path_unlink_file(fd, pPtr, pLen) {
        const base = fds.get(fd);
        if (!base || base.kind !== "dir") return E.BADF;
        const p = normalise((base.path ? base.path + "/" : "") + str(pPtr, pLen));
        return fs.delete(p) ? E.SUCCESS : E.NOENT;
      },
    };

    const unsupported = [];
    const importsFor = (module) => {
      const imports = { wasi_snapshot_preview1: {} };
      for (const imp of WebAssembly.Module.imports(module)) {
        if (imp.kind !== "function") continue;
        if (imp.module !== "wasi_snapshot_preview1") throw new Error(`unexpected import ${imp.module}.${imp.name}`);
        imports.wasi_snapshot_preview1[imp.name] = wasi[imp.name] || (() => { unsupported.push(imp.name); return E.NOSYS; });
      }
      return imports;
    };
    const start = (inst) => {
    mem = inst.exports.memory;
    let exitCode = 0;
    const t0 = (typeof performance !== "undefined" ? performance.now() : Date.now());
    try { inst.exports._start(); } catch (e) {
      if (e instanceof Exit) exitCode = e.code;
      else throw e;
    }
    for (const [fd, f] of fds) if (fd > 3 && f.kind === "file" && f.dirty) flush(f);
    stdout += dec.decode();
    const ms = (typeof performance !== "undefined" ? performance.now() : Date.now()) - t0;
    const hm = stdout.match(/state_hash=([0-9a-f]+)/g);
    return { exitCode, stdout, stderr, files: fs, opened, unsupported: [...new Set(unsupported)], ms,
             stateHash: hm ? hm[hm.length - 1].split("=")[1] : null };
    };
    return { importsFor, start };
  }

  // synchronous (Node, workers)
  function run(wasm, opts) {
    const module = wasm instanceof WebAssembly.Module ? wasm : new WebAssembly.Module(wasm);
    const host = createHost(opts);
    return host.start(new WebAssembly.Instance(module, host.importsFor(module)));
  }
  // asynchronous (any thread)
  async function runAsync(wasm, opts) {
    const module = wasm instanceof WebAssembly.Module ? wasm : await WebAssembly.compile(wasm);
    const host = createHost(opts);
    return host.start(await WebAssembly.instantiate(module, host.importsFor(module)));
  }

  return { run, runAsync, createHost, normalise };
})();
if (typeof window !== "undefined") window.GFWasi = GFWasi;
if (typeof module !== "undefined" && module.exports) module.exports = GFWasi;
