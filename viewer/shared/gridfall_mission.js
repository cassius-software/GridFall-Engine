// ===========================================================================
//  viewer/shared/gridfall_mission.js - the campaign mission director (Levels 3-6)
//
//  Level 1 has its own director (gridfall_tutorial.js). This one runs every other
//  generated level: any loaded level whose `studio:` section has no `tutorial`
//  (or `exam`) key and whose mission has objectives - the campaign missions m2..m5
//  rebuilt as large levels by tools/levels/build_mN.py. Rainline (the studio's own
//  scene) and Level 1 never see it: every wrapper below falls straight through.
//
//  What it does, mirroring the C++ rules (tools/gridc/gridc.py, src/mission/
//  mission_runtime.hpp, src/sim/simulation.hpp, content/data/gameplay.cfg boss.*):
//
//    sheet      the mission's objectives with their `requires` chains, evaluated once
//               per 60 Hz tick in sheet order and unlocked afterwards, exactly as
//               MissionRuntime::tick does:
//                 reach_volume      Kira inside the volume. `max_heat`: the volume only
//                                   counts while the heat tier is at or below it (the
//                                   C++ rule). Standing in it too hot shows "LOSE THEM";
//                                   it completes once the heat bleeds off. In a campaign
//                                   mission the heat bleeds off faster once nobody has had
//                                   eyes on her for 6 s (the C++ evidence decays in ~1 s;
//                                   the studio's stars would take minutes).
//                 interact_volume   E or F inside the volume, held ~1 s (a tap latches it
//                                   for 1.2 s, so a pad button works too); same heat rule
//                 destroy_structure members of the named graph destroyed >= min_members
//                 collect_intel     Winters Files picked up in this mission >= count
//                 survive_ticks     world ticks (Venom stretches them) since it unlocked
//                 eliminate_target  the named agent is dead, whoever killed him
//                 execute_target    the named agent died to the CQC blade (a takedown
//                                   from behind or a blade kill / Venom execution)
//    traps      armed -> fuse (world ticks) -> fired, on alarm / intel / boss_alert /
//               boss_dead / volume: elite_guards and delta_strike squads at the portal
//               volume, lockdown_door (the box stands open until the trap seals it),
//               explosive (a rigged blast: structure, Kira, agents, plates), and
//               sheriff_cordon (the ending: Delta Squad surrounds her and makes the arrest)
//    factions   Delta Squad is a third side: Grid and Delta shoot each other on sight
//               inside 22 m (tracers, hits, kills), an agent busy with the other side
//               holds position and does not shoot Kira, and Delta hunts Kira too
//    bosses     PHANTOM: optical camouflage (nothing to see at rest, a shimmer on the
//               move), revealed 3 s by any hit or by Venom inside 6 m, hunts at 1.6x
//               towards a point behind her and ambushes with the blade for 30 HP;
//               RAPTOR: 650 HP behind plates - rounds do 10 % until a blast, a falling
//               member or a Venom-dosed blade finisher shears them; WINTERS: gunfire never
//               takes him below 1 HP, the blade from the front is turned (his guards close
//               in), from behind on an unaware General it kills. PHANTOM and RAPTOR throw
//               off a blade without Venom (20 HP). A boss health bar shows while engaged.
//    hud        briefing card (studio.title / subtitle / briefing), the objective sheet
//               top right of the free viewport (the tutorial's safeRect idea), a waypoint
//               marker, interact prompt, trap countdowns, boss bars, the death reason,
//               toasts, and the mission complete card (time, kills, alarms, heat, files,
//               grade): Enter continues to studio.next_level, T or R retries
//    levels     M opens a level select anywhere in PLAY LIVE (Level 1, Rainline and
//               every packed campaign level); #level=<id> still picks the boot level
//
//  Inlined after gridfall_tutorial.js by scripts/pack_viewer.py; wraps the studio's
//  functions through globalThis the same way gridfall_level.js does. Test API:
//  window.__studio.mission (tools/ci/check_missions.js drives it headless).
//
//  Clean-room: written from scratch for this engine.
// ===========================================================================
(function () {
  "use strict";
  const G = globalThis;
  const LV = G.GFLevel;
  if (!LV || typeof LIVE === "undefined" || typeof S === "undefined") return;
  const DATA = (typeof window !== "undefined" && window.__GRIDFALL_LEVELS__) || G.__GRIDFALL_LEVELS__ || null;

  // content/data/gameplay.cfg (boss.*, trap.*, delta.*) - the same numbers the C++ reads
  const TUNE = {
    phantomReach: 1.5, phantomStrike: 30, phantomStrikeCd: 120, phantomReveal: 180, phantomVenomReveal: 6.0,
    phantomSprint: 1.6, phantomFlank: 1.1,
    raptorPlated: 0.1, raptorStrip: 120, raptorFinisher: 150, raptorDebris: 1.5, raptorSpeed: 0.85,
    cqcCounter: 20, wintersGun: 0.5,
    hazardKira: 0.02, hazardAgent: 0.06,
    eliteHp: 160, reaperHp: 320, deltaHp: 140, factionRange: 22,
    interactSecs: 1.0, outroSecs: 2.4, arrestSecs: 6.0, titleSecs: 9.0,
  };
  const BOSS_NAMES = { phantom: "PHANTOM", raptor: "RAPTOR", winters: "GENERAL BENTLEY WINTERS", reaper: 'DANTE "REAPER" RIVERSIDE' };
  const KIT_IDS = { suppressed_9mm: "9mm-suppressed", carbine_800: "smg-9", breacher_12ga: "12ga-breacher",
    grenade_40mm: "40mm-gl", cqc_blade: "cqc-blade" };

  const clampN = (v, a, b) => (v < a ? a : v > b ? b : v);
  const fin = (v, d) => (typeof v === "number" && Number.isFinite(v) ? v : d);
  const mmss = (s) => { const t = Math.max(0, Math.round(s)); return Math.floor(t / 60) + ":" + String(t % 60).padStart(2, "0"); };
  const human = (id) => String(id || "").replace(/^(v|vol|portal|lz)_/, "").replace(/_/g, " ").toUpperCase();
  const distXZ = (a, b) => Math.hypot(a[0] - b[0], a[2] - b[2]);
  const heatTier = () => clampN(Math.floor(LIVE.heat || 0), 0, 6);
  const stars = (n) => "★".repeat(clampN(n, 0, 6)) + "☆".repeat(6 - clampN(n, 0, 6));

  const MD = {
    active: false, lvl: null, st: null, obj: [], byId: new Map(), traps: [], graphs: new Map(),
    elapsed: 0, lastT: 0, title: 0, outro: -1, card: null, arrest: null, complete: false,
    ia: null, prompt: "", lastHurt: null, deathReason: null, unseenT: 0, bannerT: 0,
    stats: null, pausedBy: null, sel: { open: false, index: 0, prevPaused: false, note: "" },
    fscan: 0, alarm: false, radio0: 0,
  };
  G.GFMission = MD;
  const on = () => MD.active && LV.active !== null && !LV.suspended;

  // ===========================================================================
  //  agents: team, boss kind, the director's per-agent state
  // ===========================================================================
  function annotate(a, src) {
    if (a.md) return a.md;
    const role = a.role || (src && src.role) || "guard";
    const boss = role === "phantom" || role === "raptor" || role === "winters" ? role : null;
    let team = (src && src.team) || a.team || (role === "reaper" ? "delta" : "grid");
    if (team === 2 || team === "2") team = "delta";
    if (team === 1 || team === "1") team = "grid";
    a.md = { team: String(team), boss, alerted: false, camo: boss === "phantom", reveal: 0, strikeCd: 0,
      plated: false, fcd: 0.3 + ((a.id * 37) % 10) / 12, ftarget: null, frozen: false, holdFire: false,
      lastPos: a.pos.slice(), speed: 0, lastHp: a.hp, engagedT: -99 };
    if (boss === "raptor") { a.md.plated = a.plates ? a.plates.length > 0 : true; a.armor = 0; }
    return a.md;
  }
  const agentNamed = (n) => LIVE.agents.find((a) => a.name === n) || null;
  const bosses = () => LIVE.agents.filter((a) => a.md && a.md.boss);
  const hostile = (a) => !a.dead && a.md && !a.md.frozen;

  function settleY(x, y, z) {
    const gh = G.groundHeight(x, z, 0.3, y + 0.5);
    return gh > -7 && gh > y - 3 ? gh : y;
  }
  function spawnAgent(o) {
    const p = o.pos;
    const y = settleY(p[0], p[1], p[2]);
    const id = 300 + LIVE.agents.length;
    const a = {
      id, name: o.name || (o.team + "_" + id), role: o.role || "rifleman", squad: o.squad || 7,
      pos: [p[0], y, p[2]], yaw: fin(o.yaw, 0), hp: o.hp, maxHp: o.hp, dead: false,
      state: o.state || "engage", alert: o.state === "patrol" ? 0 : 1, los: false, radio: 0,
      cd: rndRange(0.6, 1.4), wp: 0, atu: !!o.atu, hit: 0, dismembered: false, patrolT: 0,
      route: null, ri: 1, idle: true, yaw0: fin(o.yaw, 0), floorY: y, flashlight: false,
      armor: o.armor || 0, plates: null, boss: null, radioOp: false, mdSpawned: true,
    };
    LIVE.agents.push(a);
    LV.known.add(a);
    const m = annotate(a, { team: o.team, role: o.role });
    m.frozen = !!o.frozen; m.holdFire = !!o.holdFire;
    return a;
  }
  // ring_point (simulation.hpp): n of total around c at radius r; a blocked spot falls back to the centre
  function ringPoint(c, n, total, r) {
    if (total <= 1) return c.slice();
    const a = 6.2831853 * n / total;
    const p = [c[0] + Math.sin(a) * r, c[1], c[2] + Math.cos(a) * r];
    const y = settleY(p[0], p[1], p[2]);
    return G.boxOverlapAt(p[0], y + 0.45, p[2], 0.3, 1.2) ? c.slice() : p;
  }
  function volumeById(id) { return (LV.volumes || []).find((v) => v.id === id) || null; }

  // ===========================================================================
  //  reset: a level loaded (or retried)
  // ===========================================================================
  function isTutorial(st) { return !!(st && (st.tutorial || st.exam || st.director === false)); }
  function reset(lvl) {
    unpause();
    const st = lvl && lvl.studio;
    MD.active = !!(lvl && !isTutorial(st) && (lvl.objectives || []).length);
    MD.card = null; MD.arrest = null; MD.complete = false; MD.outro = -1; MD.ia = null;
    if (!MD.active) { MD.lvl = null; MD.st = null; MD.obj = []; MD.traps = []; return; }
    MD.lvl = lvl; MD.st = st;
    MD.elapsed = 0; MD.lastT = LIVE.time; MD.title = TUNE.titleSecs; MD.bannerT = 0;
    MD.lastHurt = null; MD.deathReason = null; MD.unseenT = 0; MD.prompt = ""; MD.fscan = 0;
    MD.alarm = false; MD.radio0 = LIVE.radioCalls;
    // liveReset zeroes LIVE.time but not the last shot's time stamp: left alone, the level runtime's
    // hearing would hear the previous level's last round on the first tick and alert everyone in 45 m
    if (LIVE.lastShotT !== undefined) LIVE.lastShotT = -99;
    MD.stats = { deaths: 0, takedowns: 0, peakHeat: 0, factionShots: { grid: 0, delta: 0 }, factionHits: 0,
      factionKills: 0, ambushes: 0, counters: 0, stripped: 0, deflections: 0, wintersHits: 0, trapsFired: 0,
      blasts: 0, lockdowns: 0, executions: 0, spawned: { grid: 0, delta: 0 } };
    // the objective sheet
    MD.obj = (lvl.objectives || []).map((o, i) => ({
      id: String(o.id || "objective_" + i), type: String(o.type || "reach_volume"), def: o,
      requires: (o.requires || []).map(String), state: "locked", progress: 0, activatedAt: 0, doneAt: -1,
      volume: o.volume || o.boundary_entity_target || "", target: o.target || "",
      need: o.type === "destroy_structure" ? fin(+o.min_members, 1) : o.type === "collect_intel" ? fin(+o.count, 1)
        : o.type === "survive_ticks" ? fin(+o.ticks, 600) : fin(+o.count, 1),
      maxHeat: o.max_heat === undefined || o.max_heat === null ? null : +o.max_heat,
      interacted: false, heatBlocked: false, inVol: false, forced: false,
    }));
    MD.byId = new Map(MD.obj.map((o) => [o.id, o]));
    for (const o of MD.obj) if (!o.requires.length) { o.state = "active"; o.activatedAt = LIVE.time; }
    // structural graphs: member boxes by graph name
    MD.graphs = new Map();
    for (const b of LV.recs) if (b.graph) { if (!MD.graphs.has(b.graph)) MD.graphs.set(b.graph, []); MD.graphs.get(b.graph).push(b); }
    // agents: team and boss from the mission roster (LIVE.agents is built from lvl.agents in order)
    LIVE.agents.forEach((a, i) => { delete a.md; annotate(a, (lvl.agents || [])[i]); liftOut(a); });
    // kit: a level without studio.kit starts with the mission's own loadout
    if (!st.kit && lvl.loadout && LV.kit) {
      const L = KIT_IDS[lvl.loadout.left], R = KIT_IDS[lvl.loadout.right];
      for (const [side, id] of [["left", L], ["right", R]]) {
        if (!id || typeof LIVE_WEAPONS === "undefined" || !LIVE_WEAPONS[id]) continue;
        LV.kit.unlocked.add(id); LV.kit.prev[side] = id;
        LIVE.weapons[side] = { id, ammo: LIVE_WEAPONS[id].mag, cooldown: 0, reload: 0, flash: 0, kick: 0 };
      }
    }
    // traps (lockdown doors stand open until their trap fires)
    const traps = lvl.traps || st.traps || [];
    MD.traps = traps.map((t, i) => ({ i, def: t, kind: String(t.kind), trigger: String(t.trigger || "alarm"), state: 0, fuse: 0,
      trigAt: -1, firedAt: -1, spawned: [] }));
    for (const T of MD.traps) {
      if (T.kind !== "lockdown_door") continue;
      const b = LV.byName.get(T.def.box);
      if (b) LIVE.destroyed.add(b.id);
    }
    invalidateWorld();
  }
  // a roster post given as a 2-D point with no floor (the greybox missions) can sit inside a solid block
  // (a catwalk, a mezzanine): stand the agent on top of it, route and all, instead of inside it
  function liftOut(a) {
    const y = a.pos[1];
    if (!G.boxOverlapAt(a.pos[0], y + 0.45, a.pos[2], 0.3, 1.3)) return;
    const gh = G.groundHeight(a.pos[0], a.pos[2], 0.3, y + 6);
    if (!(gh > y + 0.3) || G.boxOverlapAt(a.pos[0], gh + 0.05, a.pos[2], 0.3, 1.6)) return;
    a.pos[1] = gh; a.floorY = gh;
    if (a.route) for (const p of a.route) if (Math.abs(p[1] - y) < 0.01) p[1] = gh;
  }
  function invalidateWorld() {
    LV.bake = null;
    if (typeof AUD !== "undefined" && AUD) { AUD.world = null; AUD.worldGen = -1; }
  }

  // ===========================================================================
  //  labels
  // ===========================================================================
  function targetName(n) {
    const a = agentNamed(n);
    const role = a ? a.role : n;
    return BOSS_NAMES[role] || BOSS_NAMES[n] || human(n);
  }
  function objLabel(o) {
    const d = o.def || {};
    const custom = d.label || d.title || d.text || (MD.st && MD.st.objective_text && MD.st.objective_text[o.id]);
    if (custom) return String(custom).toUpperCase();
    return human(o.id);
  }
  function objDetail(o) {
    const P = LIVE.player;
    const tgt = objTarget(o);
    const dist = tgt && P ? "  ·  " + Math.round(Math.hypot(tgt[0] - P.pos[0], tgt[2] - P.pos[2])) + " M" : "";
    switch (o.type) {
      case "reach_volume":
      case "interact_volume": {
        if (o.heatBlocked) return "HEAT TOO HIGH " + "★" + heatTier() + " > ★" + o.maxHeat + "  -  LOSE THEM";
        const verb = o.type === "interact_volume" ? "E AT " : "REACH ";
        const heat = o.maxHeat === null ? "" : o.maxHeat === 0 ? "  ·  UNSEEN" : "  ·  HEAT ★" + o.maxHeat + " MAX";
        return verb + human(o.volume) + heat + dist;
      }
      case "destroy_structure": return "BRING DOWN " + human(o.target) + "  " + Math.min(o.progress, o.need) + " / " + o.need + dist;
      case "collect_intel": return "WINTERS FILES  " + Math.min(o.progress, o.need) + " / " + o.need + dist;
      case "survive_ticks": return o.state === "active" ? "HOLD OUT  " + mmss((o.need - o.progress) / 60) : "HOLD OUT  " + mmss(o.need / 60);
      case "eliminate_target": return "ELIMINATE " + targetName(o.target) + dist;
      case "execute_target": return "THE BLADE - " + targetName(o.target) + ", FROM BEHIND, UNSEEN" + dist;
      default: return human(o.type);
    }
  }
  // where the objective is (for the marker and the distance readout), or null
  function objTarget(o) {
    switch (o.type) {
      case "reach_volume": case "interact_volume": {
        const v = volumeById(o.volume);
        return v ? [v.c[0], fin(v.c[1], 0) + 1.2, v.c[2]] : null;
      }
      case "destroy_structure": {
        const m = (MD.graphs.get(o.target) || [LV.byName.get(o.target)]).filter((b) => b && !LIVE.destroyed.has(b.id));
        return m.length ? m[0].c.slice() : null;
      }
      case "collect_intel": {
        const P = LIVE.player;
        let best = null, bd = Infinity;
        for (const p of LV.pickups) {
          if (p.taken || p.kind !== "intel") continue;
          const d = distXZ(p.pos, P.pos);
          if (d < bd) { bd = d; best = [p.pos[0], p.pos[1] + 1.0, p.pos[2]]; }
        }
        return best;
      }
      case "eliminate_target": case "execute_target": {
        const a = agentNamed(o.target);
        if (!a || a.dead || (a.md && a.md.camo)) return null;
        return [a.pos[0], a.pos[1] + 2.0, a.pos[2]];
      }
      default: return null;
    }
  }

  // ===========================================================================
  //  the objective sheet
  // ===========================================================================
  function membersDown(name) {
    const mem = MD.graphs.get(name) || (LV.byName.get(name) ? [LV.byName.get(name)] : []);
    let n = 0;
    for (const b of mem) if (LIVE.destroyed.has(b.id)) n++;
    return n;
  }
  const intelTaken = () => LV.pickups.filter((p) => p.kind === "intel" && p.taken).length;
  const intelTotal = () => LV.pickups.filter((p) => p.kind === "intel").length;
  const executed = (a) => !!(a && a.dead && (a.takedown || a.mdKilledBy === "blade"));

  function evaluate() {
    const done = [];
    for (const o of MD.obj) {
      if (o.state !== "active") continue;
      let ok = false;
      switch (o.type) {
        case "reach_volume": {
          o.inVol = LV.inside(o.volume);
          o.heatBlocked = o.inVol && o.maxHeat !== null && heatTier() > o.maxHeat;
          ok = o.inVol && !o.heatBlocked;
          break;
        }
        case "interact_volume": {
          o.inVol = LV.inside(o.volume);
          o.heatBlocked = o.inVol && o.maxHeat !== null && heatTier() > o.maxHeat;
          ok = o.interacted;
          break;
        }
        case "destroy_structure": o.progress = membersDown(o.target); ok = o.progress >= o.need; break;
        case "collect_intel": o.progress = intelTaken(); ok = o.progress >= o.need; break;
        case "survive_ticks": o.progress = Math.max(0, (LIVE.time - o.activatedAt) * 60); ok = o.progress >= o.need; break;
        case "eliminate_target": { const a = agentNamed(o.target); ok = !!(a && a.dead); break; }
        case "execute_target": ok = executed(agentNamed(o.target)); break;
        case "interception_lock": ok = LIVE.radioInterrupts > 0; break;
        case "eliminate": ok = LIVE.kills >= o.need; break;
        default: ok = true;                       // a type the browser has no rule for never blocks the sheet
      }
      if (ok) { o.state = "done"; o.doneAt = LIVE.time; o.progress = Math.max(o.progress, o.need || 1); done.push(o); }
    }
    unlock();
    for (const o of done) announce(o);
    if (!MD.complete && MD.obj.length && MD.obj.every((o) => o.state === "done")) beginOutro();
  }
  function unlock() {
    for (const o of MD.obj) {
      if (o.state !== "locked") continue;
      if (o.requires.every((r) => !MD.byId.has(r) || MD.byId.get(r).state === "done")) { o.state = "active"; o.activatedAt = LIVE.time; }
    }
  }
  const current = () => MD.obj.find((o) => o.state === "active") || null;
  function announce(o) {
    const nx = current();
    LV.toast("OBJECTIVE COMPLETE  -  " + objLabel(o), nx ? "NEXT: " + objLabel(nx) : "", 4.5);
    LV.event("objective", "OBJECTIVE COMPLETE: " + objLabel(o));
    tone("objective");
    // a level without checkpoints of its own saves at each completed objective
    const P = LIVE.player;
    if (!(MD.st.checkpoints || []).length && P && !P.dead && P.grounded && !LIVE.mount) {
      LV.checkpoint = { id: "obj_" + o.id, pos: P.pos.slice(), yaw: P.yaw };
      LV.emit("checkpoint", LV.checkpoint);
    }
    LV.emit("objective", o.id);
  }
  function forceComplete(id) {
    const o = MD.byId.get(id);
    if (!o || o.state === "done") return false;
    o.state = "done"; o.forced = true; o.doneAt = LIVE.time; o.progress = Math.max(o.progress, o.need || 1);
    unlock();
    announce(o);
    if (!MD.complete && MD.obj.every((x) => x.state === "done")) beginOutro();
    return true;
  }

  // interact_volume: E / F held ~1 s inside the volume (a press latches 1.2 s)
  function activeInteract() {
    for (const o of MD.obj) if (o.state === "active" && o.type === "interact_volume" && LV.inside(o.volume)) return o;
    return null;
  }
  function interactTick(dt) {
    const o = activeInteract(), P = LIVE.player;
    if (!o || P.dead || LIVE.mount) { MD.ia = null; return; }
    if (!MD.ia || MD.ia.o !== o) MD.ia = { o, t: 0, latch: 0 };
    const k = LIVE.input.keys || {};
    const held = !!(k.e || k.f) || MD.ia.latch > 0;
    MD.ia.latch = Math.max(0, MD.ia.latch - dt);
    if (!held) { MD.ia.t = Math.max(0, MD.ia.t - dt * 2); return; }
    MD.ia.t += dt;
    if (MD.ia.t >= TUNE.interactSecs) {
      if (o.maxHeat !== null && heatTier() > o.maxHeat) { MD.ia.t = TUNE.interactSecs; return; }
      o.interacted = true;
      MD.ia = null;
    }
  }
  function startInteract(o) {
    if (!MD.ia || MD.ia.o !== o) MD.ia = { o, t: 0, latch: 0 };
    MD.ia.latch = 1.2;
    return true;
  }

  // ===========================================================================
  //  traps
  // ===========================================================================
  function bossFor(T) {
    const n = T.def.agent;
    if (n) return LIVE.agents.filter((a) => a.name === n);
    return bosses();
  }
  function triggered(T) {
    switch (T.trigger) {
      case "alarm": return MD.alarm;
      case "intel": return intelTaken() > 0;
      case "volume": return LV.inside(T.def.volume);
      case "boss_alert": return bossFor(T).some((a) => a.md && a.md.alerted);
      case "boss_dead": return bossFor(T).some((a) => a.dead);
      default: return false;
    }
  }
  function stepTraps(wdt) {
    for (const T of MD.traps) {
      if (T.state === 2) continue;
      if (T.state === 0) {
        if (!triggered(T)) continue;
        T.state = 1; T.fuse = fin(+T.def.fuse_ticks, 0); T.trigAt = LIVE.time;
        if (T.kind === "explosive" && T.fuse > 0) { LV.event("trap", "RIGGED CHARGE ARMED - FUSE BURNING"); LV.toast("RIGGED CHARGE", "A FUSE IS BURNING - GET CLEAR", 3); tone("alert"); }
        if (T.kind === "lockdown_door" && T.fuse > 0) { LV.event("trap", "GRID LOCKDOWN COUNTDOWN STARTED"); LV.toast("GRID LOCKDOWN", human(T.def.box) + " SEALS IN " + mmss(T.fuse / 60), 4); tone("alert"); }
      }
      T.fuse -= wdt * 60;                          // fuses burn on world time: Venom stretches them
      if (T.fuse > 0) continue;
      T.state = 2; T.firedAt = LIVE.time;
      MD.stats.trapsFired++;
      fireTrap(T);
    }
  }
  function fireTrap(T) {
    const t = T.def;
    switch (T.kind) {
      case "lockdown_door": closeDoor(T); break;
      case "explosive": hazardBlast(t.pos || [0, 0, 0], fin(+t.radius_m, 4), fin(+t.joules, 2000)); break;
      case "elite_guards": {
        const v = volumeById(t.portal);
        if (!v) break;
        const n = Math.max(1, t.count | 0);
        for (let k = 0; k < n; k++) {
          const p = ringPoint([v.c[0], fin(v.c[1], 0), v.c[2]], k, n, 1.2);
          const a = spawnAgent({ pos: p, team: "grid", role: "atu_elite", hp: TUNE.eliteHp, atu: true, squad: 6,
            yaw: Math.atan2(LIVE.player.pos[0] - p[0], LIVE.player.pos[2] - p[2]) });
          T.spawned.push(a); MD.stats.spawned.grid++;
        }
        LV.event("trap", "ELITE GUARD - " + n + " GRID ELITES DEPLOY AT " + human(t.portal));
        LV.toast("GRID ELITES INBOUND", n + " AT " + human(t.portal), 4);
        tone("alert");
        break;
      }
      case "delta_strike": {
        const v = volumeById(t.portal);
        if (!v) break;
        const n = Math.max(1, t.count | 0);
        for (let k = 0; k < n; k++) {
          const p = ringPoint([v.c[0], fin(v.c[1], 0), v.c[2]], k, n, 1.4);
          const lead = k === 0;
          const a = spawnAgent({ pos: p, team: "delta", role: lead ? "reaper" : "rifleman", name: lead ? "reaper" : undefined,
            hp: lead ? TUNE.reaperHp : TUNE.deltaHp, armor: lead ? 160 : 0, squad: 50,
            yaw: Math.atan2(LIVE.player.pos[0] - p[0], LIVE.player.pos[2] - p[2]) });
          T.spawned.push(a); MD.stats.spawned.delta++;
        }
        LV.event("delta", "DELTA SQUAD - DANTE 'REAPER' RIVERSIDE MOVES IN");
        LV.toast("DELTA SQUAD", "DANTE \"REAPER\" RIVERSIDE MOVES IN - THEY ARE HERE FOR EVERYONE", 4.5);
        tone("alert");
        break;
      }
      case "sheriff_cordon": {
        const P = LIVE.player, n = Math.max(1, (t.count | 0) || 4), r = fin(+t.radius_m, 0) > 0 ? +t.radius_m : 3;
        for (let k = 0; k < n; k++) {
          const p = ringPoint(P.pos, k, n, r);
          const a = spawnAgent({ pos: p, team: "delta", role: "rifleman", hp: TUNE.deltaHp, state: "patrol", frozen: true,
            holdFire: true, squad: 51, yaw: Math.atan2(P.pos[0] - p[0], P.pos[2] - p[2]) });
          T.spawned.push(a); MD.stats.spawned.delta++;
        }
        MD.arrest = { t: 0, pos: P.pos.slice(), yaw: P.yaw };
        LV.event("ending", "SHERIFF'S ARREST - DELTA SQUAD TAKES KIRA RAYNE HUNTER INTO CUSTODY; EXTRADITION ORDERED");
        tone("alert");
        break;
      }
      default: break;
    }
    LV.emit("trap", T);
  }
  // shove a capsule out of a box along the shallowest axis
  function pushOut(p, b, r) {
    if (!(p[0] + r > b.min[0] && p[0] - r < b.max[0] && p[2] + r > b.min[2] && p[2] - r < b.max[2] &&
          p[1] + 1.7 > b.min[1] && p[1] < b.max[1])) return false;
    const opts = [[0, b.min[0] - r - 0.05], [0, b.max[0] + r + 0.05], [2, b.min[2] - r - 0.05], [2, b.max[2] + r + 0.05]];
    let best = null, bd = Infinity;
    for (const [ax, v] of opts) { const d = Math.abs(p[ax] - v); if (d < bd) { bd = d; best = [ax, v]; } }
    p[best[0]] = best[1];
    return true;
  }
  function closeDoor(T) {
    const b = LV.byName.get(T.def.box);
    if (!b || !LIVE.destroyed.has(b.id)) return;
    LIVE.destroyed.delete(b.id);
    LIVE.boxHp.delete(b.id);
    pushOut(LIVE.player.pos, b, LIVE_RULES.radius);
    for (const a of LIVE.agents) if (!a.dead) pushOut(a.pos, b, 0.3);
    for (let i = 0; i < 10; i++) {
      LIVE.debris.push({ pos: [b.c[0] + rndRange(-b.e[0], b.e[0]), b.min[1] + 0.1, b.c[2] + rndRange(-b.e[2], b.e[2])],
        vel: [rndRange(-1.5, 1.5), rndRange(1, 3), rndRange(-1.5, 1.5)], life: rndRange(0.4, 0.9), size: 0.03, col: [1.0, 0.75, 0.3] });
    }
    invalidateWorld();
    MD.stats.lockdowns++;
    if (typeof liveSound === "function" && typeof HAVE_AUDIO !== "undefined" && HAVE_AUDIO) liveSound(GFA.SOUND.Collapse, b.c.slice(0, 3), 0.6);
    LV.event("trap", "LOCKDOWN - " + human(T.def.box) + " SEALED");
    LV.toast("LOCKDOWN", human(T.def.box) + " SEALED", 3.5);
  }
  // a rigged charge (simulation.hpp hazard_explosion): not Kira's ordnance, so no heat and no kills on her sheet
  function hazardBlast(at, area, joules) {
    MD.stats.blasts++;
    const core = [at[0], fin(at[1], 0) + 0.3, at[2]];
    LIVE.explosions.push({ pos: core.slice(), life: 0.42, radius: area });
    for (let i = 0; i < 16; i++) {
      LIVE.debris.push({ pos: core.slice(), vel: [rndRange(-6, 6), rndRange(2, 8), rndRange(-6, 6)], life: rndRange(0.6, 1.6),
        size: rndRange(0.04, 0.12), col: [0.3, 0.28, 0.26] });
    }
    if (typeof liveSound === "function" && typeof HAVE_AUDIO !== "undefined" && HAVE_AUDIO) liveSound(GFA.SOUND.Explosion, core, Math.min(1.6, area / 4.2));
    if (typeof camHitstop === "function") camHitstop();
    // structure: every destructible box whose centre is inside the radius goes (members cascade)
    for (const b of LV.recs.slice()) {
      if (LIVE.destroyed.has(b.id) || !(b.flags & 2)) continue;
      if (Math.hypot(b.c[0] - at[0], b.c[2] - at[2]) > area) continue;
      G.destroyBox(b);
    }
    // Kira, with a clear line to the core
    const P = LIVE.player;
    const chest = [P.pos[0], P.pos[1] + 1.0, P.pos[2]];
    const dk = Math.hypot(chest[0] - core[0], chest[1] - core[1], chest[2] - core[2]);
    if (dk < area && G.hasLOS(core, chest)) { const f = 1 - dk / area; hurtKira(joules * f * f * TUNE.hazardKira, "CAUGHT IN A RIGGED BLAST"); }
    for (const a of LIVE.agents) {
      if (a.dead) continue;
      const c = [a.pos[0], a.pos[1] + 1.0, a.pos[2]];
      const d = Math.hypot(c[0] - core[0], c[1] - core[1], c[2] - core[2]);
      if (d > area || !G.hasLOS(core, c)) continue;
      const f = 1 - d / area, m = annotate(a);
      if (m.boss === "raptor") { if (m.plated) stripRaptor(a, TUNE.raptorStrip, "RIGGED BLAST"); else hurtAgent(a, joules * f * f * TUNE.hazardAgent, "trap"); continue; }
      if (m.boss === "winters") continue;
      hurtAgent(a, joules * f * f * TUNE.hazardAgent, "trap");
    }
    LV.event("blast", "RIGGED CHARGE DETONATED");
  }

  // ===========================================================================
  //  damage helpers
  // ===========================================================================
  function hurtKira(hp, why) {
    const P = LIVE.player;
    if (!P || P.dead || hp <= 0) return;
    MD.lastHurt = { why, t: LIVE.time };
    if (typeof DEV !== "undefined" && DEV.god) return;
    P.hp -= hp;
    if (P.hp <= 0) {
      P.hp = 0; P.dead = true; P.respawn = 4.0;
      LIVE.events.push({ t: LIVE.time, kind: "death", text: "KIRA DOWN" });
    }
  }
  function blood(a, n) {
    for (let i = 0; i < (n || 5); i++) {
      LIVE.debris.push({ pos: [a.pos[0], a.pos[1] + 1.1, a.pos[2]], vel: [rndRange(-1.5, 1.5), rndRange(0.2, 2.2), rndRange(-1.5, 1.5)],
        life: rndRange(0.3, 0.7), size: rndRange(0.02, 0.05), col: [0.55, 0.06, 0.08], blood: true });
    }
  }
  // damage that is not Kira's (faction rounds, rigged blasts): never on her kill sheet, never heat
  function hurtAgent(a, dmg, how, src) {
    if (a.dead || dmg <= 0) return;
    const m = annotate(a);
    if (m.boss === "winters") { a.hp = Math.max(1, a.hp - dmg * TUNE.wintersGun); a.hit = 0.12; return; }
    if (m.boss === "raptor" && m.plated) { dmg *= TUNE.raptorPlated; MD.stats.deflections++; }
    if (m.boss === "phantom") reveal(a, TUNE.phantomReveal);
    if (a.armor > 0) { a.armor = Math.max(0, a.armor - dmg); dmg *= 0.3; }
    a.hp -= dmg; a.hit = 0.12;
    blood(a, 3);
    if (src && !m.frozen && !m.holdFire) m.ftarget = m.ftarget && !m.ftarget.dead ? m.ftarget : src;
    if (a.hp <= 0) {
      a.hp = 0; a.dead = true; a.mdKilledBy = how; a.state = "patrol";
      if (how === "faction") MD.stats.factionKills++;
      LV.emit("kill", { agent: a, how });
    }
  }
  function reveal(a, ticks) {
    const m = a.md;
    if (!m || m.boss !== "phantom") return;
    m.reveal = Math.max(m.reveal, ticks);
    m.camo = false;
  }
  function stripRaptor(a, dmg, how) {
    const m = annotate(a);
    if (a.dead || m.boss !== "raptor") return;
    const was = m.plated;
    m.plated = false; a.armor = 0; m.alerted = true;
    if (a.state === "patrol") a.state = "engage";
    a.alert = 1; a.hit = 0.15;
    if (was) {
      MD.stats.stripped++;
      LV.event("boss", "RAPTOR ARMOUR SHEARED (" + how + ")");
      LV.toast("RAPTOR - ARMOUR SHEARED", how + " - HE IS SOFT NOW", 3.5);
      for (let i = 0; i < 14; i++) {
        LIVE.debris.push({ pos: [a.pos[0], a.pos[1] + 1.2, a.pos[2]], vel: [rndRange(-4, 4), rndRange(1, 5), rndRange(-4, 4)],
          life: rndRange(1, 2.2), size: rndRange(0.06, 0.14), col: [0.42, 0.44, 0.48] });
      }
      if (typeof camHitstop === "function") camHitstop();
    }
    a.hp -= dmg;
    if (a.hp <= 0) {
      const trap = how === "RIGGED BLAST";                  // a rigged charge is not her kill
      a.hp = 0; a.dead = true; a.mdKilledBy = how.indexOf("BLADE") >= 0 ? "blade" : trap ? "trap" : "blast";
      if (!trap) { LIVE.kills++; LIVE.heat = Math.min(6, LIVE.heat + 1); }
      LV.emit("kill", { agent: a, how: trap ? "trap" : "boss" });
    }
  }
  function killByBlade(a, ghost) {
    a.dead = true; a.hp = 0; a.state = "patrol"; a.mdKilledBy = "blade";
    if (ghost) a.takedown = true;
    LIVE.kills++;
    if (!ghost) LIVE.heat = Math.min(6, LIVE.heat + 1);
    MD.stats.executions++;
    blood(a, 9);
    if (typeof liveSound === "function" && typeof HAVE_AUDIO !== "undefined" && HAVE_AUDIO) {
      liveSound(ghost ? GFA.SOUND.Takedown : GFA.SOUND.Execution, [a.pos[0], a.pos[1] + 1, a.pos[2]]);
    }
    if (typeof camHitstop === "function" && !ghost) camHitstop();
    if (ghost) { MD.stats.takedowns++; LV.emit("takedown", a); }
    LV.emit("kill", { agent: a, how: ghost ? "takedown" : "execution", venomKills: LV.venomKills });
  }

  // CQC on a boss (simulation.hpp boss_cqc): PHANTOM and RAPTOR are never ghosted and throw off a blade
  // without Venom; WINTERS dies to a shadow flank, turns a frontal blade unless she is on Venom.
  function bossCqc(a, ghost) {
    const m = annotate(a), venom = !!(LIVE.venom && LIVE.venom.active), nm = BOSS_NAMES[m.boss];
    m.alerted = true;
    if (m.boss === "phantom" || m.boss === "raptor") {
      if (!venom) {
        hurtKira(TUNE.cqcCounter, m.boss === "raptor" ? "RAPTOR THREW HER OFF THE PLATING" : "PHANTOM COUNTERED THE BLADE");
        a.state = "engage"; a.alert = 1;
        MD.stats.counters++;
        LV.event("boss", m.boss === "raptor" ? "RAPTOR THROWS KIRA OFF THE PLATING" : "PHANTOM COUNTERS THE BLADE");
        LV.toast(nm + " COUNTERS", "VENOM (V) BREAKS HIS GUARD", 2.6);
        if (m.boss === "phantom") reveal(a, TUNE.phantomReveal);
        return "counter";
      }
      if (m.boss === "raptor" && m.plated) { stripRaptor(a, TUNE.raptorFinisher, "VENOM BLADE FINISHER"); return "finisher"; }
      LV.event("boss", nm + " - VENOM EXECUTION");
      killByBlade(a, false);
      return "execution";
    }
    if (m.boss === "winters") {
      if (ghost) { LV.event("boss", "SHADOW FLANK - THE GENERAL NEVER SAW THE BLADE"); killByBlade(a, true); return "ghost"; }
      if (venom) { LV.event("boss", "WINTERS - VENOM EXECUTION"); killByBlade(a, false); return "execution"; }
      a.state = "engage"; a.alert = 1;
      MD.stats.counters++;
      LV.event("boss", "WINTERS TURNS INTO THE BLADE - HIS GUARDS CLOSE IN");
      LV.toast("WINTERS TURNS THE BLADE", "NOT FROM THE FRONT - GET BEHIND HIM, UNSEEN", 3);
      return "counter";
    }
    return "";
  }
  // gridfall_level.js's takedown rules, read-only copies (target choice + "behind him")
  // (a boss in reach wins over a nearer guard: he is what the blade is for)
  function cqcTarget(range) {
    const P = LIVE.player;
    let best = null, bd = range, boss = null, bb = range;
    for (const a of LIVE.agents) {
      if (a.dead) continue;
      const d = Math.hypot(a.pos[0] - P.pos[0], a.pos[2] - P.pos[2]);
      if (d >= range || Math.abs(a.pos[1] - P.pos[1]) >= 1.0) continue;
      if (d < bd) { bd = d; best = a; }
      if (a.md && a.md.boss && d < bb) { bb = d; boss = a; }
    }
    return boss || best;
  }
  function behindOf(a) {
    const P = LIVE.player;
    const dx = P.pos[0] - a.pos[0], dz = P.pos[2] - a.pos[2], d = Math.hypot(dx, dz) || 1;
    return (dx * Math.sin(a.yaw) + dz * Math.cos(a.yaw)) / d < -0.35;
  }
  const unaware = (a) => a.state === "patrol" && a.alert < 0.6;
  function inFront(a) {
    const P = LIVE.player;
    const dx = a.pos[0] - P.pos[0], dz = a.pos[2] - P.pos[2], d = Math.hypot(dx, dz) || 1;
    return (dx * Math.sin(P.yaw) + dz * Math.cos(P.yaw)) / d >= 0.5;
  }
  function nearPickup() {
    const P = LIVE.player;
    return LV.pickups.some((p) => !p.taken && Math.hypot(p.pos[0] - P.pos[0], p.pos[2] - P.pos[2]) < 1.6 && Math.abs(p.pos[1] - P.pos[1]) < 1.3);
  }

  // ===========================================================================
  //  wrappers (each falls through while the director is inactive)
  // ===========================================================================
  const PREV = {};
  const wrapM = (name, fn) => {
    if (typeof G[name] !== "function") return;
    PREV[name] = G[name];
    G[name] = fn;
  };

  wrapM("damageAgent", function (a, amount, dir, W) {
    if (!on() || !a || a.dead) return PREV.damageAgent(a, amount, dir, W);
    const m = annotate(a);
    const melee = !!(W && W.melee), blast = !W || !!W.explosive;
    if (m.boss) m.alerted = true;
    if (m.boss === "winters" && !melee) {
      // the exo-frame turns gunfire and blasts: never below 1 HP
      a.hp = Math.max(1, a.hp - amount * TUNE.wintersGun);
      a.hit = 0.12; a.alert = 1;
      if (a.state === "patrol") a.state = "engage";
      if (!MD.stats.wintersHits++) LV.toast("HIS EXO-FRAME TURNS THE ROUNDS", "ONLY THE BLADE FINISHES WINTERS", 3.5);
      return;
    }
    if (m.boss === "raptor" && m.plated && !melee) {
      if (blast) { stripRaptor(a, TUNE.raptorStrip, W ? "40 MM" : "BLAST"); return; }
      amount *= TUNE.raptorPlated;                 // rounds spall off the plating
      MD.stats.deflections++;
      if (!a.mdPing || LIVE.time - a.mdPing > 2) { a.mdPing = LIVE.time; LV.flags.armorPing = LIVE.time; }
    }
    if (m.boss === "phantom") reveal(a, TUNE.phantomReveal);
    // the runtime emits "kill" from inside the call: say how before it does
    const was = a.dead, by = W ? (W.melee ? "blade" : W.vehicle ? "vehicle" : "gun") : "blast";
    MD.pendingBy = by;
    try { PREV.damageAgent(a, amount, dir, W); } finally { MD.pendingBy = null; }
    if (a.dead && !was) a.mdKilledBy = by;
  });

  wrapM("fireWeapon", function (side) {
    if (!on() || LIVE.mount) return PREV.fireWeapon(side);
    if (MD.arrest || MD.card) return false;
    const slot = side === "l" ? LIVE.weapons.left : LIVE.weapons.right;
    const W = typeof LIVE_WEAPONS !== "undefined" ? LIVE_WEAPONS[slot.id] : null;
    if (W && W.melee && slot.cooldown <= 0) {
      const a = cqcTarget(2.0);
      if (a && a.md && a.md.boss && inFront(a)) {
        slot.cooldown = 60 / W.rpm; slot.kick = Math.min(1, slot.kick + 0.4); slot.ammo = W.mag;
        bossCqc(a, behindOf(a) && unaware(a));
        return true;
      }
    }
    return PREV.fireWeapon(side);
  });

  wrapM("toggleMount", function () {
    if (!on() || LIVE.mount) return PREV.toggleMount();
    if (MD.arrest || MD.card) return false;
    const a = cqcTarget(2.0);
    const takedown = a && behindOf(a) && unaware(a);
    if (takedown && a.md && a.md.boss) { bossCqc(a, true); return true; }
    if (!takedown && !nearPickup()) {
      const o = activeInteract();
      if (o) return startInteract(o);
    }
    return PREV.toggleMount();
  });
  if (typeof window !== "undefined" && window.__studio) window.__studio.mount = G.toggleMount;

  wrapM("liveAI", function (dt) {
    if (!on()) return PREV.liveAI(dt);
    const P = LIVE.player, hp0 = P.hp;
    const frozen = [], held = [], slow = [];
    for (const a of LIVE.agents) {
      if (a.dead) continue;
      const m = annotate(a);
      if (m.frozen) { a.dead = true; frozen.push(a); continue; }       // the cordon stands still and holds fire
      if (m.boss === "phantom") { a.cd = Math.max(a.cd, 1); held.push([a, a.pos.slice()]); continue; }   // the blade, never the gun
      if (m.ftarget && !m.ftarget.dead) { a.cd = Math.max(a.cd, 0.25); held.push([a, a.pos.slice()]); continue; }
      if (m.boss === "raptor") slow.push([a, a.pos.slice()]);
    }
    try { PREV.liveAI(dt); } finally { for (const a of frozen) a.dead = false; }
    for (const [a, p] of held) if (!a.dead) { a.pos[0] = p[0]; a.pos[1] = p[1]; a.pos[2] = p[2]; }
    for (const [a, p] of slow) {
      if (a.dead || a.state === "patrol") continue;
      a.pos[0] = p[0] + (a.pos[0] - p[0]) * TUNE.raptorSpeed; a.pos[2] = p[2] + (a.pos[2] - p[2]) * TUNE.raptorSpeed;
    }
    // bosses and Delta never radio the Grid: they come for her themselves
    for (const a of LIVE.agents) {
      if (a.dead || a.state !== "radio" || !a.md) continue;
      if (a.md.boss || a.md.team === "delta") {
        a.state = "engage"; a.radio = 0; a.md.alerted = true;
        const last = LIVE.events[LIVE.events.length - 1];
        if (last && last.kind === "radio") LIVE.events.pop();
      }
    }
    if (P.hp < hp0 && !P.dead) {
      const crossfire = LIVE.agents.some((a) => !a.dead && a.md && a.md.team === "delta" && !a.md.frozen);
      MD.lastHurt = { why: crossfire ? "CAUGHT IN THE CROSSFIRE" : "CUT DOWN BY GRID FIRE", t: LIVE.time };
    }
    factionStep(dt);
    phantomStep(dt);
  });

  // ===========================================================================
  //  the third side: Grid and Delta shoot each other on sight
  // ===========================================================================
  function pickFactionTarget(a) {
    const m = a.md;
    const eye = [a.pos[0], a.pos[1] + 1.55, a.pos[2]];
    let best = null, bd = TUNE.factionRange;
    for (const o of LIVE.agents) {
      if (o === a || o.dead || !o.md || o.md.frozen || o.md.team === m.team) continue;
      if (o.md.team !== "grid" && o.md.team !== "delta") continue;
      const d = Math.hypot(o.pos[0] - a.pos[0], o.pos[2] - a.pos[2]);
      if (d >= bd || Math.abs(o.pos[1] - a.pos[1]) > 6) continue;
      if (!G.hasLOS(eye, [o.pos[0], o.pos[1] + 1.15, o.pos[2]])) continue;
      bd = d; best = o;
    }
    if (!best) return null;
    // a closer Kira in plain sight is still the first problem
    const P = LIVE.player;
    if (!P.dead && a.los && a.state !== "patrol" && distXZ(P.pos, a.pos) < bd * 0.6) return null;
    return best;
  }
  function factionStep(dt) {
    let grid = false, delta = false;
    for (const a of LIVE.agents) {
      if (!hostile(a)) continue;
      if (a.md.team === "grid") grid = true; else if (a.md.team === "delta") delta = true;
    }
    if (!grid || !delta) { for (const a of LIVE.agents) if (a.md) a.md.ftarget = null; return; }
    MD.fscan -= dt;
    const scan = MD.fscan <= 0;
    if (scan) MD.fscan = 0.35;
    for (const a of LIVE.agents) {
      if (!hostile(a)) continue;
      const m = a.md;
      if ((m.team !== "grid" && m.team !== "delta") || m.holdFire || m.boss === "phantom" || m.boss === "winters") continue;
      m.fcd -= dt;
      if (scan || (m.ftarget && m.ftarget.dead)) m.ftarget = pickFactionTarget(a);
      const t = m.ftarget;
      if (!t || t.dead) { m.ftarget = null; continue; }
      a.yaw = Math.atan2(t.pos[0] - a.pos[0], t.pos[2] - a.pos[2]);
      if (m.fcd > 0) continue;
      m.fcd = (a.atu ? 0.55 : 0.95) * (0.85 + rnd() * 0.3);
      const from = [a.pos[0] + Math.sin(a.yaw) * 0.35, a.pos[1] + 1.45, a.pos[2] + Math.cos(a.yaw) * 0.35];
      const chest = [t.pos[0], t.pos[1] + 1.15, t.pos[2]];
      const hit = rnd() < (a.atu ? 0.62 : 0.5);
      const end = hit ? chest : [chest[0] + rndRange(-0.9, 0.9), chest[1] + rndRange(-0.3, 0.6), chest[2] + rndRange(-0.9, 0.9)];
      LIVE.tracers.push({ a: from, b: end, life: 0.08, color: m.team === "delta" ? [0.55, 1.0, 0.62] : [1.0, 0.5, 0.28], enemy: true, faction: m.team });
      MD.stats.factionShots[m.team]++;
      if (typeof liveSound === "function" && typeof HAVE_AUDIO !== "undefined" && HAVE_AUDIO) liveSound(GFA.SOUND.Gunshot, from, 0.8);
      if (hit) { MD.stats.factionHits++; hurtAgent(t, a.name === "reaper" ? 30 : 22, "faction", a); }
    }
  }

  // ===========================================================================
  //  PHANTOM: camouflage, the hunt, the ambush blade
  // ===========================================================================
  function phantomStep(dt) {
    const P = LIVE.player;
    const venom = !!(LIVE.venom && LIVE.venom.active);
    for (const a of LIVE.agents) {
      if (a.dead || !a.md || a.md.boss !== "phantom") continue;
      const m = a.md, ticks = dt * 60;
      const d = distXZ(a.pos, P.pos), dy = a.pos[1] - P.pos[1];
      if (venom && d < TUNE.phantomVenomReveal) m.reveal = Math.max(m.reveal, 30);   // her senses resolve the shimmer
      m.reveal = Math.max(0, m.reveal - ticks);
      m.strikeCd = Math.max(0, m.strikeCd - ticks);
      m.camo = m.reveal <= 0;
      const engaged = a.state !== "patrol" || m.alerted;
      if (!engaged || P.dead || MD.arrest) continue;
      m.alerted = true;
      // hunt: sprint for the point just behind her shoulders
      const goal = [P.pos[0] - Math.sin(P.yaw) * TUNE.phantomFlank, P.pos[1], P.pos[2] - Math.cos(P.yaw) * TUNE.phantomFlank];
      const gx = goal[0] - a.pos[0], gz = goal[2] - a.pos[2], gd = Math.hypot(gx, gz);
      if (gd > 0.25) {
        const sp = Math.min(gd, 1.9 * TUNE.phantomSprint * dt);
        // he drops off a catwalk after her (up to 4.5 m) but never walks off a roof
        const tryMove = (nx, nz) => {
          if (G.boxOverlapAt(nx, a.pos[1] + 0.45, nz, 0.3, 1.3)) return false;
          const gh = G.groundHeight(nx, nz, 0.3, a.pos[1] + 0.45);
          if (gh < a.pos[1] - 4.5 || gh < -7) return false;
          a.pos[0] = nx; a.pos[2] = nz; a.pos[1] = gh;
          return true;
        };
        // straight at the flank point; blocked, he slides round the obstacle, keeping to one side
        const base = Math.atan2(gx, gz);
        m.detourT = Math.max(0, (m.detourT || 0) - dt);
        if (!m.detourT) m.side = 0;
        const tries = [0];
        for (const k of [1, 2, 3, 4]) { const sd = m.side || 1; tries.push(sd * k * 0.6, -sd * k * 0.6); }
        for (const off of tries) {
          const ang = base + off;
          if (tryMove(a.pos[0] + Math.sin(ang) * sp, a.pos[2] + Math.cos(ang) * sp)) {
            if (off) { m.side = Math.sign(off); m.detourT = 1.2; }
            break;
          }
        }
      }
      a.yaw = Math.atan2(P.pos[0] - a.pos[0], P.pos[2] - a.pos[2]);
      // the ambush: a blade out of the shimmer
      const d2 = distXZ(a.pos, P.pos);
      if (m.strikeCd <= 0 && P.spawnGuard <= 0 && d2 < TUNE.phantomReach && dy < 1 && dy > -1 &&
          G.hasLOS([a.pos[0], a.pos[1] + 1.2, a.pos[2]], [P.pos[0], P.pos[1] + 1.2, P.pos[2]])) {
        hurtKira(TUNE.phantomStrike, "PHANTOM AMBUSH - A BLADE OUT OF THE SHIMMER");
        m.strikeCd = TUNE.phantomStrikeCd;
        reveal(a, TUNE.phantomReveal);
        MD.stats.ambushes++;
        LV.event("boss", "PHANTOM AMBUSH - A BLADE OUT OF THE SHIMMER");
        blood({ pos: P.pos }, 6);
        if (typeof camHitstop === "function") camHitstop();
      }
    }
  }

  // ===========================================================================
  //  per tick
  // ===========================================================================
  function tick(dt) {
    if (!on()) return;
    const P = LIVE.player;
    const wdt = Math.max(0, LIVE.time - MD.lastT);
    MD.lastT = LIVE.time;
    if (!MD.complete) MD.elapsed += dt;
    MD.title = Math.max(0, MD.title - dt);
    // agents the studio adds (responders, the ATU) are Grid
    for (const a of LIVE.agents) if (!a.md) annotate(a);
    // boss bookkeeping: alert latches, what she sees of them
    for (const a of LIVE.agents) {
      const m = a.md;
      if (a.dead) continue;
      if (m.boss && a.state !== "patrol") m.alerted = true;
      m.speed = distXZ(a.pos, m.lastPos) / Math.max(1e-3, wdt || dt);
      m.lastPos = a.pos.slice();
      m.lastHp = a.hp;
      if (a.state !== "patrol" || a.hit > 0) m.engagedT = LIVE.time;
    }
    if (LIVE.alarm || LIVE.radioCalls > MD.radio0) MD.alarm = true;
    // heat bleeds off once nobody has had eyes on her for a while (the C++ evidence decays fast)
    const seen = LIVE.agents.some((a) => !a.dead && a.los && a.md && !a.md.frozen);
    MD.unseenT = seen ? 0 : MD.unseenT + wdt;
    if (MD.unseenT > 6 && LIVE.heat > 0) LIVE.heat = Math.max(0, LIVE.heat - wdt * 0.1);
    MD.stats.peakHeat = Math.max(MD.stats.peakHeat, heatTier());
    interactTick(dt);
    if (!MD.complete) evaluate();
    stepTraps(wdt);
    // context prompt: a boss in reach (the runtime's "TAKEDOWN" would promise too much)
    MD.prompt = "";
    if (!P.dead && !LIVE.mount) {
      const a = cqcTarget(2.0);
      if (a && a.md && a.md.boss) {
        const venom = !!(LIVE.venom && LIVE.venom.active);
        if (LV.prompt === "takedown") LV.prompt = "";
        if (a.md.boss === "winters") MD.prompt = behindOf(a) && unaware(a) ? "E  EXECUTE - THE BLADE" : venom ? "BLADE  VENOM EXECUTION" : "NOT FROM THE FRONT";
        else MD.prompt = venom ? (a.md.boss === "raptor" && a.md.plated ? "BLADE  VENOM FINISHER - SHEAR THE PLATES" : "BLADE  VENOM EXECUTION") : "BLADE  NEEDS VENOM (V)";
      } else if (MD.ia || activeInteract()) MD.prompt = "interact";
    }
    // the ending: the arrest holds her still
    if (MD.arrest) {
      if (!MD.complete) beginOutro();            // the arrest is the ending, whatever is left on the sheet
      MD.arrest.t += dt;
      P.pos = MD.arrest.pos.slice(); P.vel = [0, 0, 0]; P.spawnGuard = 1;
      for (const T of MD.traps) for (const a of T.spawned) if (a.md.frozen && !a.dead) a.yaw = Math.atan2(P.pos[0] - a.pos[0], P.pos[2] - a.pos[2]);
    }
    if (MD.complete && !MD.card) {
      P.spawnGuard = Math.max(P.spawnGuard, 0.5);
      MD.outro -= dt;
      const sheriffPending = MD.traps.some((T) => T.kind === "sheriff_cordon" && T.state !== 2 && T.state !== 0) ||
        MD.traps.some((T) => T.kind === "sheriff_cordon" && T.state === 0 && triggered(T));
      const arrestRunning = MD.arrest && MD.arrest.t < TUNE.arrestSecs;
      if (MD.outro <= 0 && !sheriffPending && !arrestRunning) showCard();
    }
  }
  function beginOutro() {
    MD.complete = true;
    MD.outro = TUNE.outroSecs;
    MD.bannerT = TUNE.outroSecs + 1;
    tone("complete");
    LV.event("mission", "MISSION COMPLETE");
    LV.emit("mission_complete", MD.lvl.id);
  }

  // ===========================================================================
  //  the end: card, continue, retry
  // ===========================================================================
  function grade(time, par, alarms, deaths, peak, files, filesMax) {
    let s = 100;
    if (time > par) s -= Math.min(30, (time - par) / par * 40);
    s -= Math.min(30, alarms * 10);
    s -= Math.min(32, deaths * 8);
    s -= peak * 3;
    if (filesMax) s += 6 * files / filesMax;
    s = Math.round(clampN(s, 0, 100));
    const g = s >= 95 ? ["S", "GHOST OF RAINLINE"] : s >= 85 ? ["A", "SCORPION"] : s >= 70 ? ["B", "OPERATIVE"]
      : s >= 55 ? ["C", "BLUNT INSTRUMENT"] : ["D", "LIABILITY"];
    return { score: s, letter: g[0], label: g[1] };
  }
  function nextId() {
    const n = MD.st.next_level;
    if (!n) return null;
    if (n === "rainline" || LV.list.indexOf(n) >= 0) return n;
    return null;
  }
  function showCard() {
    if (MD.card) return;
    const par = fin(+MD.st.par_seconds, 600);
    const alarms = Math.max(0, LIVE.radioCalls - MD.radio0);
    const files = intelTaken(), filesMax = intelTotal();
    const g = grade(MD.elapsed, par, alarms, MD.stats.deaths, MD.stats.peakHeat, files, filesMax);
    const nx = nextId();
    MD.card = {
      level: MD.lvl.id, title: MD.st.title || human(MD.lvl.mission), subtitle: MD.st.subtitle || "",
      time: MD.elapsed, par, kills: LIVE.kills, takedowns: MD.stats.takedowns, alarms, heat: heatTier(),
      peakHeat: MD.stats.peakHeat, files, filesMax, deaths: MD.stats.deaths,
      objectives: MD.obj.filter((o) => o.state === "done").length, objectivesMax: MD.obj.length,
      grade: g.letter, gradeLabel: g.label, score: g.score, next: nx, nextTitle: nx ? levelTitle(nx) : "",
      arrested: !!MD.arrest, epilogue: MD.st.epilogue || (MD.arrest ? "ARRESTED BY DELTA SQUAD ON THE SHERIFF'S WARRANT. EXTRADITION ORDERED. ZERO HOUR NEVER COMES." : ""),
    };
    pause("card");
    LV.event("mission", "MISSION COMPLETE - GRADE " + g.letter);
    LV.emit("mission_card", MD.card);
  }
  function pause(by) {
    if (!MD.pausedBy) MD.pausedBy = by;
    LIVE.paused = true;
    if (typeof document !== "undefined" && document.exitPointerLock && by === "card") { try { document.exitPointerLock(); } catch (e) { /* none held */ } }
  }
  function unpause() {
    if (!MD.pausedBy) return;
    MD.pausedBy = null;
    LIVE.paused = false;
    LIVE.input.dx = 0; LIVE.input.dy = 0; LIVE.acc = 0;
  }
  function loadLevel(id) {
    closeSelect(true);
    MD.card = null; unpause();
    const r = LV.load(id);
    // whatever paused the world on the way out (a report card, this card) is gone with the level
    const TU = G.GFTutorial;
    if (TU && !TU.active && TU.pausedBy) TU.pausedBy = null;
    if (!(TU && TU.active && TU.pausedBy) && !MD.pausedBy) { LIVE.paused = false; LIVE.input.dx = 0; LIVE.input.dy = 0; LIVE.acc = 0; }
    return r;
  }
  function continueOn() {
    if (!MD.card) return false;
    const nx = MD.card.next;
    if (nx) { loadLevel(nx); return true; }
    MD.card = null; unpause();
    openSelect("CAMPAIGN COMPLETE - PICK A LEVEL");
    return true;
  }
  function retry() {
    if (!MD.active || !MD.lvl) return false;
    return !!loadLevel(MD.lvl.id);
  }

  // ===========================================================================
  //  level select (M, any level)
  // ===========================================================================
  function levelRecord(id) { return DATA ? (DATA.levels || []).find((l) => l.id === id) || null : null; }
  function levelTitle(id) {
    if (id === "rainline") return "LEVEL 2 - RAINLINE INFILTRATION";
    const r = levelRecord(id);
    return (r && r.studio && r.studio.title) || human(r ? r.mission : id);
  }
  function levelItems() {
    const out = [];
    const ids = (DATA && DATA.levels ? DATA.levels.map((l) => l.id) : LV.list.slice());
    const push = (id) => {
      const r = levelRecord(id);
      out.push({ id, title: levelTitle(id), sub: id === "rainline" ? "Sector 07, Rainline - the original greybox"
        : (r && r.studio && r.studio.subtitle) || (r ? human(r.district) : ""), campaign: id !== "rainline" && !!(r && !isTutorial(r.studio)) });
    };
    if (ids.length) push(ids[0]);
    push("rainline");
    for (let i = 1; i < ids.length; i++) push(ids[i]);
    return out;
  }
  function openSelect(note) {
    const S0 = MD.sel;
    const items = levelItems();
    const cur = LV.active ? LV.active.id : "rainline";
    S0.items = items;
    S0.index = Math.max(0, items.findIndex((it) => it.id === cur));
    S0.note = note || "";
    if (!S0.open) { S0.prevPaused = LIVE.paused; S0.open = true; }
    LIVE.paused = true;
    if (typeof document !== "undefined" && document.exitPointerLock) { try { document.exitPointerLock(); } catch (e) { /* none held */ } }
    return items;
  }
  function closeSelect(loading) {
    const S0 = MD.sel;
    if (!S0.open) return;
    S0.open = false;
    if (!loading) LIVE.paused = S0.prevPaused;
  }
  function selectMove(d) {
    const S0 = MD.sel;
    if (!S0.open || !S0.items || !S0.items.length) return;
    S0.index = (S0.index + d + S0.items.length) % S0.items.length;
  }
  function selectPick(i) {
    const S0 = MD.sel;
    if (!S0.open) openSelect();
    const it = S0.items[i === undefined ? S0.index : i];
    if (!it) return null;
    return loadLevel(it.id);
  }

  // ===========================================================================
  //  sound: small synthesised UI cues (no samples)
  // ===========================================================================
  function tone(kind) {
    if (typeof AUD === "undefined" || !AUD || !AUD.ctx || AUD.muted) return;
    try {
      const ctx = AUD.ctx, out = AUD.engine && AUD.engine.sfx && AUD.engine.sfx.connect ? AUD.engine.sfx : ctx.destination;
      const t0 = ctx.currentTime + 0.02;
      const notes = kind === "complete" ? [[392, 0, 0.5], [523, 0.16, 0.5], [784, 0.32, 0.9]]
        : kind === "alert" ? [[220, 0, 0.18], [220, 0.24, 0.18], [196, 0.48, 0.3]] : [[660, 0, 0.25], [990, 0.09, 0.35]];
      for (const [f, at, dur] of notes) {
        const o = ctx.createOscillator(), g = ctx.createGain();
        o.type = kind === "alert" ? "square" : "sine"; o.frequency.value = f;
        g.gain.setValueAtTime(0.0001, t0 + at);
        g.gain.exponentialRampToValueAtTime(kind === "alert" ? 0.035 : 0.09, t0 + at + 0.015);
        g.gain.exponentialRampToValueAtTime(0.0001, t0 + at + dur);
        o.connect(g); g.connect(out); o.start(t0 + at); o.stop(t0 + at + dur + 0.05);
      }
    } catch (e) { /* audio is a nicety */ }
  }

  // ===========================================================================
  //  rendering: Delta, the bosses, PHANTOM's shimmer, a burning charge
  // ===========================================================================
  const LOOKS = {
    delta:   { torso: [0.17, 0.19, 0.14], limbs: [0.13, 0.14, 0.11], head: [0.10, 0.11, 0.10], visor: [0.35, 1.0, 0.45], vis: 0.9 },
    reaper:  { torso: [0.12, 0.12, 0.11], limbs: [0.10, 0.10, 0.09], head: [0.80, 0.78, 0.72], visor: [1.0, 0.25, 0.2], vis: 1.1, scale: 1.05 },
    phantom: { torso: [0.12, 0.13, 0.16], limbs: [0.10, 0.11, 0.13], head: [0.08, 0.09, 0.11], visor: [0.3, 0.9, 1.0], vis: 1.3, metal: 0.5 },
    raptorP: { torso: [0.46, 0.48, 0.52], limbs: [0.38, 0.40, 0.44], head: [0.30, 0.32, 0.35], visor: [1.0, 0.62, 0.15], vis: 1.4, scale: 1.16, metal: 0.85, rough: 0.35 },
    raptorS: { torso: [0.34, 0.09, 0.08], limbs: [0.26, 0.08, 0.07], head: [0.22, 0.20, 0.20], visor: [1.0, 0.62, 0.15], vis: 1.4, scale: 1.16 },
    winters: { torso: [0.24, 0.26, 0.20], limbs: [0.20, 0.21, 0.17], head: [0.72, 0.58, 0.50], visor: [0.95, 0.78, 0.35], vis: 0.4, noRifle: true },
  };
  function lookFor(a) {
    const m = a.md;
    if (!m) return null;
    if (m.boss === "phantom") return LOOKS.phantom;
    if (m.boss === "raptor") return m.plated ? LOOKS.raptorP : LOOKS.raptorS;
    if (m.boss === "winters") return LOOKS.winters;
    if (m.team === "delta") return a.name === "reaper" || a.role === "reaper" ? LOOKS.reaper : LOOKS.delta;
    return null;
  }
  function pushBody(list, a, L, glass) {
    const s = L.scale || 1, x = a.pos[0], y = a.pos[1], z = a.pos[2], yaw = a.yaw;
    const fl = a.hit > 0 ? 0.6 : 0;
    const tint = (c, k) => [Math.min(1, c[0] * (k || 1) + fl), Math.min(1, c[1] * (k || 1) + fl * 0.6), Math.min(1, c[2] * (k || 1) + fl * 0.6), 1];
    const mat = glass ? 0 : 3, rough = glass ? 0.05 : (L.rough || 0.55), metal = glass ? 0 : (L.metal || 0.25);
    const em = glass ? 0.05 + 0.04 * Math.sin(LIVE.time * 9 + a.id) : 0;
    const box = (c, e, col, h, extra) => list.push(Object.assign({ c, e, yaw, col, matId: mat, emissive: em, rough, metal, uv: 1, flags: 0, hash: h }, extra || {}));
    if (a.dead) { box([x, y + 0.18, z], [0.42 * s, 0.18, 0.30 * s], tint(L.torso, 0.5), 71); return; }
    const alert = a.state !== "patrol" ? 1.25 : 1;
    box([x, y + 1.10 * s, z], [0.23 * s, 0.34 * s, 0.17 * s], tint(L.torso, alert), 72);
    box([x, y + 1.58 * s, z], [0.12 * s, 0.13 * s, 0.12 * s], tint(L.head), 73);
    if (glass) return;
    const cx = Math.cos(yaw), sx = Math.sin(yaw);
    if (!a.dismembered) box([x - cx * 0.30 * s, y + 1.12 * s, z + sx * 0.30 * s], [0.08 * s, 0.26 * s, 0.09 * s], tint(L.limbs, alert), 74);
    box([x + cx * 0.30 * s, y + 1.12 * s, z - sx * 0.30 * s], [0.08 * s, 0.26 * s, 0.09 * s], tint(L.limbs, alert), 75);
    box([x - cx * 0.12 * s, y + 0.44 * s, z + sx * 0.12 * s], [0.10 * s, 0.42 * s, 0.11 * s], tint(L.limbs), 76);
    box([x + cx * 0.12 * s, y + 0.44 * s, z - sx * 0.12 * s], [0.10 * s, 0.42 * s, 0.11 * s], tint(L.limbs), 77);
    if (!L.noRifle) {
      box([x + cx * 0.30 * s + sx * 0.22, y + 1.16 * s, z - sx * 0.30 * s + Math.cos(yaw) * 0.22], [0.045, 0.055, 0.42], [0.10, 0.11, 0.13, 1], 78,
        { rough: 0.35, metal: 0.75 });
    }
    if (L.visor) {
      box([x + sx * 0.11 * s, y + 1.60 * s, z + Math.cos(yaw) * 0.11 * s], [0.085 * s, 0.022, 0.02], [L.visor[0], L.visor[1], L.visor[2], 1], 79,
        { matId: 0, emissive: L.vis || 1, rough: 0.1, metal: 0 });
    }
  }
  wrapM("buildLiveInstances", function (forMirror, skipAgents) {
    if (!on() || skipAgents) return PREV.buildLiveInstances(forMirror, skipAgents);
    const all = LIVE.agents;
    const special = all.filter((a) => a.md && lookFor(a));
    if (!special.length) {
      const list = PREV.buildLiveInstances(forMirror, skipAgents);
      drawTrapProps(list);
      return list;
    }
    LIVE.agents = all.filter((a) => !(a.md && lookFor(a)));
    let list;
    try { list = PREV.buildLiveInstances(forMirror, skipAgents); } finally { LIVE.agents = all; }
    const P = LIVE.player;
    for (const a of special) {
      const L = lookFor(a), m = a.md;
      if (m.boss === "phantom" && m.camo && !a.dead) {
        // nothing at rest; a dark refraction shimmer on the move, or at arm's length
        if (m.speed > 0.3 || distXZ(a.pos, P.pos) < 2.5) pushBody(list, a, L, true);
        continue;
      }
      pushBody(list, a, L, false);
    }
    drawTrapProps(list);
    return list;
  });
  function drawTrapProps(list) {
    for (const T of MD.traps) {
      if (T.kind !== "explosive" || T.state === 2) continue;
      const p = T.def.pos || [0, 0, 0];
      list.push({ c: [p[0], fin(p[1], 0) + 0.12, p[2]], e: [0.16, 0.12, 0.10], yaw: 0, col: [0.18, 0.2, 0.17, 1], matId: 3,
        emissive: 0, rough: 0.6, metal: 0.4, uv: 1, flags: 0, hash: 80 });
      const blink = T.state === 1 ? ((LIVE.time * (T.fuse < 60 ? 8 : 3)) % 1 < 0.5) : ((LIVE.time * 0.8) % 1 < 0.12);
      if (blink) list.push({ c: [p[0], fin(p[1], 0) + 0.27, p[2]], e: [0.03, 0.03, 0.03], yaw: 0, col: [1.0, 0.12, 0.08, 1], matId: 0,
        emissive: 2.6, rough: 0.1, metal: 0, uv: 1, flags: 0, hash: 81 });
    }
  }
  wrapM("photoCharacters", function (now, eye) {
    const out = PREV.photoCharacters(now, eye);
    if (!on() || !Array.isArray(out)) return out;
    const P = LIVE.player;
    const res = [];
    for (const ch of out) {
      const a = LIVE.agents.find((x) => x.pos === ch.pos);
      const m = a && a.md;
      if (m) {
        if (m.boss === "phantom") {
          if (m.camo && !a.dead && !(m.speed > 0.3 || distXZ(a.pos, P.pos) < 2.5)) continue;
          ch.tint = m.camo && !a.dead ? [0.30, 0.34, 0.40] : [0.45, 0.45, 0.5];
        } else if (m.boss === "raptor") { ch.model = "grid_atu"; ch.scale = 1.12; ch.tint = m.plated ? [0.82, 0.84, 0.9] : [1.1, 0.6, 0.55]; }
        else if (m.boss === "winters") ch.tint = [0.6, 0.7, 0.6];
        else if (m.team === "delta") { ch.model = "grid_atu"; ch.tint = [0.72, 0.8, 0.55]; }
      }
      res.push(ch);
    }
    return res;
  });

  // ===========================================================================
  //  HUD
  // ===========================================================================
  const SANS = '"Segoe UI", "Helvetica Neue", Helvetica, Arial, sans-serif';
  const MONO = 'ui-monospace, "SF Mono", Menlo, Consolas, monospace';
  const font = (c, px, w, mono) => { c.font = `${w || 600} ${Math.max(8, Math.round(px))}px ${mono ? MONO : SANS}`; };
  const COL = { ink: "rgba(236,240,244,0.96)", dim: "rgba(170,182,196,0.78)", faint: "rgba(150,160,175,0.5)",
    done: "rgba(126,214,160,0.9)", amber: "rgba(255,196,106,1)", red: "rgba(255,98,86,1)", panel: "rgba(7,10,14,0.66)",
    rule: "rgba(255,196,106,0.55)", venom: "rgba(80,255,150,1)" };

  // The studio's DOM chrome (top bar, AgentCity panel, help bar) covers part of the canvas:
  // the director lays out in what is left, measured from the page every half second.
  const SAFE = { at: -1, w: 0, h: 0, r: null };
  function safeRect(w, h) {
    const now = typeof performance !== "undefined" && performance.now ? performance.now() : 0;
    if (SAFE.r && SAFE.w === w && SAFE.h === h && now - SAFE.at < 500) return SAFE.r;
    const r = { x0: 0, y0: 0, x1: w, y1: h, avoid: [] };
    try {
      const doc = typeof document !== "undefined" ? document : null;
      const hudEl = doc && doc.getElementById && doc.getElementById("hud");
      const hb = hudEl && hudEl.getBoundingClientRect && hudEl.getBoundingClientRect();
      if (hb && hb.width > 0 && hb.height > 0) {
        const kx = w / hb.width, ky = h / hb.height;
        const box = (id) => {
          const e = doc.getElementById(id);
          if (!e || !e.getBoundingClientRect) return null;
          const cs = typeof getComputedStyle === "function" ? getComputedStyle(e) : null;
          if (cs && (cs.display === "none" || cs.visibility === "hidden")) return null;
          const b = e.getBoundingClientRect();
          return b && b.width > 0 && b.height > 0 && Number.isFinite(b.bottom) && Number.isFinite(b.left) ? b : null;
        };
        const top = box("top"), right = box("right"), bot = box("bottom");
        if (top && top.top - hb.top < hb.height * 0.2 && top.bottom - hb.top < hb.height * 0.5) r.y0 = Math.max(r.y0, (top.bottom - hb.top) * ky);
        if (right && right.left - hb.left > hb.width * 0.5) r.x1 = Math.min(r.x1, (right.left - hb.left) * kx);
        if (bot && bot.top - hb.top > hb.height * 0.6) r.y1 = Math.min(r.y1, (bot.top - hb.top) * ky);
        // the radar sits in a corner of the canvas: panels keep clear of it
        const rad = box("radar");
        if (rad) {
          const o = { x0: (rad.left - hb.left) * kx, y0: (rad.top - hb.top) * ky, x1: (rad.right - hb.left) * kx, y1: (rad.bottom - hb.top) * ky };
          if ([o.x0, o.y0, o.x1, o.y1].every(Number.isFinite) && o.x1 > r.x0 && o.x0 < r.x1 && o.y1 > r.y0 && o.y0 < r.y1) r.avoid.push(o);
        }
      }
    } catch (e) { /* headless: the whole canvas */ }
    for (const k of ["x0", "y0", "x1", "y1"]) if (!Number.isFinite(r[k])) r[k] = k === "x1" ? w : k === "y1" ? h : 0;
    SAFE.at = now; SAFE.w = w; SAFE.h = h; SAFE.r = r;
    return r;
  }
  // a panel centred in the free viewport (or at top y), moved below / beside anything to avoid
  function fitPanel(S0, pw, ph, pad, wantY) {
    let x = (S0.x0 + S0.x1) / 2 - pw / 2, y = wantY === undefined ? (S0.y0 + S0.y1) / 2 - ph / 2 : wantY;
    for (const o of S0.avoid || []) {
      if (!(x < o.x1 && x + pw > o.x0 && y < o.y1 && y + ph > o.y0)) continue;
      if (o.y0 <= S0.y0 + 1 && o.y1 + pad + ph <= S0.y1 - pad) { y = o.y1 + pad; continue; }         // under it
      if (o.y1 >= S0.y1 - 1 && o.y0 - pad - ph >= S0.y0 + pad) { y = o.y0 - pad - ph; continue; }    // above it
      if ((o.x0 + o.x1) / 2 < (S0.x0 + S0.x1) / 2) {                                                  // beside it
        const x0 = o.x1 + pad, room = S0.x1 - pad - x0;
        pw = Math.min(pw, room); x = x0 + (room - pw) / 2;
      } else {
        const x1 = o.x0 - pad, room = x1 - S0.x0 - pad;
        pw = Math.min(pw, room); x = S0.x0 + pad + (room - pw) / 2;
      }
    }
    return { x, y, w: pw, h: ph };
  }
  function layout(w, h, sc) {
    const S0 = safeRect(w, h), k = sc || 1;
    const pw = Math.min(330 * k, Math.max(200 * k, (S0.x1 - S0.x0) * 0.42));
    return { safe: Object.assign({}, S0, { avoid: (S0.avoid || []).map((o) => Object.assign({}, o)) }),
      sheet: { x: S0.x1 - pw - 14 * k, y: S0.y0 + 14 * k, w: pw },
      title: { x: (S0.x0 + S0.x1) / 2, y: Math.max(h * 0.3, S0.y0 + 170 * k) },
      boss: { x: (S0.x0 + S0.x1) / 2, y: S0.y1 - 62 * k, w: Math.min(460 * k, (S0.x1 - S0.x0) * 0.6) } };
  }
  function wrapText(c, text, maxW) {
    const words = String(text).split(/\s+/), lines = [];
    let line = "";
    for (const wd of words) {
      const t = line ? line + " " + wd : wd;
      if (line && c.measureText(t).width > maxW) { lines.push(line); line = wd; } else line = t;
    }
    if (line) lines.push(line);
    return lines;
  }
  function panel(c, x, y, w, h) {
    c.fillStyle = COL.panel; c.fillRect(x, y, w, h);
    c.fillStyle = COL.rule; c.fillRect(x, y, 2, h);
  }

  function drawSheet(c, w, h, sc) {
    MD.sheetBottom = null;
    if (MD.card || MD.complete || MD.title > 0) return;
    const Lo = layout(w, h, sc), x = Lo.sheet.x, y = Lo.sheet.y, pw = Lo.sheet.w, pad = 12 * sc;
    const rows = [];
    for (const o of MD.obj) {
      if (o.state === "locked" && rows.filter((r) => r.o.state === "locked").length >= 2) continue;
      rows.push({ o, detail: o.state === "active" });
    }
    const warn = [];
    for (const T of MD.traps) {
      if (T.state !== 1 || T.fuse <= 0) continue;
      if (T.kind === "lockdown_door") warn.push("LOCKDOWN " + mmss(T.fuse / 60) + "  ·  " + human(T.def.box));
      else if (T.kind === "explosive") warn.push("RIGGED CHARGE " + mmss(T.fuse / 60) + "  ·  GET CLEAR");
      else if (T.kind === "delta_strike") warn.push("DELTA SQUAD INBOUND " + mmss(T.fuse / 60));
      else if (T.kind === "elite_guards") warn.push("GRID ELITES INBOUND " + mmss(T.fuse / 60));
    }
    const rh = 19 * sc, dh = 16 * sc;
    const ph = pad * 2 + 20 * sc + rows.length * rh + rows.filter((r) => r.detail).length * dh + warn.length * rh + 18 * sc;
    panel(c, x, y, pw, ph);
    c.textBaseline = "middle"; c.textAlign = "left";
    let yy = y + pad + 8 * sc;
    font(c, 11 * sc, 700); c.fillStyle = COL.amber;
    c.fillText("OBJECTIVES", x + pad, yy);
    font(c, 11 * sc, 500, true); c.fillStyle = COL.dim; c.textAlign = "right";
    c.fillText(mmss(MD.elapsed) + (MD.st.par_seconds ? "  /  PAR " + mmss(MD.st.par_seconds) : ""), x + pw - pad, yy);
    c.textAlign = "left";
    yy += 20 * sc;
    for (const r of rows) {
      const o = r.o;
      const mark = o.state === "done" ? "✓" : o.state === "active" ? "▸" : "·";
      font(c, 13 * sc, o.state === "active" ? 700 : 500);
      c.fillStyle = o.state === "done" ? COL.done : o.state === "active" ? COL.ink : COL.faint;
      c.fillText(mark, x + pad, yy);
      let label = objLabel(o);
      while (label.length > 4 && c.measureText(label).width > pw - pad * 2 - 18 * sc) label = label.slice(0, -2);
      c.fillText(label, x + pad + 16 * sc, yy);
      yy += rh;
      if (r.detail) {
        font(c, 11 * sc, 500, true);
        c.fillStyle = o.heatBlocked ? COL.red : COL.dim;
        let d = objDetail(o);
        while (d.length > 4 && c.measureText(d).width > pw - pad * 2 - 16 * sc) d = d.slice(0, -2);
        c.fillText(d, x + pad + 16 * sc, yy - 3 * sc);
        yy += dh;
      }
    }
    for (const wl of warn) {
      font(c, 12 * sc, 700, true);
      c.fillStyle = (Math.floor(LIVE.time * 3) % 2) ? COL.red : "rgba(255,170,150,1)";
      c.fillText("⚠ " + wl, x + pad, yy);
      yy += rh;
    }
    font(c, 10 * sc, 500, true); c.fillStyle = COL.faint;
    c.fillText("M  LEVELS", x + pad, yy + 2 * sc);
    MD.sheetBottom = y + ph;
  }

  // the level runtime draws its toasts across the top centre, where the sheet sits on a campaign
  // level: the director takes them over (same look) and stacks them under the sheet instead
  function drawToasts(c, w, h, list) {
    const sc = Math.min(w / 1280, h / 720) || 1;
    const S0 = safeRect(w, h), cx = (S0.x0 + S0.x1) / 2;
    const maxW = Math.min(620 * sc, (S0.x1 - S0.x0) - 40 * sc);
    let ty = Math.max(MD.sheetBottom ? MD.sheetBottom + 26 * sc : S0.y0 + 40 * sc, h * 0.24);
    if (MD.complete) ty = Math.max(ty, layout(w, h, sc).title.y + 48 * sc);          // under the MISSION COMPLETE banner
    for (const o of S0.avoid || []) if (ty < o.y1 + 20 * sc && cx - maxW / 2 < o.x1 && cx + maxW / 2 > o.x0) ty = Math.max(ty, o.y1 + 24 * sc);
    c.save();
    c.setTransform(1, 0, 0, 1, 0, 0);
    c.textAlign = "center"; c.textBaseline = "alphabetic";
    for (const t of list) {
      c.globalAlpha = clampN(Math.min(t.life, t.max - t.life) * 3, 0, 1);
      c.font = `700 ${Math.round(17 * sc)}px ui-monospace, monospace`;
      c.fillStyle = "rgba(255,226,140,1)";
      let head = String(t.text);
      while (head.length > 4 && c.measureText(head).width > maxW) head = head.slice(0, -2);
      c.fillText(head, cx, ty);
      if (t.sub) {
        c.font = `${Math.round(13 * sc)}px ui-monospace, monospace`;
        c.fillStyle = "rgba(225,232,240,1)";
        const lines = wrapText(c, t.sub, maxW);
        lines.forEach((L, i) => c.fillText(L, cx, ty + 22 * sc + i * 18 * sc));
        ty += 22 * sc + lines.length * 18 * sc + 12 * sc;
      } else ty += 34 * sc;
    }
    c.restore();
  }

  function drawMarker(c, w, h, sc) {
    const o = current();
    if (!o || MD.card || LIVE.player.dead) return;
    const p = objTarget(o);
    if (!p || typeof LV.viewProj !== "function") return;
    const { vp } = LV.viewProj(w, h);
    let x = vp[0] * p[0] + vp[4] * p[1] + vp[8] * p[2] + vp[12];
    let y = vp[1] * p[0] + vp[5] * p[1] + vp[9] * p[2] + vp[13];
    let ww = vp[3] * p[0] + vp[7] * p[1] + vp[11] * p[2] + vp[15];
    const behind = ww < 0.08;
    if (behind) { x = -x; y = -y; ww = Math.max(0.08, Math.abs(ww)); }
    let sx = (x / ww * 0.5 + 0.5) * w, sy = (0.5 - y / ww * 0.5) * h;
    const S0 = safeRect(w, h), m = 26 * sc;
    const cx = (S0.x0 + S0.x1) / 2, cy = (S0.y0 + S0.y1) / 2;
    let edge = behind;
    if (!(sx > S0.x0 + m && sx < S0.x1 - m && sy > S0.y0 + m && sy < S0.y1 - m)) edge = true;
    if (edge) {
      const dx = sx - cx, dy = sy - cy;
      const kx = Math.abs(dx) > 1e-3 ? ((dx > 0 ? S0.x1 - m : S0.x0 + m) - cx) / dx : Infinity;
      const ky = Math.abs(dy) > 1e-3 ? ((dy > 0 ? S0.y1 - m : S0.y0 + m) - cy) / dy : Infinity;
      const k = Math.min(kx, ky);
      if (!Number.isFinite(k)) return;
      sx = cx + dx * k; sy = cy + dy * k;
      for (const o of S0.avoid || []) if (sx > o.x0 - m && sx < o.x1 + m && sy > o.y0 - m && sy < o.y1 + m) sy = o.y1 + m;
    }
    const P = LIVE.player, d = Math.round(Math.hypot(p[0] - P.pos[0], p[2] - P.pos[2]));
    c.save();
    c.translate(sx, sy);
    c.strokeStyle = COL.amber; c.lineWidth = Math.max(1.2, 1.8 * sc);
    c.beginPath(); c.moveTo(0, -8 * sc); c.lineTo(7 * sc, 0); c.lineTo(0, 8 * sc); c.lineTo(-7 * sc, 0); c.closePath(); c.stroke();
    c.fillStyle = "rgba(255,196,106,0.25)"; c.fill();
    if (edge) {
      const ang = Math.atan2(sy - cy, sx - cx);
      c.rotate(ang);
      c.fillStyle = COL.amber;
      c.beginPath(); c.moveTo(16 * sc, 0); c.lineTo(10 * sc, -5 * sc); c.lineTo(10 * sc, 5 * sc); c.closePath(); c.fill();
    }
    c.restore();
    font(c, 11 * sc, 600, true); c.textAlign = "center"; c.textBaseline = "top";
    c.fillStyle = COL.amber; c.fillText(d + " M", sx, sy + 11 * sc);
    c.textAlign = "left";
  }

  function drawPrompt(c, w, h, sc) {
    const P = LIVE.player;
    if (P.dead || MD.card || !MD.prompt) return;
    const x = w / 2, y = h / 2 + 92 * sc;
    c.textAlign = "center"; c.textBaseline = "middle";
    if (MD.prompt === "interact") {
      const o = (MD.ia && MD.ia.o) || activeInteract();
      if (!o) return;
      const t = MD.ia ? clampN(MD.ia.t / TUNE.interactSecs, 0, 1) : 0;
      const label = "HOLD E  " + objLabel(o) + (o.heatBlocked ? "  -  HEAT TOO HIGH" : "");
      font(c, 14 * sc, 700, true);
      const tw = c.measureText(label).width + 30 * sc;
      c.fillStyle = "rgba(0,0,0,.5)"; c.fillRect(x - tw / 2, y - 15 * sc, tw, 30 * sc);
      c.fillStyle = o.heatBlocked ? COL.red : COL.ink; c.fillText(label, x, y - 2 * sc);
      c.fillStyle = "rgba(255,255,255,.15)"; c.fillRect(x - tw / 2 + 8 * sc, y + 9 * sc, tw - 16 * sc, 3 * sc);
      c.fillStyle = COL.amber; c.fillRect(x - tw / 2 + 8 * sc, y + 9 * sc, (tw - 16 * sc) * t, 3 * sc);
    } else {
      font(c, 13 * sc, 700, true);
      const tw = c.measureText(MD.prompt).width + 28 * sc;
      c.fillStyle = "rgba(0,0,0,.5)"; c.fillRect(x - tw / 2, y - 14 * sc, tw, 26 * sc);
      c.fillStyle = MD.prompt.indexOf("EXECUTE") >= 0 || MD.prompt.indexOf("FINISHER") >= 0 ? "rgba(255,120,110,.98)" : COL.ink;
      c.fillText(MD.prompt, x, y);
    }
    c.textAlign = "left";
  }

  function bossShown(a) {
    const m = a.md, P = LIVE.player;
    if (a.dead || !m || !m.boss) return false;
    if (m.boss === "phantom" && m.camo && !m.alerted) return false;
    return (m.alerted || a.state !== "patrol" || a.hp < a.maxHp) && distXZ(a.pos, P.pos) < 60;
  }
  function drawBossBars(c, w, h, sc) {
    if (MD.card) return;
    const list = bosses().filter(bossShown).slice(0, 2);
    const Lo = layout(w, h, sc);
    list.forEach((a, i) => {
      const m = a.md, bw = Lo.boss.w, x = Lo.boss.x - bw / 2, y = Lo.boss.y - i * 40 * sc;
      const f = clampN(a.hp / Math.max(1, a.maxHp), 0, 1);
      font(c, 12 * sc, 700); c.textBaseline = "middle"; c.textAlign = "left"; c.fillStyle = COL.ink;
      c.fillText(BOSS_NAMES[m.boss], x, y - 11 * sc);
      const tag = m.boss === "raptor" ? (m.plated ? "PLATED - BLAST, COLLAPSE OR VENOM BLADE" : "ARMOUR SHEARED")
        : m.boss === "winters" ? "EXO-FRAME - ONLY THE BLADE, FROM BEHIND" : (m.camo ? "CAMOUFLAGED" : "REVEALED");
      font(c, 10 * sc, 600, true); c.textAlign = "right";
      c.fillStyle = m.boss === "raptor" && m.plated ? COL.amber : COL.dim;
      c.fillText(tag, x + bw, y - 11 * sc);
      c.textAlign = "left";
      c.fillStyle = "rgba(0,0,0,.55)"; c.fillRect(x, y - 3 * sc, bw, 9 * sc);
      c.fillStyle = m.boss === "raptor" && m.plated ? "rgba(190,196,210,.95)" : "rgba(214,58,52,.95)";
      c.fillRect(x + 1, y - 2 * sc, (bw - 2) * f, 7 * sc);
      if (m.boss === "raptor" && m.plated) {
        c.fillStyle = "rgba(0,0,0,.6)";
        for (let k = 1; k < 3; k++) c.fillRect(x + bw * k / 3, y - 3 * sc, 2, 9 * sc);
      }
    });
  }

  function drawDeath(c, w, h, sc) {
    const P = LIVE.player;
    if (!P.dead) return;
    const why = MD.deathReason || "KIRA DOWN";
    const cp = LV.checkpoint ? human(LV.checkpoint.id) : "THE START";
    c.textAlign = "center"; c.textBaseline = "middle";
    font(c, 14 * sc, 700, true); c.fillStyle = "rgba(255,200,190,.95)";
    c.fillText(why, w / 2, h / 2 + 50 * sc);
    font(c, 11 * sc, 500, true); c.fillStyle = COL.dim;
    c.fillText("BACK TO " + cp + " - THE MISSION KEEPS WHAT YOU HAVE DONE", w / 2, h / 2 + 72 * sc);
    c.textAlign = "left";
  }

  function drawTitle(c, w, h, sc) {
    if (MD.title <= 0 || MD.card) return;
    const a = clampN(Math.min((TUNE.titleSecs - MD.title) * 1.6, MD.title * 0.8), 0, 1);
    const Lo = layout(w, h, sc), S0 = Lo.safe;
    const want = Lo.title.y - 44 * sc;
    // title, subtitle, the briefing wrapped to the card, the first objective, the skip hint
    font(c, 14 * sc, 400);
    let bw = Math.min(708 * sc, (S0.x1 - S0.x0) - 12 * sc), brief = [], bh = 0, box = null;
    for (let pass = 0; pass < 2; pass++) {
      brief = MD.st.briefing ? wrapText(c, MD.st.briefing, bw - 48 * sc) : [];
      bh = 162 * sc + brief.length * 20 * sc;
      box = fitPanel(S0, bw, bh, 10 * sc, want);
      if (box.w === bw) break;
      bw = box.w;
    }
    const bx = box.x, by = box.y, cx = bx + box.w / 2;
    c.globalAlpha = a;
    c.fillStyle = "rgba(4,6,9,0.55)"; c.fillRect(bx, by, box.w, bh);
    c.fillStyle = COL.rule; c.fillRect(bx, by, box.w, 2);
    c.textAlign = "center"; c.textBaseline = "middle";
    font(c, 32 * sc, 300); c.fillStyle = "rgba(246,244,238,1)";
    c.fillText(MD.st.title || human(MD.lvl.mission), cx, by + 44 * sc);
    font(c, 13 * sc, 600); c.fillStyle = COL.amber;
    c.fillText(String(MD.st.subtitle || human(MD.lvl.district)).toUpperCase(), cx, by + 74 * sc);
    font(c, 14 * sc, 400); c.fillStyle = "rgba(220,226,232,.92)";
    brief.forEach((L, i) => c.fillText(L, cx, by + 104 * sc + i * 20 * sc));
    const o = current();
    if (o) { font(c, 12 * sc, 600, true); c.fillStyle = COL.ink; c.fillText("OBJECTIVE  ·  " + objLabel(o), cx, by + 112 * sc + brief.length * 20 * sc); }
    font(c, 10 * sc, 500, true); c.fillStyle = COL.faint;
    c.fillText("ENTER  SKIP", cx, by + bh - 18 * sc);
    c.textAlign = "left"; c.globalAlpha = 1;
  }

  function drawBanner(c, w, h, sc) {
    if (MD.card || !MD.complete) return;
    MD.bannerT = Math.max(0, MD.bannerT - 1 / 60);
    const Lo = layout(w, h, sc);
    c.textAlign = "center"; c.textBaseline = "middle";
    if (MD.arrest) {
      const t = MD.arrest.t, S0 = Lo.safe;
      const bar = clampN(t * 1.5, 0, 1) * 54 * sc;
      c.fillStyle = "rgba(0,0,0,0.92)";
      c.fillRect(S0.x0, S0.y0, S0.x1 - S0.x0, bar); c.fillRect(S0.x0, S0.y1 - bar, S0.x1 - S0.x0, bar);
      const lines = ["DELTA SQUAD - BY ORDER OF THE SHERIFF", "KIRA RAYNE HUNTER, YOU ARE UNDER ARREST.", "EXTRADITION ORDERED."];
      lines.forEach((L, i) => {
        const k = clampN((t - 0.6 - i * 1.3) * 1.5, 0, 1);
        if (k <= 0) return;
        c.globalAlpha = k;
        font(c, (i === 1 ? 22 : 14) * sc, i === 1 ? 300 : 600); c.fillStyle = i === 0 ? COL.amber : "rgba(244,242,236,1)";
        c.fillText(L, Lo.title.x, Lo.title.y + i * 34 * sc);
      });
      c.globalAlpha = 1;
    } else {
      const k = clampN(Math.min((TUNE.outroSecs + 1 - MD.bannerT) * 3, 1), 0, 1);
      c.globalAlpha = k;
      font(c, 30 * sc, 300); c.fillStyle = "rgba(246,244,238,1)";
      c.fillText("MISSION COMPLETE", Lo.title.x, Lo.title.y);
      c.globalAlpha = 1;
    }
    c.textAlign = "left";
  }

  function drawCard(c, w, h, sc) {
    const R = MD.card;
    if (!R) return;
    const S0 = safeRect(w, h);
    c.fillStyle = "rgba(0,0,0,.62)"; c.fillRect(0, 0, w, h);
    const box = fitPanel(S0, Math.min(640 * sc, (S0.x1 - S0.x0) - 30 * sc), Math.min(560 * sc, (S0.y1 - S0.y0) - 20 * sc), 10 * sc);
    const pw = box.w, ph = box.h, x = box.x, y = box.y, pad = 30 * sc;
    c.fillStyle = "rgba(9,12,16,0.94)"; c.fillRect(x, y, pw, ph);
    c.fillStyle = COL.rule; c.fillRect(x, y, pw, 2);
    c.textBaseline = "middle"; c.textAlign = "left";
    font(c, 12 * sc, 700); c.fillStyle = COL.amber;
    c.fillText(R.arrested ? "MISSION COMPLETE  ·  THE ENDING" : "MISSION COMPLETE", x + pad, y + 30 * sc);
    font(c, 24 * sc, 300); c.fillStyle = COL.ink;
    c.fillText(R.title, x + pad, y + 60 * sc);
    font(c, 12 * sc, 500); c.fillStyle = COL.dim;
    c.fillText(String(R.subtitle).toUpperCase(), x + pad, y + 84 * sc);
    let yy = y + 120 * sc;
    const row = (k, v, col) => {
      font(c, 13 * sc, 500, true); c.fillStyle = COL.dim; c.textAlign = "left"; c.fillText(k, x + pad, yy);
      font(c, 13 * sc, 700, true); c.fillStyle = col || COL.ink; c.textAlign = "right"; c.fillText(v, x + pw * 0.62, yy);
      c.textAlign = "left"; yy += 25 * sc;
    };
    row("TIME", mmss(R.time) + "   PAR " + mmss(R.par), R.time <= R.par ? COL.done : undefined);
    row("KILLS", R.kills + (R.takedowns ? "   (" + R.takedowns + " SILENT)" : ""));
    row("ALARMS RAISED", String(R.alarms), R.alarms ? COL.red : COL.done);
    row("PEAK HEAT", stars(R.peakHeat), R.peakHeat >= 4 ? COL.red : COL.amber);
    row("WINTERS FILES", R.files + " / " + R.filesMax, R.filesMax && R.files === R.filesMax ? COL.done : undefined);
    row("DEATHS", String(R.deaths), R.deaths ? COL.red : COL.done);
    row("OBJECTIVES", R.objectives + " / " + R.objectivesMax);
    // the grade
    const gx = x + pw * 0.82, gy = y + 190 * sc;
    c.textAlign = "center";
    font(c, 84 * sc, 200); c.fillStyle = R.grade === "S" || R.grade === "A" ? COL.amber : COL.ink;
    c.fillText(R.grade, gx, gy);
    font(c, 11 * sc, 700); c.fillStyle = COL.dim;
    c.fillText(R.gradeLabel, gx, gy + 58 * sc);
    font(c, 10 * sc, 500, true); c.fillStyle = COL.faint;
    c.fillText("SCORE " + R.score, gx, gy + 76 * sc);
    c.textAlign = "left";
    if (R.epilogue) {
      font(c, 13 * sc, 400); c.fillStyle = "rgba(230,226,216,.95)";
      wrapText(c, R.epilogue, pw - pad * 2).slice(0, 3).forEach((L, i) => c.fillText(L, x + pad, yy + 8 * sc + i * 19 * sc));
    }
    font(c, 12 * sc, 600, true); c.fillStyle = COL.ink; c.textAlign = "center";
    const nextTxt = R.next ? "ENTER  NEXT: " + R.nextTitle : "ENTER  LEVEL SELECT";
    c.fillText(nextTxt + "      T  RETRY      M  LEVELS", x + pw / 2, y + ph - 26 * sc);
    c.textAlign = "left";
  }

  function drawSelect(c, w, h) {
    const S1 = MD.sel;
    if (!S1.open) return;
    const sc = Math.min(w / 1280, h / 720) || 1;
    const S0 = safeRect(w, h), items = S1.items || [];
    c.save();
    c.setTransform(1, 0, 0, 1, 0, 0);
    c.globalAlpha = 1;
    c.fillStyle = "rgba(0,0,0,.6)"; c.fillRect(0, 0, w, h);
    const rh = 44 * sc;
    const box = fitPanel(S0, Math.min(600 * sc, (S0.x1 - S0.x0) - 30 * sc), Math.min(110 * sc + items.length * rh, (S0.y1 - S0.y0) - 20 * sc), 10 * sc);
    const pw = box.w, ph = box.h, x = box.x, y = box.y, pad = 26 * sc;
    c.fillStyle = "rgba(9,12,16,0.95)"; c.fillRect(x, y, pw, ph);
    c.fillStyle = COL.rule; c.fillRect(x, y, pw, 2);
    c.textBaseline = "middle"; c.textAlign = "left";
    font(c, 12 * sc, 700); c.fillStyle = COL.amber;
    c.fillText("PROJECT SCORPION  ·  LEVEL SELECT", x + pad, y + 28 * sc);
    if (S1.note) { font(c, 11 * sc, 600, true); c.fillStyle = COL.done; c.textAlign = "right"; c.fillText(S1.note, x + pw - pad, y + 28 * sc); c.textAlign = "left"; }
    const cur = LV.active ? LV.active.id : "rainline";
    items.forEach((it, i) => {
      const yy = y + 62 * sc + i * rh;
      if (yy + rh > y + ph - 30 * sc) return;
      if (i === S1.index) { c.fillStyle = "rgba(255,196,106,0.14)"; c.fillRect(x + 10 * sc, yy - 6 * sc, pw - 20 * sc, rh - 4 * sc); c.fillStyle = COL.amber; c.fillRect(x + 10 * sc, yy - 6 * sc, 3, rh - 4 * sc); }
      font(c, 15 * sc, i === S1.index ? 600 : 400); c.fillStyle = i === S1.index ? COL.ink : "rgba(214,220,228,.85)";
      c.fillText(it.title, x + pad + 8 * sc, yy + 6 * sc);
      font(c, 10 * sc, 500, true); c.fillStyle = COL.dim;
      c.fillText(String(it.sub || "").toUpperCase().slice(0, 70), x + pad + 8 * sc, yy + 23 * sc);
      if (it.id === cur) { c.textAlign = "right"; font(c, 10 * sc, 700, true); c.fillStyle = COL.done; c.fillText("NOW PLAYING", x + pw - pad, yy + 6 * sc); c.textAlign = "left"; }
    });
    font(c, 11 * sc, 600, true); c.fillStyle = COL.dim; c.textAlign = "center";
    c.fillText("↑ ↓  CHOOSE      ENTER  PLAY      M / ESC  CLOSE", x + pw / 2, y + ph - 18 * sc);
    c.restore();
  }

  LV.hud.push((c, w, h, sc) => {
    if (!MD.active) return;
    drawMarker(c, w, h, sc);
    drawSheet(c, w, h, sc);
    drawPrompt(c, w, h, sc);
    drawBossBars(c, w, h, sc);
    drawDeath(c, w, h, sc);
    drawTitle(c, w, h, sc);
    drawBanner(c, w, h, sc);
    drawCard(c, w, h, sc);
  });
  // the level select draws over everything, on any level (Rainline and Level 1 included)
  wrapM("drawLiveHud", function () {
    let stash = null;
    if (on() && LIVE.on && LV.toasts && LV.toasts.length) { stash = LV.toasts; LV.toasts = []; }
    // a paused card does not age them, and the arrest is a cutscene: keep them off both
    const showToasts = stash && !MD.card && !MD.sel.open && !MD.arrest;
    let r;
    try { r = PREV.drawLiveHud(); } finally { if (stash) LV.toasts = stash; }
    if (showToasts && typeof hud2d !== "undefined" && hud2d && typeof hud !== "undefined" && hud) {
      try { drawToasts(hud2d, hud.width, hud.height, stash); } catch (e) { if (typeof console !== "undefined") console.warn("GFMission toasts", e); }
    }
    if (MD.sel.open && typeof hud2d !== "undefined" && hud2d && typeof hud !== "undefined" && hud) {
      try { drawSelect(hud2d, hud.width, hud.height); } catch (e) { if (typeof console !== "undefined") console.warn("GFMission select", e); }
    }
    return r;
  });

  // ===========================================================================
  //  events
  // ===========================================================================
  LV.on("reset", (lvl) => reset(lvl));
  LV.on("load", (lvl) => { if (!lvl) { MD.active = false; MD.card = null; unpause(); } });
  LV.on("tick", tick);
  LV.on("takedown", (a) => { if (MD.active && a && !a.mdKilledBy) { a.mdKilledBy = "blade"; MD.stats.takedowns++; } });
  LV.on("kill", (k) => {
    if (!MD.active || !k || !k.agent) return;
    const a = k.agent, m = annotate(a);
    // the runtime's collapse crushes whoever is under a falling member; the plated RAPTOR loses the
    // plating instead (simulation.hpp debris_on_bosses) and the General's frame holds (min 1 HP)
    if (k.how === "collapse" && (m.boss === "winters" || (m.boss === "raptor" && m.plated))) {
      const hp = fin(m.lastHp, a.maxHp);
      if (m.boss === "winters" || hp - TUNE.raptorStrip > 0) {
        a.dead = false; a.crushed = false; LIVE.kills = Math.max(0, LIVE.kills - 1);
        if (m.boss === "winters") { a.hp = Math.max(1, hp - TUNE.raptorStrip); m.alerted = true; }
        else { a.hp = hp; stripRaptor(a, TUNE.raptorStrip, "STRUCTURAL COLLAPSE"); }
        return;
      }
    }
    if (!a.mdKilledBy) a.mdKilledBy = MD.pendingBy || (k.how === "takedown" ? "blade" : k.how === "weapon" ? "gun" : k.how);
  });
  LV.on("death", () => {
    if (!MD.active) return;
    MD.stats.deaths++;
    const P = LIVE.player;
    const recent = MD.lastHurt && LIVE.time - MD.lastHurt.t < 4 ? MD.lastHurt.why : null;
    MD.deathReason = P.pos[1] < -6 ? "FELL" : recent || "KIRA DOWN";
  });
  LV.on("respawn", () => {
    MD.deathReason = null; MD.lastHurt = null;
    if (!MD.active) return;
    // the frozen cordon stays put; the phantom goes back into the shimmer
    for (const a of LIVE.agents) if (a.md && a.md.boss === "phantom") { a.md.alerted = false; a.md.reveal = 0; }
  });

  // ===========================================================================
  //  input: M level select (anywhere), Enter / T / R on the card, Enter skips the briefing
  // ===========================================================================
  if (typeof window !== "undefined" && typeof window.addEventListener === "function") {
    window.addEventListener("keydown", (e) => {
      if (!LIVE.on || (typeof DEV !== "undefined" && DEV.open)) return;
      if (typeof BOOTGATE !== "undefined" && BOOTGATE.shown) return;
      const k = (e.key || "").toLowerCase();
      const stop = () => { if (e.preventDefault) e.preventDefault(); };
      if (MD.sel.open) {
        if (k === "m" || k === "escape") { closeSelect(false); stop(); }
        else if (k === "arrowup" || k === "w") { selectMove(-1); stop(); }
        else if (k === "arrowdown" || k === "s") { selectMove(1); stop(); }
        else if (k === "enter" && !e.repeat) { selectPick(); stop(); }
        return;
      }
      if (k === "m" && !e.repeat) { openSelect(); stop(); return; }
      if (!on()) return;
      if (MD.card) {
        if (k === "enter" && !e.repeat) { continueOn(); stop(); }
        else if ((k === "t" || k === "r") && !e.repeat) { retry(); stop(); }
        return;
      }
      if (k === "enter" && MD.title > 0) { MD.title = 0; stop(); }
    });
  }

  // ===========================================================================
  //  API (tools/ci/check_missions.js, the dev console)
  // ===========================================================================
  const objView = (o) => ({ id: o.id, type: o.type, state: o.state, progress: o.progress, need: o.need, label: objLabel(o),
    detail: objDetail(o), requires: o.requires.slice(), volume: o.volume, target: o.target, maxHeat: o.maxHeat,
    heatBlocked: o.heatBlocked, forced: o.forced });
  const api = {
    state: () => ({
      active: MD.active, level: MD.lvl ? MD.lvl.id : null, title: MD.st ? MD.st.title || null : null,
      elapsed: MD.elapsed, titleCard: MD.title > 0, complete: MD.complete, card: MD.card,
      phase: !MD.active ? "inactive" : MD.card ? "card" : MD.arrest ? "arrest" : MD.complete ? "outro" : MD.title > 0 ? "briefing" : "play",
      current: current() ? current().id : null, objectives: MD.obj.map(objView),
      traps: MD.traps.map((T) => ({ i: T.i, kind: T.kind, trigger: T.trigger, state: T.state, fuse: T.fuse, spawned: T.spawned.length,
        box: T.def.box || null, portal: T.def.portal || null })),
      bosses: bosses().map((a) => ({ name: a.name, boss: a.md.boss, hp: a.hp, maxHp: a.maxHp, dead: a.dead, camo: !!a.md.camo,
        reveal: a.md.reveal, plated: !!a.md.plated, alerted: !!a.md.alerted, killedBy: a.mdKilledBy || null })),
      stats: MD.stats ? JSON.parse(JSON.stringify(MD.stats)) : null, arrest: !!MD.arrest, deathReason: MD.deathReason,
      prompt: MD.prompt, interact: MD.ia ? MD.ia.t : 0, paused: LIVE.paused, pausedBy: MD.pausedBy,
      select: { open: MD.sel.open, index: MD.sel.index, items: (MD.sel.items || []).map((it) => it.id), note: MD.sel.note },
    }),
    objectives: () => MD.obj.map(objView),
    complete: (id) => forceComplete(id),
    completeAll: () => { let n = 0; for (const o of MD.obj.slice()) if (forceComplete(o.id)) n++; return n; },
    fireTrap: (i) => { const T = MD.traps[i]; if (!T || T.state === 2) return false; T.state = 2; T.firedAt = LIVE.time; MD.stats.trapsFired++; fireTrap(T); return true; },
    spawn: (o) => spawnAgent(Object.assign({ team: "delta", hp: TUNE.deltaHp, role: "rifleman" }, o || {})),
    boss: (name) => bosses().find((a) => a.name === name || a.md.boss === name) || null,
    team: (a) => (a && a.md ? a.md.team : null),
    cqc: (a, ghost) => bossCqc(a, !!ghost),
    interact: () => G.toggleMount(),
    showCard, continueOn, retry,
    select: { open: openSelect, close: () => closeSelect(false), move: selectMove, pick: selectPick, items: levelItems },
    load: (id) => loadLevel(id),
    layout: (w, h, sc) => layout(w, h, sc),
    labels: { objective: (id) => (MD.byId.get(id) ? objLabel(MD.byId.get(id)) : null), level: levelTitle },
    tune: TUNE, director: MD,
  };
  if (typeof window !== "undefined" && window.__studio) window.__studio.mission = api;
  G.__gfMissionApi = api;

  // the level runtime may already have loaded a level (#level=<id>) before this script ran
  if (LV.active && !LV.suspended) reset(LV.active);
})();
