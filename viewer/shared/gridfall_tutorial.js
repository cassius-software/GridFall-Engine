// ===========================================================================
//  viewer/shared/gridfall_tutorial.js - Level 1 "Recess Rush": the tutorial director
//
//  The level teaches by showing. Nothing here pops a "PRESS C TO CROUCH" box:
//
//    chalk      every lesson is a kid's chalk doodle on a wall (GFChalk below): a
//               stick figure ducking under a low slab, a dot-eye that "tells" on you,
//               a scorpion that makes the world slow. Read close up, it is a drawing;
//               the level's geometry makes the lesson necessary.
//    keys       a key only appears on a doodle when she has stood in its spot for a
//               while without doing the thing (adaptive hint). Doing it once earns a
//               gold star sticker on the drawing instead.
//    5 whys     five drawings ask WHY and answer it, and each answer is the next
//               question (hurry -> sneak -> radio -> walls -> slow). Found ones go in
//               the notebook (Tab), the same chain an 8-year-old would ask.
//    the rush   the recess bell rings in 12 minutes (the world clock: Venom slows it
//               too). Detention (dying) costs 30 s. Reaching the yard rings it early.
//    the exam   recess opens the yard gate onto the field, where the pop quiz is the
//               whole game at once: 10 questions, one per system, graded up to PH.D.
//    the card   a report card at the school gate, then on to Rainline.
//
//  Runs on top of viewer/shared/gridfall_level.js (GFLevel events + HUD hooks); inert
//  on any level without `studio.exam`. Clean-room: written from scratch.
// ===========================================================================
(function () {
  "use strict";
  const G = globalThis;
  const LV = G.GFLevel;
  if (!LV) return;

  const clampN = (v, a, b) => (v < a ? a : v > b ? b : v);
  const KID = '"Chalkboard SE", "Comic Sans MS", "Segoe Print", "Bradley Hand", "Marker Felt", cursive';
  const mmss = (s) => {
    const neg = s < 0, t = Math.abs(Math.round(s));
    return (neg ? "-" : "") + Math.floor(t / 60) + ":" + String(t % 60).padStart(2, "0");
  };

  // ===========================================================================
  //  GFChalk: doodles in a note's own pixel space (100 px per metre, origin top-left)
  // ===========================================================================
  let seed = 1;
  const rand = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed / 0x7fffffff; };
  const hashStr = (s) => { let h = 2166136261; for (let i = 0; i < s.length; i++) h = Math.imul(h ^ s.charCodeAt(i), 16777619); return (h >>> 1) || 1; };
  const J = 1.4;                                   // hand wobble, px

  function chalkPath(c, pts, close) {
    c.beginPath();
    c.moveTo(pts[0][0] + (rand() - 0.5) * J, pts[0][1] + (rand() - 0.5) * J);
    for (let i = 1; i < pts.length; i++) {
      const a = pts[i - 1], b = pts[i];
      const mx = (a[0] + b[0]) / 2 + (rand() - 0.5) * J * 1.6, my = (a[1] + b[1]) / 2 + (rand() - 0.5) * J * 1.6;
      c.quadraticCurveTo(mx, my, b[0] + (rand() - 0.5) * J, b[1] + (rand() - 0.5) * J);
    }
    if (close) c.closePath();
  }
  // every stroke twice: a wide faint dust pass, then the line itself
  function stroke(c, col, w, fn) {
    const s0 = seed;
    c.strokeStyle = col.replace(/[\d.]+\)$/, "0.22)");
    c.lineWidth = w * 2.4; fn(); c.stroke();
    seed = s0;
    c.strokeStyle = col;
    c.lineWidth = w; fn(); c.stroke();
  }
  function line(c, col, w, pts, close) { stroke(c, col, w, () => chalkPath(c, pts, close)); }
  function circle(c, col, w, x, y, r, a0, a1) {
    const n = Math.max(8, Math.round(r / 2.2)), A0 = a0 === undefined ? 0 : a0, A1 = a1 === undefined ? Math.PI * 2 : a1;
    const pts = [];
    for (let i = 0; i <= n; i++) { const a = A0 + (A1 - A0) * i / n; pts.push([x + Math.cos(a) * r, y + Math.sin(a) * r]); }
    line(c, col, w, pts, false);
  }
  function text(c, col, size, str, x, y, align) {
    c.font = `700 ${Math.round(size)}px ${KID}`;
    c.textAlign = align || "left";
    c.textBaseline = "middle";
    c.fillStyle = col.replace(/[\d.]+\)$/, "0.25)");
    c.fillText(str, x + 1.2, y + 1.2);
    c.fillStyle = col;
    c.fillText(str, x, y);
  }

  const WHITE = "rgba(242,240,230,0.92)", YEL = "rgba(255,226,92,0.95)", PINK = "rgba(255,150,190,0.95)",
        BLUE = "rgba(140,205,255,0.95)", GRN = "rgba(150,255,170,0.95)", RED = "rgba(255,110,96,0.95)";

  // stick figures: a kid (Kira as an 8-year-old would draw her) and a guard (cap + rifle)
  function kid(c, x, y, s, pose, col) {
    col = col || WHITE;
    const w = Math.max(1.8, s * 0.07);
    const P = {
      stand: { head: [0, -0.86], hip: [0, -0.32], la: [-0.22, -0.48], ra: [0.22, -0.48], ll: [-0.16, 0], rl: [0.16, 0] },
      run:   { head: [0.1, -0.84], hip: [0, -0.34], la: [-0.28, -0.62], ra: [0.3, -0.4], ll: [-0.3, -0.04], rl: [0.26, -0.12] },
      crawl: { head: [0.42, -0.3], hip: [-0.2, -0.22], la: [0.4, 0], ra: [0.2, 0], ll: [-0.42, 0], rl: [-0.1, 0] },
      jump:  { head: [0.08, -0.98], hip: [0, -0.48], la: [-0.28, -0.88], ra: [0.3, -0.86], ll: [-0.26, -0.3], rl: [0.24, -0.22] },
      sneak: { head: [0.16, -0.6], hip: [-0.02, -0.26], la: [0.26, -0.3], ra: [0.06, -0.24], ll: [-0.2, 0], rl: [0.18, 0] },
    }[pose || "stand"];
    const pt = (p) => [x + p[0] * s, y + p[1] * s];
    const neck = pose === "crawl" ? [x + 0.26 * s, y - 0.26 * s] : [P.head[0] * s + x, y + (P.head[1] + 0.12) * s];
    circle(c, col, w, P.head[0] * s + x, P.head[1] * s + y, s * 0.11);
    line(c, col, w, [neck, pt(P.hip)]);
    const sh = [neck[0] * 0.7 + pt(P.hip)[0] * 0.3, neck[1] * 0.7 + pt(P.hip)[1] * 0.3];
    line(c, col, w, [pt(P.la), sh, pt(P.ra)]);
    line(c, col, w, [pt(P.ll), pt(P.hip), pt(P.rl)]);
    if (pose !== "crawl") line(c, col, w * 0.8, [[P.head[0] * s + x - s * 0.1, P.head[1] * s + y - s * 0.06], [P.head[0] * s + x - s * 0.2, P.head[1] * s + y + s * 0.06]]);   // ponytail
  }
  function guard(c, x, y, s, face, col) {
    col = col || WHITE;
    const w = Math.max(1.8, s * 0.07), f = face || 1;
    circle(c, col, w, x, y - 0.86 * s, s * 0.11);
    line(c, col, w, [[x - 0.14 * s, y - 0.96 * s], [x + 0.14 * s * f + 0.06 * s * f, y - 0.96 * s]]);     // cap brim
    line(c, col, w, [[x, y - 0.74 * s], [x, y - 0.32 * s]]);
    line(c, col, w, [[x - 0.16 * s, 0], [x, y - 0.32 * s], [x + 0.16 * s, y]].map((p, i) => (i === 0 ? [p[0], y] : p)));
    line(c, col, w, [[x - 0.2 * f * s, y - 0.5 * s], [x, y - 0.62 * s], [x + 0.24 * f * s, y - 0.56 * s]]);
    line(c, col, w * 1.3, [[x + 0.06 * f * s, y - 0.6 * s], [x + 0.46 * f * s, y - 0.66 * s]]);           // rifle
    c.fillStyle = col; c.beginPath(); c.arc(x + 0.04 * f * s, y - 0.88 * s, s * 0.018 + 0.8, 0, 7); c.fill();   // eye
  }
  function arrow(c, col, w, x0, y0, x1, y1) {
    line(c, col, w, [[x0, y0], [x1, y1]]);
    const a = Math.atan2(y1 - y0, x1 - x0), L = Math.max(8, Math.hypot(x1 - x0, y1 - y0) * 0.25);
    line(c, col, w, [[x1 - Math.cos(a - 0.5) * L, y1 - Math.sin(a - 0.5) * L], [x1, y1], [x1 - Math.cos(a + 0.5) * L, y1 - Math.sin(a + 0.5) * L]]);
  }
  function star(c, col, x, y, r, fill) {
    const pts = [];
    for (let i = 0; i <= 10; i++) { const a = -Math.PI / 2 + i * Math.PI / 5, rr = i % 2 ? r * 0.45 : r; pts.push([x + Math.cos(a) * rr, y + Math.sin(a) * rr]); }
    if (fill) { c.fillStyle = fill; c.beginPath(); c.moveTo(pts[0][0], pts[0][1]); for (const p of pts) c.lineTo(p[0], p[1]); c.fill(); }
    line(c, col, Math.max(1.6, r * 0.12), pts, true);
  }
  function bang(c, col, x, y, r) {
    const pts = [];
    for (let i = 0; i <= 16; i++) { const a = i * Math.PI / 8, rr = i % 2 ? r * 0.5 : r * (0.85 + rand() * 0.3); pts.push([x + Math.cos(a) * rr, y + Math.sin(a) * rr]); }
    line(c, col, Math.max(1.8, r * 0.08), pts, true);
  }
  function wall(c, col, x, y, w, h, hole) {
    const bw = w / 3, bh = h / 5;
    line(c, col, 2, [[x, y], [x + w, y], [x + w, y + h], [x, y + h]], true);
    for (let r = 1; r < 5; r++) line(c, col, 1.4, [[x, y + r * bh], [x + w, y + r * bh]]);
    for (let r = 0; r < 5; r++) for (let k = 1; k < 3 + (r % 2); k++) {
      const xx = x + k * bw - (r % 2 ? bw / 2 : 0);
      if (xx > x && xx < x + w) line(c, col, 1.2, [[xx, y + r * bh], [xx, y + (r + 1) * bh]]);
    }
    if (hole) {
      c.fillStyle = "rgba(10,12,14,0.55)";
      c.beginPath(); c.ellipse(x + w * 0.5, y + h * 0.62, w * 0.28, h * 0.32, 0, 0, 7); c.fill();
      line(c, col, 2, [[x + w * 0.22, y + h * 0.5], [x + w * 0.36, y + h * 0.3], [x + w * 0.5, y + h * 0.36], [x + w * 0.66, y + h * 0.26], [x + w * 0.8, y + h * 0.56]]);
    }
  }
  function clockFace(c, col, x, y, r, secsLeft) {
    circle(c, col, Math.max(2, r * 0.08), x, y, r);
    for (let i = 0; i < 12; i++) { const a = i * Math.PI / 6; line(c, col, 1.4, [[x + Math.cos(a) * r * 0.82, y + Math.sin(a) * r * 0.82], [x + Math.cos(a) * r * 0.94, y + Math.sin(a) * r * 0.94]]); }
    const m = Math.max(0, secsLeft) / 60;
    const am = -Math.PI / 2 + (m / 60) * Math.PI * 2 * 5, as = -Math.PI / 2 + ((Math.max(0, secsLeft) % 60) / 60) * Math.PI * 2;
    line(c, col, Math.max(2, r * 0.09), [[x, y], [x + Math.cos(am) * r * 0.55, y + Math.sin(am) * r * 0.55]]);
    line(c, secsLeft < 60 ? RED : col, Math.max(1.4, r * 0.05), [[x, y], [x + Math.cos(as) * r * 0.8, y + Math.sin(as) * r * 0.8]]);
  }

  // the doodle library: (c, x, y, s) draws inside the square [x, x+s] x [y, y+s]
  const DOODLES = {
    bell_gate(c, x, y, s, t, ctx) {
      // the bell, an arrow, the gate standing open - and the clock on the wall, counting
      const bx = x + s * 0.22, by = y + s * 0.34;
      line(c, YEL, 2.4, [[bx - s * 0.16, by + s * 0.12], [bx - s * 0.12, by - s * 0.06], [bx, by - s * 0.14], [bx + s * 0.12, by - s * 0.06], [bx + s * 0.16, by + s * 0.12]], true);
      circle(c, YEL, 2, bx, by + s * 0.16, s * 0.03);
      for (const k of [-1, 1]) line(c, YEL, 1.6, [[bx + k * s * 0.2, by - s * 0.08], [bx + k * s * 0.27, by - s * 0.14]]);
      arrow(c, WHITE, 2, bx + s * 0.22, by, x + s * 0.56, by);
      const gx = x + s * 0.6, gy = y + s * 0.14;
      for (let i = 0; i < 4; i++) line(c, WHITE, 2, [[gx + i * s * 0.07, gy], [gx + i * s * 0.07, gy + s * 0.36]]);
      line(c, WHITE, 2, [[gx, gy + s * 0.04], [gx + s * 0.21, gy + s * 0.04]]);
      line(c, WHITE, 2, [[gx + s * 0.3, gy + s * 0.02], [gx + s * 0.4, gy + s * 0.08], [gx + s * 0.4, gy + s * 0.4], [gx + s * 0.3, gy + s * 0.36]], true);
      clockFace(c, WHITE, x + s * 0.5, y + s * 0.76, s * 0.2, ctx && ctx.clock !== undefined ? ctx.clock : 720);
    },
    arrow_e(c, x, y, s) {
      arrow(c, YEL, 5, x + s * 0.08, y + s * 0.5, x + s * 0.92, y + s * 0.5);
      for (let i = 0; i < 3; i++) line(c, YEL, 3, [[x + s * (0.1 + i * 0.08), y + s * 0.38], [x + s * (0.16 + i * 0.08), y + s * 0.5], [x + s * (0.1 + i * 0.08), y + s * 0.62]]);
    },
    run(c, x, y, s) {
      kid(c, x + s * 0.55, y + s * 0.9, s * 0.8, "run");
      for (let i = 0; i < 3; i++) line(c, BLUE, 2, [[x + s * 0.06, y + s * (0.38 + i * 0.14)], [x + s * 0.3, y + s * (0.38 + i * 0.14)]]);
    },
    crawl(c, x, y, s) {
      line(c, WHITE, 3, [[x + s * 0.05, y + s * 0.5], [x + s * 0.95, y + s * 0.5]]);
      for (let i = 0; i < 5; i++) line(c, WHITE, 1.5, [[x + s * (0.1 + i * 0.18), y + s * 0.5], [x + s * (0.18 + i * 0.18), y + s * 0.4]]);
      kid(c, x + s * 0.5, y + s * 0.92, s * 0.62, "crawl");
      kid(c, x + s * 0.12, y + s * 0.92, s * 0.5, "stand", "rgba(242,240,230,0.35)");
      line(c, RED, 2.2, [[x + s * 0.02, y + s * 0.42], [x + s * 0.22, y + s * 0.62]]);
      line(c, RED, 2.2, [[x + s * 0.22, y + s * 0.42], [x + s * 0.02, y + s * 0.62]]);
    },
    jump_gap(c, x, y, s) {
      line(c, WHITE, 3, [[x, y + s * 0.8], [x + s * 0.32, y + s * 0.8], [x + s * 0.32, y + s * 0.98]]);
      line(c, WHITE, 3, [[x + s * 0.68, y + s * 0.98], [x + s * 0.68, y + s * 0.8], [x + s, y + s * 0.8]]);
      line(c, BLUE, 1.6, [[x + s * 0.06, y + s * 0.74], [x + s * 0.5, y + s * 0.18], [x + s * 0.9, y + s * 0.72]]);
      kid(c, x + s * 0.5, y + s * 0.62, s * 0.5, "jump");
      for (let i = 0; i < 2; i++) line(c, BLUE, 1.6, [[x + s * 0.02, y + s * (0.6 + i * 0.08)], [x + s * 0.14, y + s * (0.6 + i * 0.08)]]);
    },
    arrow_up(c, x, y, s) {
      arrow(c, YEL, 4, x + s * 0.5, y + s * 0.92, x + s * 0.5, y + s * 0.12);
      line(c, WHITE, 2, [[x + s * 0.1, y + s * 0.95], [x + s * 0.1, y + s * 0.8], [x + s * 0.25, y + s * 0.8], [x + s * 0.25, y + s * 0.65], [x + s * 0.4, y + s * 0.65]]);
    },
    eye_tell(c, x, y, s) {
      // an eye spots you -> the guard shouts -> three more come
      const ex = x + s * 0.18, ey = y + s * 0.3;
      line(c, WHITE, 2, [[ex - s * 0.14, ey], [ex, ey - s * 0.08], [ex + s * 0.14, ey], [ex, ey + s * 0.08]], true);
      c.fillStyle = WHITE; c.beginPath(); c.arc(ex, ey, s * 0.03, 0, 7); c.fill();
      kid(c, x + s * 0.18, y + s * 0.95, s * 0.36, "stand", PINK);
      arrow(c, WHITE, 1.8, x + s * 0.34, y + s * 0.3, x + s * 0.48, y + s * 0.3);
      guard(c, x + s * 0.6, y + s * 0.62, s * 0.4, 1);
      text(c, RED, s * 0.16, "!", x + s * 0.72, y + s * 0.14, "center");
      for (let i = 0; i < 3; i++) guard(c, x + s * (0.56 + i * 0.16), y + s * 0.98, s * 0.26, -1, "rgba(242,240,230,0.6)");
    },
    moon(c, x, y, s) {
      circle(c, YEL, 2.2, x + s * 0.22, y + s * 0.24, s * 0.14, -1.2, 2.4);
      circle(c, YEL, 1.6, x + s * 0.27, y + s * 0.2, s * 0.11, -0.6, 1.9);
      kid(c, x + s * 0.24, y + s * 0.95, s * 0.42, "sneak", "rgba(242,240,230,0.45)");
      line(c, YEL, 2, [[x + s * 0.62, y + s * 0.08], [x + s * 0.56, y + s * 0.3], [x + s * 0.92, y + s * 0.3], [x + s * 0.86, y + s * 0.08]], true);
      for (let i = 0; i < 4; i++) line(c, "rgba(255,226,92,0.45)", 1.4, [[x + s * (0.6 + i * 0.1), y + s * 0.32], [x + s * (0.56 + i * 0.12), y + s * 0.6]]);
      kid(c, x + s * 0.74, y + s * 0.95, s * 0.42, "stand");
      text(c, RED, s * 0.14, "!", x + s * 0.9, y + s * 0.48, "center");
    },
    tiptoe(c, x, y, s) {
      kid(c, x + s * 0.32, y + s * 0.95, s * 0.6, "sneak");
      for (let i = 0; i < 4; i++) {
        c.fillStyle = "rgba(242,240,230,0.5)";
        c.beginPath(); c.ellipse(x + s * (0.56 + i * 0.11), y + s * (0.94 - (i % 2) * 0.05), s * 0.025, s * 0.012, 0, 0, 7); c.fill();
      }
      text(c, BLUE, s * 0.12, "shh", x + s * 0.7, y + s * 0.3, "center");
    },
    behind(c, x, y, s) {
      guard(c, x + s * 0.68, y + s * 0.94, s * 0.62, 1);
      circle(c, "rgba(242,240,230,0.35)", 1.4, x + s * 0.72, y + s * 0.38, s * 0.3, -0.9, 0.9);          // what he can see
      kid(c, x + s * 0.24, y + s * 0.94, s * 0.5, "sneak", PINK);
      text(c, BLUE, s * 0.11, "shh", x + s * 0.18, y + s * 0.26, "center");
      arrow(c, PINK, 1.8, x + s * 0.32, y + s * 0.5, x + s * 0.5, y + s * 0.52);
    },
    radio(c, x, y, s) {
      guard(c, x + s * 0.24, y + s * 0.94, s * 0.56, 1);
      line(c, YEL, 2.4, [[x + s * 0.38, y + s * 0.42], [x + s * 0.38, y + s * 0.6], [x + s * 0.44, y + s * 0.6], [x + s * 0.44, y + s * 0.42]], true);
      line(c, YEL, 1.6, [[x + s * 0.4, y + s * 0.42], [x + s * 0.4, y + s * 0.3]]);
      for (let i = 1; i <= 3; i++) circle(c, YEL, 1.6, x + s * 0.42, y + s * 0.32, s * 0.07 * i, -0.9, 0.9);
      for (let i = 0; i < 4; i++) guard(c, x + s * (0.66 + (i % 2) * 0.18), y + s * (0.46 + Math.floor(i / 2) * 0.48), s * 0.3, -1, "rgba(242,240,230,0.6)");
    },
    shh(c, x, y, s) {
      circle(c, WHITE, 2.4, x + s * 0.3, y + s * 0.42, s * 0.24);
      c.fillStyle = WHITE; c.beginPath(); c.arc(x + s * 0.22, y + s * 0.36, s * 0.025, 0, 7); c.arc(x + s * 0.38, y + s * 0.36, s * 0.025, 0, 7); c.fill();
      line(c, PINK, 3, [[x + s * 0.3, y + s * 0.62], [x + s * 0.3, y + s * 0.4]]);
      circle(c, WHITE, 1.8, x + s * 0.3, y + s * 0.53, s * 0.05, 0, Math.PI);
      line(c, BLUE, 3, [[x + s * 0.58, y + s * 0.74], [x + s * 0.94, y + s * 0.74]]);
      line(c, BLUE, 3, [[x + s * 0.62, y + s * 0.74], [x + s * 0.62, y + s * 0.9]]);
      text(c, BLUE, s * 0.11, "pff", x + s * 0.84, y + s * 0.6, "center");
    },
    boom(c, x, y, s) {
      line(c, YEL, 3.4, [[x + s * 0.08, y + s * 0.6], [x + s * 0.5, y + s * 0.6]]);
      line(c, YEL, 3.4, [[x + s * 0.14, y + s * 0.6], [x + s * 0.14, y + s * 0.8], [x + s * 0.24, y + s * 0.8]]);
      bang(c, RED, x + s * 0.72, y + s * 0.56, s * 0.22);
      text(c, RED, s * 0.12, "BOOM", x + s * 0.72, y + s * 0.56, "center");
      for (const k of [0, 1, 2]) circle(c, "rgba(242,240,230,0.5)", 1.4, x + s * 0.38, y + s * 0.3, s * (0.08 + k * 0.07), -1.9, -1.0);
    },
    wall_crack(c, x, y, s) {
      // the door has a padlock; the wall next to it has a hole
      line(c, WHITE, 2, [[x + s * 0.04, y + s * 0.96], [x + s * 0.04, y + s * 0.3], [x + s * 0.26, y + s * 0.3], [x + s * 0.26, y + s * 0.96]]);
      line(c, YEL, 2, [[x + s * 0.11, y + s * 0.62], [x + s * 0.2, y + s * 0.62], [x + s * 0.2, y + s * 0.74], [x + s * 0.11, y + s * 0.74]], true);
      circle(c, YEL, 1.6, x + s * 0.155, y + s * 0.6, s * 0.035, Math.PI, 0);
      line(c, RED, 2.2, [[x + s * 0.02, y + s * 0.28], [x + s * 0.28, y + s * 0.98]]);
      wall(c, WHITE, x + s * 0.36, y + s * 0.3, s * 0.6, s * 0.66, true);
      kid(c, x + s * 0.66, y + s * 0.96, s * 0.3, "run", PINK);
    },
    posts(c, x, y, s) {
      line(c, WHITE, 3, [[x + s * 0.04, y + s * 0.3], [x + s * 0.46, y + s * 0.3]]);
      for (const k of [0.1, 0.25, 0.4]) line(c, WHITE, 3, [[x + s * k, y + s * 0.3], [x + s * k, y + s * 0.92]]);
      text(c, GRN, s * 0.14, "OK", x + s * 0.25, y + s * 0.18, "center");
      line(c, WHITE, 3, [[x + s * 0.56, y + s * 0.62], [x + s * 0.98, y + s * 0.84]]);
      line(c, WHITE, 3, [[x + s * 0.62, y + s * 0.92], [x + s * 0.62, y + s * 0.72]]);
      for (const k of [0.78, 0.92]) { line(c, "rgba(242,240,230,0.4)", 2, [[x + s * k, y + s * 0.3], [x + s * k, y + s * 0.5]]); }
      bang(c, RED, x + s * 0.86, y + s * 0.92, s * 0.08);
      text(c, RED, s * 0.12, "UH OH", x + s * 0.78, y + s * 0.18, "center");
    },
    reload(c, x, y, s) {
      line(c, WHITE, 2.4, [[x + s * 0.3, y + s * 0.4], [x + s * 0.7, y + s * 0.4], [x + s * 0.7, y + s * 0.52], [x + s * 0.46, y + s * 0.52], [x + s * 0.42, y + s * 0.68], [x + s * 0.34, y + s * 0.68], [x + s * 0.36, y + s * 0.52], [x + s * 0.3, y + s * 0.52]], true);
      line(c, YEL, 2.4, [[x + s * 0.36, y + s * 0.96], [x + s * 0.44, y + s * 0.96], [x + s * 0.44, y + s * 0.78], [x + s * 0.36, y + s * 0.78]], true);
      arrow(c, YEL, 1.8, x + s * 0.6, y + s * 0.94, x + s * 0.46, y + s * 0.74);
      circle(c, BLUE, 1.6, x + s * 0.5, y + s * 0.5, s * 0.36, -2.6, -0.6);
    },
    hands(c, x, y, s) {
      for (const k of [-1, 1]) {
        const hx = x + s * (0.5 + k * 0.24), hy = y + s * 0.62;
        line(c, WHITE, 2.2, [[hx - s * 0.1, hy + s * 0.3], [hx - s * 0.1, hy], [hx - s * 0.05, hy - s * 0.14], [hx, hy], [hx + s * 0.05, hy - s * 0.12], [hx + s * 0.1, hy], [hx + s * 0.1, hy + s * 0.3]]);
        text(c, k < 0 ? BLUE : YEL, s * 0.16, k < 0 ? "L" : "R", hx, hy + s * 0.16, "center");
      }
      text(c, BLUE, s * 0.1, "quiet", x + s * 0.26, y + s * 0.2, "center");
      text(c, YEL, s * 0.1, "LOUD", x + s * 0.74, y + s * 0.2, "center");
    },
    stars(c, x, y, s) {
      for (let i = 0; i < 6; i++) star(c, i < 4 ? YEL : RED, x + s * (0.1 + i * 0.16), y + s * 0.24, s * 0.07, i < 4 ? null : "rgba(255,110,96,0.35)");
      for (let i = 0; i < 5; i++) guard(c, x + s * (0.14 + i * 0.18), y + s * 0.95, s * 0.36, i % 2 ? -1 : 1, "rgba(242,240,230,0.7)");
    },
    lamp(c, x, y, s) {
      kid(c, x + s * 0.2, y + s * 0.95, s * 0.5, "stand", GRN);
      line(c, GRN, 2.4, [[x + s * 0.28, y + s * 0.48], [x + s * 0.4, y + s * 0.46]]);
      line(c, "rgba(150,255,170,0.5)", 1.6, [[x + s * 0.4, y + s * 0.42], [x + s * 0.96, y + s * 0.22]]);
      line(c, "rgba(150,255,170,0.5)", 1.6, [[x + s * 0.4, y + s * 0.5], [x + s * 0.96, y + s * 0.74]]);
      const ex = x + s * 0.8, ey = y + s * 0.48;
      line(c, GRN, 2, [[ex - s * 0.1, ey], [ex, ey - s * 0.06], [ex + s * 0.1, ey], [ex, ey + s * 0.06]], true);
      c.fillStyle = GRN; c.beginPath(); c.arc(ex, ey, s * 0.025, 0, 7); c.fill();
    },
    scorpion(c, x, y, s) {
      // a scorpion and a snail: the world goes snail-slow, she does not
      const bx = x + s * 0.3, by = y + s * 0.72;
      c.save(); c.translate(bx, by);
      line(c, GRN, 2.4, [[-s * 0.16, 0], [-s * 0.08, -s * 0.06], [s * 0.08, -s * 0.06], [s * 0.16, 0], [s * 0.08, s * 0.05], [-s * 0.08, s * 0.05]], true);
      line(c, GRN, 2.2, [[s * 0.16, 0], [s * 0.26, -s * 0.1], [s * 0.26, -s * 0.26], [s * 0.16, -s * 0.34], [s * 0.08, -s * 0.28]]);
      for (const k of [-1, 1]) line(c, GRN, 1.8, [[-s * 0.16, 0], [-s * 0.26, k * s * 0.08], [-s * 0.3, k * s * 0.02]]);
      for (let i = 0; i < 3; i++) for (const k of [-1, 1]) line(c, GRN, 1.4, [[-s * 0.06 + i * s * 0.07, k * s * 0.05], [-s * 0.08 + i * s * 0.07, k * s * 0.12]]);
      c.restore();
      const sx = x + s * 0.76, sy = y + s * 0.4;
      circle(c, WHITE, 2, sx, sy, s * 0.1);
      circle(c, WHITE, 1.4, sx, sy, s * 0.05, 0, 5);
      line(c, WHITE, 2, [[sx - s * 0.14, sy + s * 0.1], [sx + s * 0.16, sy + s * 0.1], [sx + s * 0.2, sy - s * 0.02]]);
      line(c, WHITE, 1.4, [[sx + s * 0.17, sy + s * 0.02], [sx + s * 0.2, sy - s * 0.1]]);
      text(c, GRN, s * 0.1, "zzz", sx, sy - s * 0.2, "center");
    },
    quiz(c, x, y, s) {
      line(c, WHITE, 2, [[x + s * 0.18, y + s * 0.08], [x + s * 0.8, y + s * 0.08], [x + s * 0.8, y + s * 0.94], [x + s * 0.18, y + s * 0.94]], true);
      for (let i = 0; i < 4; i++) {
        const yy = y + s * (0.24 + i * 0.18);
        line(c, i < 3 ? GRN : RED, 2, i < 3 ? [[x + s * 0.26, yy], [x + s * 0.3, yy + s * 0.05], [x + s * 0.38, yy - s * 0.05]] : [[x + s * 0.26, yy - s * 0.04], [x + s * 0.36, yy + s * 0.04]]);
        line(c, "rgba(242,240,230,0.6)", 1.4, [[x + s * 0.44, yy], [x + s * 0.72, yy]]);
      }
      text(c, RED, s * 0.2, "A+", x + s * 0.84, y + s * 0.2, "center");
    },
    star(c, x, y, s) { star(c, YEL, x + s * 0.5, y + s * 0.5, s * 0.36, "rgba(255,226,92,0.3)"); },
    note(c, x, y, s) {
      line(c, WHITE, 2.4, [[x + s * 0.4, y + s * 0.74], [x + s * 0.4, y + s * 0.18], [x + s * 0.72, y + s * 0.3]]);
      c.fillStyle = WHITE; c.beginPath(); c.ellipse(x + s * 0.32, y + s * 0.76, s * 0.1, s * 0.07, -0.4, 0, 7); c.fill();
    },
    tank(c, x, y, s) {
      line(c, WHITE, 2.4, [[x + s * 0.04, y + s * 0.78], [x + s * 0.5, y + s * 0.78], [x + s * 0.54, y + s * 0.64], [x + s * 0.02, y + s * 0.64]], true);
      line(c, WHITE, 2.4, [[x + s * 0.14, y + s * 0.64], [x + s * 0.18, y + s * 0.52], [x + s * 0.38, y + s * 0.52], [x + s * 0.42, y + s * 0.64]]);
      line(c, WHITE, 2.8, [[x + s * 0.38, y + s * 0.57], [x + s * 0.66, y + s * 0.54]]);
      for (let i = 0; i < 5; i++) circle(c, WHITE, 1.4, x + s * (0.08 + i * 0.1), y + s * 0.84, s * 0.04);
      for (let i = 0; i < 4; i++) line(c, WHITE, 2, [[x + s * (0.78 + i * 0.05), y + s * 0.3], [x + s * (0.78 + i * 0.05), y + s * 0.88]]);
      bang(c, RED, x + s * 0.82, y + s * 0.56, s * 0.12);
    },
  };

  function keycap(c, label, x, y, h, alpha) {
    if (alpha <= 0) return;
    c.save();
    c.globalAlpha *= alpha;
    if (label === "LMB" || label === "RMB") {
      const w = h * 0.7;
      line(c, YEL, 2.4, [[x, y + h * 0.3], [x, y + h * 0.75], [x + w * 0.5, y + h], [x + w, y + h * 0.75], [x + w, y + h * 0.3], [x + w * 0.5, y]], true);
      line(c, YEL, 1.8, [[x + w * 0.5, y], [x + w * 0.5, y + h * 0.42]]);
      line(c, YEL, 1.8, [[x, y + h * 0.42], [x + w, y + h * 0.42]]);
      c.fillStyle = "rgba(255,226,92,0.55)";
      if (label === "LMB") c.fillRect(x + 2, y + 4, w * 0.5 - 3, h * 0.42 - 5); else c.fillRect(x + w * 0.5 + 1, y + 4, w * 0.5 - 3, h * 0.42 - 5);
    } else {
      c.font = `700 ${Math.round(h * 0.52)}px ${KID}`;
      const w = Math.max(h, c.measureText(label).width + h * 0.5);
      line(c, YEL, 2.4, [[x, y], [x + w, y], [x + w, y + h], [x, y + h]], true);
      text(c, YEL, h * 0.52, label, x + w / 2, y + h * 0.52, "center");
    }
    c.restore();
  }

  const GFChalk = {
    doodles: DOODLES,
    draw(c, n, W, H, t, ctx) {
      seed = hashStr(n.id || "note");
      c.lineCap = "round"; c.lineJoin = "round";
      if (n.glow) { c.shadowColor = "rgba(120,255,160,0.85)"; c.shadowBlur = 10; }
      const lines = n.lines || [];
      const fn = DOODLES[n.doodle];
      let tx = 0, ty = 0, tw = W, th = H;
      if (fn) {
        if (!lines.length) { const s = Math.min(W, H); fn(c, (W - s) / 2, (H - s) / 2, s, t, TU); tw = 0; }
        else if (W >= H * 1.5) { const s = H * 0.96; fn(c, 2, H * 0.02, s, t, TU); tx = s + 8; tw = W - tx - 4; }
        else { const s = H * 0.55; fn(c, (W - s) / 2, 0, s, t, TU); ty = s + 2; th = H - ty; }
      }
      if (lines.length && tw > 10) {
        let fs = Math.min(th / lines.length * 0.8, 40);
        c.font = `700 ${Math.round(fs)}px ${KID}`;
        for (const L of lines) { const m = c.measureText(L).width; if (m > tw * 0.98) fs = Math.min(fs, fs * tw * 0.98 / m); }
        const lh = th / lines.length;
        lines.forEach((L, i) => {
          const col = n.why && i === 0 ? PINK : (n.glow ? GRN : WHITE);
          text(c, col, fs, L, tx + (fn ? 0 : tw / 2), ty + lh * (i + 0.5), fn ? "left" : "center");
        });
      }
      c.shadowBlur = 0;
      // the hint layer: a gold star once she has done it, the key if she seems stuck
      const h = n.hint ? TU.hints[n.id] : null;
      if (h) {
        if (h.done) star(c, YEL, W - 16, 16, 12, "rgba(255,206,60,0.85)");
        else if (n.key) keycap(c, n.key, W - Math.max(H * 0.42, 40) - 8, H - Math.max(H * 0.36, 30) - 6, Math.max(H * 0.36, 30), clampN((h.stuck - 6) / 1.2, 0, 1));
      }
      if (n.why) text(c, PINK, Math.max(14, H * 0.13), "?" , W - 10, H * 0.14, "right");
    },
  };
  G.GFChalk = GFChalk;

  // ===========================================================================
  //  the director
  // ===========================================================================
  const TU = {
    active: false, st: null, lvl: null,
    clock: 720, lastT: 0, elapsed: 0, bell: false, late: false, recessT: 0,
    deaths: 0, cause: "", whys: new Map(), hints: Object.create(null), did: new Set(),
    pa: [], paDone: new Set(), caption: null, title: 0, toast: null,
    exam: null, report: null, notebook: false, pausedBy: null, sneakT: 0, started: false,
    headlamp0: null,
  };
  G.GFTutorial = TU;

  const HINT_WORDS = { run: "RUN", crouch: "GET SMALL", jump: "JUMP", sneak: "SNEAK", takedown: "SNEAK BEHIND",
    quiet_shot: "QUIET HAND", loud_shot: "LOUD HAND", breach: "BREAK A WALL", reload: "RELOAD", lamp: "LAMP",
    venom: "MAKE IT SLOW", mount: "DRIVE" };

  function reset(lvl) {
    const st = lvl && lvl.studio;
    TU.active = !!(st && st.exam);
    if (!TU.active) { TU.report = null; return; }
    TU.lvl = lvl; TU.st = st;
    TU.clock = st.recess_seconds || 720; TU.lastT = LIVE.time; TU.elapsed = 0;
    TU.bell = false; TU.late = false; TU.recessT = 0; TU.deaths = 0; TU.cause = "";
    TU.whys = new Map(); TU.did = new Set(); TU.hints = Object.create(null);
    for (const n of st.notes || []) if (n.hint) TU.hints[n.id] = { stuck: 0, done: false, hint: n.hint };
    TU.pa = st.pa || []; TU.paDone = new Set(); TU.caption = null; TU.title = 6.5; TU.toast = null;
    TU.exam = null; TU.report = null; TU.notebook = false; TU.sneakT = 0; TU.started = false;
    TU.headlamp0 = LIVE.headlamp;
    unpause();
  }

  // ---- sound: the school's bell system (synthesised; no samples) ----
  function audioOut() {
    if (typeof AUD === "undefined" || !AUD.ctx || AUD.muted) return null;
    const out = AUD.engine && AUD.engine.sfx && AUD.engine.sfx.connect ? AUD.engine.sfx : AUD.ctx.destination;
    return { ctx: AUD.ctx, out };
  }
  function tone(o, f, t0, dur, amp, type) {
    const osc = o.ctx.createOscillator(), g = o.ctx.createGain();
    osc.type = type || "sine"; osc.frequency.value = f;
    g.gain.setValueAtTime(0.0001, t0);
    g.gain.exponentialRampToValueAtTime(amp, t0 + 0.012);
    g.gain.exponentialRampToValueAtTime(0.0001, t0 + dur);
    osc.connect(g); g.connect(o.out);
    osc.start(t0); osc.stop(t0 + dur + 0.05);
  }
  function chime() {       // the PA's two-note ding-dong
    const o = audioOut(); if (!o) return;
    const t = o.ctx.currentTime + 0.02;
    tone(o, 784, t, 0.9, 0.14); tone(o, 1568, t, 0.5, 0.03);
    tone(o, 622, t + 0.42, 1.1, 0.14); tone(o, 1244, t + 0.42, 0.6, 0.03);
  }
  function ping(hi) {      // a gold star / a quiz tick
    const o = audioOut(); if (!o) return;
    const t = o.ctx.currentTime + 0.01;
    tone(o, hi ? 1760 : 1320, t, 0.35, 0.08); tone(o, hi ? 2637 : 1976, t + 0.07, 0.4, 0.05);
  }
  function schoolBell(secs) {   // an electric bell: a hammer on a gong, 18 strikes a second
    const o = audioOut(); if (!o) return;
    const ctx = o.ctx, t0 = ctx.currentTime + 0.03, dur = secs || 2.6;
    const g = ctx.createGain(); g.gain.value = 0.0001; g.connect(o.out);
    for (const [r, a] of [[1, 0.5], [2.41, 0.32], [3.86, 0.2], [5.44, 0.12]]) {
      const osc = ctx.createOscillator(), og = ctx.createGain();
      osc.type = "sine"; osc.frequency.value = 1180 * r; og.gain.value = a;
      osc.connect(og); og.connect(g); osc.start(t0); osc.stop(t0 + dur + 0.6);
    }
    for (let i = 0; i < dur * 18; i++) {
      const t = t0 + i / 18;
      g.gain.setValueAtTime(0.16, t);
      g.gain.exponentialRampToValueAtTime(0.05, t + 0.05);
    }
    g.gain.setValueAtTime(0.12, t0 + dur);
    g.gain.exponentialRampToValueAtTime(0.0001, t0 + dur + 0.55);
  }

  function say(text) { TU.caption = { text, t: 0, life: Math.max(5, text.length / 12 + 2.5) }; chime(); }
  function smallToast(text, sub) { TU.toast = { text, sub: sub || "", life: 3.2 }; }

  function ring(late) {
    if (TU.bell) return;
    TU.bell = true; TU.late = !!late;
    schoolBell(2.8);
    for (const gt of TU.st.gates || []) if (gt.opens_on === "recess") LV.openGate(gt.box);
    LV.event("bell", late ? "THE BELL - LATE FOR RECESS" : "THE BELL - RECESS");
    if (late) say("RECESS HAS STARTED. THE YARD GATE IS OPEN.");
  }

  // ---- the pop quiz ----
  function startExam() {
    if (TU.exam || !TU.st.exam) return;
    const qs = TU.st.exam.questions || [];
    TU.exam = { t: 0, radio0: LIVE.radioCalls, atu0: LIVE.atuSpawned, open: 10,
                q: qs.map((q) => ({ id: q.id, text: q.q, skill: q.skill, state: "open", flash: 0 })) };
    if (LIVE.atuSpawned > 0) mark("cool", false);
  }
  function mark(id, pass) {
    const E = TU.exam;
    if (!E) return;
    const q = E.q.find((x) => x.id === id);
    if (!q || q.state !== "open") return;
    q.state = pass ? "pass" : "fail"; q.flash = 2.5;
    if (pass) ping(true);
    LV.event("quiz", (pass ? "QUIZ: " : "QUIZ MISSED: ") + q.text.toUpperCase());
  }
  function score() { return TU.exam ? TU.exam.q.filter((q) => q.state === "pass").length : 0; }
  function gradeFor(n) {
    for (const [min, label] of (TU.st.exam.grades || [])) if (n >= min) return label;
    return "";
  }
  function finish() {
    if (TU.report || !TU.exam) return;
    mark("unseen", LIVE.radioCalls === TU.exam.radio0);
    mark("silence", LIVE.radioCalls === TU.exam.radio0);
    mark("cool", LIVE.atuSpawned === 0);
    for (const q of TU.exam.q) if (q.state === "open") q.state = "fail";
    const n = score();
    const stars = Object.values(TU.hints).filter((h) => h.done).length;
    TU.report = { score: n, grade: gradeFor(n), time: TU.elapsed, late: TU.late, spare: TU.lateBy === undefined ? TU.spare : 0,
                  lateBy: TU.lateBy || 0, deaths: TU.deaths, whys: TU.whys.size, stars, starsMax: Object.keys(TU.hints).length,
                  kills: LIVE.kills, next: TU.st.next_level || "rainline", par: TU.st.par_seconds || 480 };
    schoolBell(1.6);
    LV.event("dismissal", "CLASS DISMISSED - " + TU.report.grade);
    pause("report");
    LV.emit("report", TU.report);
  }

  function pause(by) {
    if (TU.pausedBy) { TU.pausedBy = by; return; }
    TU.pausedBy = by;
    LIVE.paused = true;
    if (typeof document !== "undefined" && document.exitPointerLock && by === "report") { try { document.exitPointerLock(); } catch (e) { /* none held */ } }
  }
  function unpause() {
    if (!TU.pausedBy) return;
    TU.pausedBy = null;
    LIVE.paused = false;
    LIVE.input.dx = 0; LIVE.input.dy = 0;          // the mouse moved while the page was up
    LIVE.acc = 0;
  }

  // ---- per tick ----
  function noteDist(n, p) { return Math.hypot(n.pos[0] - p[0], n.pos[2] - p[2]); }
  function tick(dt) {
    if (!TU.active || TU.report) return;
    const P = LIVE.player;
    const wdt = Math.max(0, LIVE.time - TU.lastT);       // world clock: Venom slows recess too
    TU.lastT = LIVE.time;
    if (!TU.started) { TU.started = true; }
    TU.elapsed += wdt;
    if (!TU.bell) {
      TU.clock -= wdt;
      if (TU.clock <= 0) { TU.lateBy = 0; ring(true); }
    } else {
      TU.recessT += wdt;
      if (TU.late && TU.lateBy !== undefined && !LV.inside("recess_yard") && !TU.exam) TU.lateBy += wdt;
    }
    TU.title = Math.max(0, TU.title - dt);
    // the PA schedule
    TU.pa.forEach((p, i) => {
      if (TU.paDone.has(i)) return;
      if ((p.at !== undefined && TU.elapsed >= p.at) || (p.left !== undefined && !TU.bell && TU.clock <= p.left)) {
        TU.paDone.add(i); say(p.text);
      }
    });
    if (TU.caption) { TU.caption.t += dt; if (TU.caption.t > TU.caption.life) TU.caption = null; }
    if (TU.toast) { TU.toast.life -= dt; if (TU.toast.life <= 0) TU.toast = null; }
    // what she has done (the hints watch for these)
    if (!P.dead && !LIVE.mount) {
      const sp = Math.hypot(P.vel ? P.vel[0] : 0, P.vel ? P.vel[2] : 0);
      if (P.sprint) did("run");
      if (P.crouch) did("crouch");
      if (!P.grounded && P.vel && P.vel[1] > 0.8) did("jump");
      if (P.crouch && (sp > 0.25 || LIVE.input.k && (LIVE.input.k.w || LIVE.input.k.a || LIVE.input.k.s || LIVE.input.k.d))) { TU.sneakT += dt; if (TU.sneakT > 1.5) did("sneak"); }
      for (const side of ["left", "right"]) if (LIVE.weapons[side].reload > 0) did("reload");
      if (LIVE.headlamp !== TU.headlamp0) did("lamp");
      if (LIVE.venom && LIVE.venom.active) did("venom");
    }
    if (LIVE.lastShotT !== undefined && LIVE.lastShotT !== TU.lastShot) {
      TU.lastShot = LIVE.lastShotT;
      const side = LIVE.lastShotSide === "r" ? "right" : "left";
      const id = LIVE.weapons[side].id;
      if (id === "9mm-suppressed") did("quiet_shot");
      else if (id === "12ga-breacher" || id === "40mm-gl") did("loud_shot");
    }
    // stuck timers: in a doodle's spot, not doing its thing
    for (const n of TU.st.notes || []) {
      const h = TU.hints[n.id];
      if (!h || h.done) continue;
      let here;
      if (n.zone) here = LV.inside(n.zone);
      else if (n.zone_agent) {
        const a = LIVE.agents.find((x) => x.name === n.zone_agent && !x.dead);
        here = !!a && Math.hypot(a.pos[0] - P.pos[0], a.pos[2] - P.pos[2]) < 9 && Math.abs(a.pos[1] - P.pos[1]) < 1.5;
      } else here = noteDist(n, P.pos) < 6 && Math.abs(n.pos[1] - P.pos[1] - 1.4) < 2.4;
      if (here && !P.dead) h.stuck += dt;
    }
    // exam bookkeeping that is positional
    if (TU.exam) {
      TU.exam.t += dt;
      for (const q of TU.exam.q) q.flash = Math.max(0, q.flash - dt);
      if (P.pos[0] > 20.4 && P.pos[0] < 39.6 && P.pos[2] > 34.4 && P.pos[2] < 45.6 && P.pos[1] < 3 && !LIVE.mount) mark("breach", true);
    }
  }
  function did(what) {
    if (TU.did.has(what)) return;
    TU.did.add(what);
    let any = false;
    for (const id in TU.hints) if (TU.hints[id].hint === what && !TU.hints[id].done) { TU.hints[id].done = true; any = true; }
    if (any) ping(false);
  }

  // ---- events ----
  LV.on("load", (lvl) => { if (!lvl) { TU.active = false; unpause(); } });
  LV.on("reset", (lvl) => reset(lvl));
  LV.on("tick", tick);
  LV.on("volume", (id) => {
    if (!TU.active) return;
    TU.pa.forEach((p, i) => { if (!TU.paDone.has(i) && p.on === id) { TU.paDone.add(i); say(p.text); } });
    if (id === (TU.st.exam && TU.st.exam.start_on)) {
      if (!TU.bell) { TU.spare = TU.clock; ring(false); }
      startExam();
    }
    if (id === "v_depot" && TU.exam && LIVE.radioCalls === TU.exam.radio0) mark("unseen", true);
    if (id === "dismissal") finish();
  });
  LV.on("death", () => {
    if (!TU.active) return;
    TU.deaths++;
    const P = LIVE.player;
    TU.cause = P.pos[1] < -6 ? "fell" : "seen";
    if (!TU.bell) TU.clock -= 30;
    TU.detention = 0;
  });
  LV.on("respawn", () => { TU.detention = null; });
  LV.on("takedown", () => { did("takedown"); mark("ghost", true); });
  LV.on("kill", (k) => {
    if (!TU.exam || !k) return;
    if (k.agent && k.agent.name === "hall_monitor") mark("armor", true);
    if ((k.venomKills || 0) >= 2 && LIVE.venom && LIVE.venom.active) mark("venom", true);
  });
  LV.on("collapse", (e) => { if (e && e.graph === "water_tower") mark("gravity", true); });
  LV.on("destroy", (e) => {
    if (!TU.active || !e || !e.box) return;
    const nm = e.box.name || "";
    if (nm === "breach_wall" || nm === "garage_breach") did("breach");
    if (nm === "exam_gate") mark("wheels", !!e.mounted || !!(LV.flags.lastHeavyHit && LV.flags.lastHeavyHit.mounted));
  });
  LV.on("pickup", (p) => { if (p && p.id === "principal_file") mark("bookworm", true); });
  LV.on("mount", () => did("mount"));
  LV.on("alarm", () => { if (TU.exam) { mark("unseen", false); mark("silence", false); } });
  LV.on("atu", () => mark("cool", false));
  LV.on("note_seen", (n) => {
    if (!TU.active || !n.why || TU.whys.has(n.why)) return;
    TU.whys.set(n.why, n);
    smallToast("WHY #" + n.why + " - IN YOUR NOTEBOOK", "TAB");
    ping(false);
  });

  // ===========================================================================
  //  HUD
  // ===========================================================================
  function paper(c, x, y, w, h, sc) {
    c.fillStyle = "rgba(246,240,222,0.97)";
    c.fillRect(x, y, w, h);
    c.strokeStyle = "rgba(120,170,220,0.45)"; c.lineWidth = 1;
    for (let yy = y + 44 * sc; yy < y + h - 8; yy += 24 * sc) { c.beginPath(); c.moveTo(x + 8, yy); c.lineTo(x + w - 8, yy); c.stroke(); }
    c.strokeStyle = "rgba(220,90,90,0.5)";
    c.beginPath(); c.moveTo(x + 46 * sc, y + 4); c.lineTo(x + 46 * sc, y + h - 4); c.stroke();
    c.shadowBlur = 0;
  }
  function ink(c, str, x, y, size, col, align) {
    c.font = `700 ${Math.round(size)}px ${KID}`;
    c.fillStyle = col || "rgba(30,40,70,0.95)";
    c.textAlign = align || "left"; c.textBaseline = "middle";
    c.fillText(str, x, y);
  }
  function hudFont(c, size, w) { c.font = `${w || 700} ${Math.round(size)}px ${KID}`; }

  // The studio's DOM chrome (top bar, AgentCity panel, help bar) sits over the viewport: the
  // tutorial HUD lays itself out in what is left, measured from the page every half second.
  const SAFE = { at: -1, w: 0, h: 0, r: null };
  function safeRect(w, h) {
    const now = typeof performance !== "undefined" ? performance.now() : 0;
    if (SAFE.r && SAFE.w === w && SAFE.h === h && now - SAFE.at < 500) return SAFE.r;
    const r = { x0: 0, y0: 0, x1: w, y1: h };
    try {
      const doc = typeof document !== "undefined" ? document : null;
      const hud = doc && doc.getElementById && doc.getElementById("hud");
      const hb = hud && hud.getBoundingClientRect && hud.getBoundingClientRect();
      if (hb && hb.width > 0 && hb.height > 0) {
        const kx = w / hb.width, ky = h / hb.height;
        const box = (id) => {
          const e = doc.getElementById(id);
          if (!e || !e.getBoundingClientRect) return null;
          const cs = typeof getComputedStyle === "function" ? getComputedStyle(e) : null;
          if (cs && (cs.display === "none" || cs.visibility === "hidden")) return null;
          const b = e.getBoundingClientRect();
          return b && b.width > 0 && b.height > 0 ? b : null;
        };
        const top = box("top"), right = box("right"), bot = box("bottom");
        if (top && top.top - hb.top < hb.height * 0.2) r.y0 = Math.max(r.y0, (top.bottom - hb.top) * ky);
        if (right && right.left - hb.left > hb.width * 0.5) r.x1 = Math.min(r.x1, (right.left - hb.left) * kx);
        if (bot && bot.top - hb.top > hb.height * 0.6) r.y1 = Math.min(r.y1, (bot.top - hb.top) * ky);
      }
    } catch (e) { /* headless: the whole canvas */ }
    SAFE.at = now; SAFE.w = w; SAFE.h = h; SAFE.r = r;
    return r;
  }

  function drawClock(c, w, h, sc) {
    const S0 = safeRect(w, h), cx = w / 2, y = S0.y0 + 24 * sc;
    let label, col = "rgba(242,240,230,0.95)";
    if (!TU.bell) {
      label = "RECESS IN " + mmss(Math.max(0, TU.clock));
      if (TU.clock < 60) col = (Math.floor(LIVE.time * 2) % 2) ? "rgba(255,110,96,1)" : "rgba(255,200,190,1)";
    } else if (!TU.exam) label = TU.late ? "RECESS - YOU ARE LATE" : "RECESS!";
    else label = "POP QUIZ  " + score() + "/10";
    hudFont(c, 20 * sc);
    const tw = c.measureText(label).width;
    c.fillStyle = "rgba(14,22,18,0.55)";
    c.fillRect(cx - tw / 2 - 40 * sc, y - 17 * sc, tw + 60 * sc, 34 * sc);
    // the little bell
    c.save(); c.translate(cx - tw / 2 - 22 * sc, y); c.scale(sc, sc);
    c.strokeStyle = TU.bell ? "rgba(255,226,92,1)" : col; c.lineWidth = 2;
    c.beginPath(); c.moveTo(-8, 6); c.quadraticCurveTo(-8, -9, 0, -9); c.quadraticCurveTo(8, -9, 8, 6); c.closePath(); c.stroke();
    c.beginPath(); c.arc(0, 8, 2, 0, 7); c.stroke();
    if (TU.bell && TU.recessT < 3) { const k = Math.sin(TU.recessT * 40) * 3; c.beginPath(); c.moveTo(-12 + k, -4); c.lineTo(-15 + k, -8); c.moveTo(12 + k, -4); c.lineTo(15 + k, -8); c.stroke(); }
    c.restore();
    c.fillStyle = col; c.textAlign = "left"; c.textBaseline = "middle";
    c.fillText(label, cx - tw / 2 + 2 * sc, y + 1);
    if (TU.exam) { hudFont(c, 11 * sc, 400); c.fillStyle = "rgba(220,230,240,.7)"; c.textAlign = "center"; c.fillText("TAB  QUESTIONS", cx, y + 26 * sc); }
  }
  function drawCaption(c, w, h, sc) {
    const C = TU.caption; if (!C) return;
    const shown = C.text.slice(0, Math.floor(C.t * 38));
    const a = clampN(Math.min(C.t * 4, (C.life - C.t) * 2), 0, 1);
    c.globalAlpha = a;
    hudFont(c, 15 * sc, 700);
    const y = safeRect(w, h).y0 + 70 * sc, tw = c.measureText(C.text).width;
    c.fillStyle = "rgba(0,0,0,.5)"; c.fillRect(w / 2 - tw / 2 - 40 * sc, y - 14 * sc, tw + 56 * sc, 28 * sc);
    // a speaker horn
    c.save(); c.translate(w / 2 - tw / 2 - 24 * sc, y); c.scale(sc, sc);
    c.fillStyle = "rgba(255,226,140,1)";
    c.beginPath(); c.moveTo(-6, -3); c.lineTo(-2, -3); c.lineTo(6, -9); c.lineTo(6, 9); c.lineTo(-2, 3); c.lineTo(-6, 3); c.closePath(); c.fill();
    c.restore();
    c.fillStyle = "rgba(255,236,190,1)"; c.textAlign = "left"; c.textBaseline = "middle";
    c.fillText(shown, w / 2 - tw / 2, y + 1);
    c.globalAlpha = 1;
  }
  function drawTitle(c, w, h, sc) {
    if (TU.title <= 0) return;
    const a = clampN(Math.min((6.5 - TU.title) * 2, TU.title), 0, 1);
    c.globalAlpha = a;
    c.textAlign = "center"; c.textBaseline = "middle";
    // centred in the viewport the studio panels leave, below the toast column (the first WHY lands
    // while the title is still up)
    const S0 = safeRect(w, h), cx = (S0.x0 + S0.x1) / 2, ty = Math.max(h * 0.3, S0.y0 + 178 * sc);
    hudFont(c, 40 * sc);
    c.fillStyle = "rgba(0,0,0,.35)"; c.fillText(TU.st.title || "LEVEL 1", cx + 2, ty + 2);
    c.fillStyle = "rgba(246,242,228,1)"; c.fillText(TU.st.title || "LEVEL 1", cx, ty);
    hudFont(c, 15 * sc, 400);
    c.fillStyle = "rgba(220,226,232,.9)"; c.fillText(TU.st.subtitle || "", cx, ty + 36 * sc);
    c.globalAlpha = 1;
  }
  function drawToast(c, w, h, sc) {
    const T = TU.toast; if (!T) return;
    c.globalAlpha = clampN(Math.min(T.life * 2, (3.2 - T.life) * 4), 0, 1);
    // right-hand column of the free viewport, under the clock and the PA line (never over them)
    const S0 = safeRect(w, h), x = Math.max(S0.x0 + 16 * sc, S0.x1 - 316 * sc), y = S0.y0 + 98 * sc;
    c.fillStyle = "rgba(246,240,222,.95)"; c.fillRect(x, y, 300 * sc, 46 * sc);
    ink(c, T.text, x + 14 * sc, y + 18 * sc, 14 * sc);
    if (T.sub) { c.font = `700 ${Math.round(12 * sc)}px ${KID}`; ink(c, T.sub, x + 14 * sc, y + 35 * sc, 12 * sc, "rgba(190,60,60,.95)"); }
    c.globalAlpha = 1;
  }
  function drawQuizMini(c, w, h, sc) {
    const E = TU.exam; if (!E || TU.notebook) return;
    const show = E.t < 10;                        // the questions sit open for the first 10 s
    const flashing = E.q.filter((q) => q.flash > 0);
    const list = show ? E.q : flashing;
    if (!list.length) return;
    const S0 = safeRect(w, h), x = Math.max(S0.x0 + 16 * sc, S0.x1 - 316 * sc), y = S0.y0 + 156 * sc, rh = 22 * sc;
    paper(c, x, y, 300 * sc, (list.length * rh) + 40 * sc, sc);
    ink(c, "POP QUIZ", x + 56 * sc, y + 20 * sc, 15 * sc, "rgba(190,40,40,.95)");
    list.forEach((q, i) => {
      const yy = y + 44 * sc + i * rh;
      const mk = q.state === "pass" ? "✓" : q.state === "fail" ? "✗" : "○";
      ink(c, mk, x + 22 * sc, yy, 15 * sc, q.state === "pass" ? "rgba(30,140,60,1)" : q.state === "fail" ? "rgba(200,40,40,1)" : "rgba(60,70,90,.7)");
      ink(c, q.text, x + 56 * sc, yy, 12 * sc);
    });
  }
  function drawNotebook(c, w, h, sc) {
    if (!TU.notebook) return;
    c.fillStyle = "rgba(0,0,0,.45)"; c.fillRect(0, 0, w, h);
    const pw = Math.min(980 * sc, w - 40), ph = Math.min(520 * sc, h - 40);
    const x = (w - pw) / 2, y = (h - ph) / 2, half = pw / 2;
    paper(c, x, y, half - 4, ph, sc); paper(c, x + half + 4, y, half - 4, ph, sc);
    ink(c, "MY NOTEBOOK - THE 5 WHYS", x + 56 * sc, y + 22 * sc, 17 * sc, "rgba(190,40,40,.95)");
    const ORDER = [1, 2, 3, 4, 5];
    let yy = y + 60 * sc;
    for (const k of ORDER) {
      const n = TU.whys.get(k);
      if (n) {
        ink(c, k + ". " + n.lines[0], x + 56 * sc, yy, 14 * sc, "rgba(180,40,90,1)");
        for (const L of n.lines.slice(1)) { yy += 22 * sc; ink(c, "   " + L, x + 56 * sc, yy, 13 * sc); }
      } else {
        ink(c, k + ". ? ? ?   (it is drawn on a wall somewhere)", x + 56 * sc, yy, 13 * sc, "rgba(90,100,120,.6)");
      }
      yy += 34 * sc;
      if (k < 5 && n && TU.whys.get(k + 1)) { ink(c, "↓ and that is why...", x + 72 * sc, yy - 14 * sc, 11 * sc, "rgba(90,100,120,.75)"); }
    }
    const rx = x + half + 4;
    if (TU.exam) {
      ink(c, "POP QUIZ  " + score() + " / 10", rx + 56 * sc, y + 22 * sc, 17 * sc, "rgba(190,40,40,.95)");
      TU.exam.q.forEach((q, i) => {
        const y2 = y + 60 * sc + i * 24 * sc;
        const mk = q.state === "pass" ? "✓" : q.state === "fail" ? "✗" : "○";
        ink(c, mk, rx + 24 * sc, y2, 15 * sc, q.state === "pass" ? "rgba(30,140,60,1)" : q.state === "fail" ? "rgba(200,40,40,1)" : "rgba(60,70,90,.7)");
        ink(c, q.text, rx + 56 * sc, y2, 13 * sc);
      });
    } else {
      ink(c, "GOLD STARS", rx + 56 * sc, y + 22 * sc, 17 * sc, "rgba(190,40,40,.95)");
      const ids = Object.keys(TU.hints);
      ids.forEach((id, i) => {
        const hh = TU.hints[id];
        const y2 = y + 60 * sc + i * 24 * sc;
        ink(c, hh.done ? "★" : "☆", rx + 24 * sc, y2, 16 * sc, hh.done ? "rgba(220,160,20,1)" : "rgba(90,100,120,.55)");
        ink(c, HINT_WORDS[hh.hint] || hh.hint.toUpperCase(), rx + 56 * sc, y2, 13 * sc, hh.done ? undefined : "rgba(90,100,120,.6)");
      });
    }
    ink(c, "RECESS IN " + (TU.bell ? "-" : mmss(Math.max(0, TU.clock))) + "   ·   DETENTIONS " + TU.deaths, rx + 56 * sc, y + ph - 24 * sc, 12 * sc, "rgba(90,100,120,.9)");
    ink(c, "TAB  CLOSE", x + pw - 20 * sc, y + ph - 24 * sc, 12 * sc, "rgba(90,100,120,.9)", "right");
  }
  function drawDetention(c, w, h, sc) {
    if (TU.detention === null || TU.detention === undefined || !LIVE.player.dead) return;
    TU.detention += 1 / 60;
    const bw = 560 * sc, bh = 250 * sc, x = (w - bw) / 2, y = (h - bh) / 2 - 20 * sc;
    c.fillStyle = "rgba(92,62,36,1)"; c.fillRect(x - 10 * sc, y - 10 * sc, bw + 20 * sc, bh + 20 * sc);
    c.fillStyle = "rgba(28,48,38,1)"; c.fillRect(x, y, bw, bh);
    c.textAlign = "center"; c.textBaseline = "middle";
    hudFont(c, 40 * sc); c.fillStyle = "rgba(240,238,228,.95)"; c.fillText("DETENTION", w / 2, y + 42 * sc);
    hudFont(c, 16 * sc); c.fillStyle = "rgba(255,150,190,.95)";
    c.fillText(TU.bell ? "BACK TO THE LAST BELL STOP" : "- 0:30 OF RECESS", w / 2, y + 80 * sc);
    const lines = TU.cause === "fell" ? "I WILL LOOK BEFORE I LEAP." : "I WILL NOT GET SEEN.";
    const n = Math.min(4, Math.floor(TU.detention * 2.2) + 1);
    hudFont(c, 14 * sc, 400); c.fillStyle = "rgba(240,238,228,.8)";
    for (let i = 0; i < n; i++) {
      const s = i === n - 1 ? lines.slice(0, Math.floor(((TU.detention * 2.2) % 1) * lines.length) + 1) : lines;
      c.fillText(s, w / 2, y + 116 * sc + i * 24 * sc);
    }
    hudFont(c, 12 * sc, 400); c.fillStyle = "rgba(200,214,229,.8)";
    c.fillText("R  BACK TO CLASS", w / 2, y + bh - 16 * sc);
    c.textAlign = "left";
  }
  function drawReport(c, w, h, sc) {
    const R = TU.report; if (!R) return;
    c.fillStyle = "rgba(0,0,0,.6)"; c.fillRect(0, 0, w, h);
    const pw = Math.min(720 * sc, w - 40), ph = Math.min(600 * sc, h - 30);
    const x = (w - pw) / 2, y = (h - ph) / 2;
    paper(c, x, y, pw, ph, sc);
    ink(c, "P.S. 19 REPORT CARD", x + 56 * sc, y + 24 * sc, 22 * sc, "rgba(30,40,70,1)");
    ink(c, "SUBJECT: K.R.H.   ·   LEVEL 1 - RECESS RUSH", x + 56 * sc, y + 50 * sc, 12 * sc, "rgba(90,100,120,1)");
    let yy = y + 84 * sc;
    const row = (k, v, col) => { ink(c, k, x + 56 * sc, yy, 14 * sc); ink(c, v, x + pw - 30 * sc, yy, 14 * sc, col, "right"); yy += 26 * sc; };
    row("RECESS", R.late ? "LATE" : "ON TIME (" + mmss(R.spare || 0) + " TO SPARE)", R.late ? "rgba(200,40,40,1)" : "rgba(30,140,60,1)");
    row("TIME", mmss(R.time) + "   (PAR " + mmss(R.par) + ")", R.time <= R.par ? "rgba(30,140,60,1)" : undefined);
    row("DETENTIONS", String(R.deaths), R.deaths ? "rgba(200,40,40,1)" : "rgba(30,140,60,1)");
    row("WHYS IN THE NOTEBOOK", R.whys + " / 5");
    row("GOLD STARS", R.stars + " / " + R.starsMax);
    yy += 6 * sc;
    ink(c, "POP QUIZ", x + 56 * sc, yy, 15 * sc, "rgba(190,40,40,1)"); yy += 24 * sc;
    const col2 = x + pw / 2 + 10 * sc;
    TU.exam.q.forEach((q, i) => {
      const cx = i < 5 ? x + 56 * sc : col2, cy = yy + (i % 5) * 22 * sc;
      ink(c, q.state === "pass" ? "✓" : "✗", cx - 22 * sc, cy, 14 * sc, q.state === "pass" ? "rgba(30,140,60,1)" : "rgba(200,40,40,1)");
      ink(c, q.text, cx, cy, 11.5 * sc);
    });
    yy += 5 * 22 * sc + 22 * sc;
    ink(c, R.score + " / 10", x + 56 * sc, yy + 6 * sc, 22 * sc, "rgba(30,40,70,1)");
    ink(c, R.grade, x + pw - 30 * sc, yy + 6 * sc, 26 * sc, "rgba(200,30,30,1)", "right");
    ink(c, "ENTER  NEXT: " + String(R.next).toUpperCase() + "      T  RETAKE LEVEL 1", x + pw / 2, y + ph - 22 * sc, 13 * sc, "rgba(60,70,90,1)", "center");
  }

  LV.hud.push((c, w, h, sc) => {
    if (!TU.active) return;
    drawClock(c, w, h, sc);
    drawCaption(c, w, h, sc);
    drawTitle(c, w, h, sc);
    drawToast(c, w, h, sc);
    drawQuizMini(c, w, h, sc);
    drawDetention(c, w, h, sc);
    drawNotebook(c, w, h, sc);
    drawReport(c, w, h, sc);
  });

  // ===========================================================================
  //  input: Tab notebook, Enter / T on the report card
  // ===========================================================================
  function toggleNotebook(v) {
    if (!TU.active || TU.report) return false;
    TU.notebook = v === undefined ? !TU.notebook : !!v;
    if (TU.notebook) pause("notebook"); else if (TU.pausedBy === "notebook") unpause();
    return TU.notebook;
  }
  function continueOn() {
    if (!TU.report) return false;
    const next = TU.report.next;
    TU.report = null; unpause();
    LV.load(next);
    return true;
  }
  function retake() {
    if (!TU.active) return false;
    const id = TU.lvl.id;
    TU.report = null; unpause();
    LV.load(id);
    return true;
  }
  if (typeof window !== "undefined" && typeof window.addEventListener === "function") {
    window.addEventListener("keydown", (e) => {
      if (!TU.active || !LIVE.on || (typeof DEV !== "undefined" && DEV.open)) return;
      if (typeof BOOTGATE !== "undefined" && BOOTGATE.shown) return;
      if (e.key === "Tab") { toggleNotebook(); if (e.preventDefault) e.preventDefault(); return; }
      if (TU.report) {
        if (e.key === "Enter" || e.key === " ") { continueOn(); if (e.preventDefault) e.preventDefault(); }
        else if ((e.key || "").toLowerCase() === "t") { retake(); if (e.preventDefault) e.preventDefault(); }
      }
    });
  }

  // ===========================================================================
  //  API (headless gates)
  // ===========================================================================
  const api = {
    state: () => ({
      active: TU.active, clock: TU.clock, bell: TU.bell, late: TU.late, elapsed: TU.elapsed, deaths: TU.deaths,
      whys: Array.from(TU.whys.keys()), did: Array.from(TU.did),
      hints: Object.fromEntries(Object.entries(TU.hints).map(([k, v]) => [k, { done: v.done, stuck: v.stuck }])),
      exam: TU.exam ? { score: score(), q: TU.exam.q.map((q) => ({ id: q.id, state: q.state })) } : null,
      report: TU.report, caption: TU.caption ? TU.caption.text : null, notebook: TU.notebook,
    }),
    notebook: toggleNotebook, continueOn, retake, ring: () => ring(false), finish, director: TU,
    // where the HUD puts its pieces on a w x h canvas (CSS chrome measured from the page)
    layout: (w, h, sc) => {
      const S0 = safeRect(w, h), k = sc || 1, tx = Math.max(S0.x0 + 16 * k, S0.x1 - 316 * k);
      return { safe: Object.assign({}, S0), clockY: S0.y0 + 24 * k, captionY: S0.y0 + 70 * k,
        toast: { x: tx, y: S0.y0 + 98 * k, w: 300 * k, h: 46 * k }, quiz: { x: tx, y: S0.y0 + 156 * k, w: 300 * k },
        title: { x: (S0.x0 + S0.x1) / 2, y: Math.max(h * 0.3, S0.y0 + 178 * k), half: 22 * k } };
    },
  };
  if (typeof window !== "undefined" && window.__studio) window.__studio.tutorial = api;
  G.__gfTutorialApi = api;

  // the level runtime may already have loaded Level 1 before this script ran
  if (LV.active && !LV.suspended) reset(LV.active);
})();
