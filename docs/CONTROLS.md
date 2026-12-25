# CONTROLS — auto-detecting the host and every attached device, with no setup screen

**Date:** 2026-10-27 · **Module:** `src/input/{devices,touch,input_router}.hpp` · **Data:**
`content/data/input_profiles.cfg` · **Fixture:** `content/golden/input_routing.json`
**Lab:** `viewer/controls_lab.html` · **Gates:** 15–17 in `scripts/test.sh`
**Claim policy:** the same as `PORTABILITY.md` — every statement below is either *probed by a test on
this machine* (with the number), or *labelled as a hardware/transport limit we have not shipped*.

---

## 0. The short answer

The requirement was: whatever the host is and whatever is plugged into it — a DualSense Edge over
USB or Bluetooth, an Xbox pad, a Switch Pro, a Steam Deck, PSVR2 Sense controllers, a Vision Pro
with nothing but eyes and hands, a mouse and keyboard, or a bare touchscreen — the game must come up
with the right bindings on the **first** input, with no menu, and nothing held down may be lost when
the device changes mid-session.

That is now four testable pieces, all in the tree:

| Layer | File | What it decides | How it is proven |
|---|---|---|---|
| Device database | `src/input/devices.hpp` | which of 17 data-defined profiles a `DeviceDescriptor` resolves to | `[devicedb]` + 6 fixture scenarios |
| Touch layout | `src/input/touch.hpp` | where movement, look and 8 action targets sit on any screen | `[touch] [layout]` over 6 geometries × 2 hands |
| Router | `src/input/input_router.hpp` | physical → semantic → `sim::CommandFrame`, 4 schemes | `[router]` + fixture replay in C++ **and** JS |
| Cross-language golden | `content/golden/input_routing.json` | the exact frames the C++ router emits | gate 15 (`check_input_golden.sh`) + gate 17 (`check_controls.js`) |

Since WS-2 (2026-11-02) the *transport* layer exists for Linux, Windows and the web: evdev + hidraw,
WM_INPUT + XInput + HID output, and Gamepad API + Pointer Events + WebHID inside the studio's live loop.
§8 lists what each platform has, how it is proven, and what still needs hardware or another OS.

---

## 1. One ingress, four schemes

Every device is routed into the same struct — `sim::CommandFrame` (12 fields, `operator==` for the
replay comparison). There is no "touch input system" and "gamepad input system"; there is one
semantic vocabulary of 10 actions, and four ways to fill it:

```
Scheme::KeyMouse   W/A/S/D + mouse        -> CommandFrame
Scheme::Gamepad    any pad, any mapping   -> CommandFrame
Scheme::Touch      multi-touch + layout   -> CommandFrame
Scheme::Xr         gaze + pinch + hand    -> CommandFrame
```

Actions: `move_x, move_z, aim_yaw, aim_pitch, fire, fire_left, swap, crouch, sprint, venom, mount,
interact`. `fire`/`fire_left` are the dual-wield triggers; the simulation never learns which thumb,
trigger or finger produced them.

**Semantic, never physical.** Profiles bind 25 physical semantics (`south/east/west/north`, `l1`–`r3`,
`back/start/guide`, `dup`–`dright`, `touchpad`, `mute`, `paddle1`–`paddle4`, `pinch`, `gaze`) to
hardware. The router then maps semantics to actions. That indirection is what lets the same policies
(trigger hysteresis, sprint-while-aiming, venom hold) apply identically to a DualSense Edge paddle and
to a pinch-and-hold on a Vision Pro.

---

## 2. Detection without a driver zoo

The platform layer's only job is to fill one struct:

```cpp
struct DeviceDescriptor {
    uint16_t vid, pid;  Bus bus;  char name[64];
    DeviceKind hinted_kind;      // e.g. Touch, derived from a pointer event
    bool standard_mapping;       // web Gamepad: mapping == "standard"
    bool xr_standard_mapping;    // web XR:  mapping == "xr-standard"
};
```

Resolution is a **scored** match, ordered exactly the way `SDL_GameControllerDB` has ordered it for
twenty years because that is the order that survives real hardware (`devices.hpp:369`):

| Score | Rule | Why it exists |
|---:|---|---|
| 100 | VID+PID+bus | DualSense Edge is *the same VID/PID* on USB and Bluetooth but a different report layout |
| 85 | VID+PID | the bus is unknown or unlisted (most Android/Linux stacks) |
| 70 | VID only (`pid == 0`) | vendor-specific fallbacks (e.g. all 8BitDo variants) |
| 55 | CRC16 of the name | GUID-parity fallback when a driver hides the descriptor |
| 52 | exact name (no VID) | driverless/Web Gamepad string match |
| 40 | name substring | "Wireless Controller" and friends |
| 30 | hinted kind | "something touch-shaped arrived" → the touch profile |
| 25 | `xr-standard` | WebXR controllers |
| 20 | `standard` | unknown pad that at least declares the W3C layout |
| — | profile `priority` added to every score, ties broken by it | lets a newer, more specific profile win over an older broad one |

There is **no null result**. If nothing scores, the last profile is a generic that still binds all 10
actions, so an unplugged-then-replugged mystery pad is playable rather than dead. `resolve()` is a
pure function of the descriptor and the loaded database — no clock, no allocation, no RNG.

Five probes, run by `--inputtest` on every build:

```
resolve DualSense Edge Wireless Controller -> dualsense-edge-playstation-5   OK
resolve Wireless Controller                -> dualsense-edge-playstation-5   OK   (BT variant)
resolve Xbox Wireless Controller           -> xbox-series                    OK
resolve Mystery Pad                        -> generic-standard-gamepad       OK
resolve Touch                              -> touch-handset                 OK
```

### The 17 profiles (`content/data/input_profiles.cfg`)

| id | kind | scheme | features that change behaviour |
|---|---|---|---|
| `dualsense-edge-playstation-5` | DualSense | gamepad | gyro, touchpad, adaptive, lightbar, player LEDs, mute, **4 paddles** |
| `dualsense-playstation-5` | DualSense | gamepad | gyro, touchpad, adaptive, lightbar, player LEDs, mute |
| `dualshock-4` / `dualshock-4-usb` | DualShock | gamepad | gyro, touchpad, lightbar (USB variant pins the bus) |
| `psvr2-sense` | Spatial | gamepad | spatial 6DoF + gyro; pose arrives, sticks still work |
| `xbox-series` / `xbox-one` | Xbox | gamepad | rumble, triggers 6/7 |
| `xbox-elite` | Xbox | gamepad | + 4 paddles |
| `xbox-adaptive` | Adaptive | gamepad | every input is a switch; bound to discrete buttons |
| `switch-pro` / `joycon-pair` | Switch | gamepad | gyro (Nintendo's axis order is remapped in `axes=`) |
| `steam-deck` | SteamDeck | gamepad | gyro + dual touchpads |
| `generic-standard-gamepad` | GamepadStandard | gamepad | the never-null fallback |
| `keyboard-mouse` | KeyboardMouse | keymouse | — |
| `touch-handset` | Touch | touch | touchscreen |
| `xr-hands-visionos` | XrHand | xr | hand tracking, no buttons at all |
| `xr-spatial-controller` | Spatial | xr | 6DoF controller with `xr-standard` mapping |

All 17 report `coverage 0x3FF FULL` — the mechanical definition of "perfectly configured": the same
bitmask test the M3 suite asserts for every profile (`[coverage]`), so a profile that forgets to bind
`interact` fails the build instead of failing a player.

---

## 3. Touchscreens as first class, not a port

This is the part that usually rots. Layout is **generated**, never hard-coded, and validated:

```
movement: thumb-side 38 % of the usable width, bottom 62 % of the usable height.
          A *floating* stick is born wherever the thumb lands inside it.
look:     everything on the other side — no dead pixels, any drag turns the camera.
actions:  an 8-cell disjoint size ladder in the opposite (bottom) corner,
          primary fire biggest, min 44 pt (Apple HIG) / 48 dp (Material).
margins:  the outer 24 px is system-gesture territory and is excluded from every
          live region (iOS edge-swipe cannot be disabled, so the target moves in).
```

The ladder steps `1.55 → 1.35 → 1.15 → 1.0 × min_target` and shrinks the gap `12 → 10 → 8 → 6 px`
until the grid fits the safe rect — it never goes below the platform minimum, so on a 320×480 screen
you get smaller buttons, never smaller-than-legal ones. `layout_valid()` is the acceptance predicate
(`touch.hpp:161`): every target inside the safe rect, every target ≥ min, no two targets overlapping,
no target inside the movement zone, movement and look zones disjoint.

Verified on 6 real geometries × 2 handedness = 12 layouts, **12/12 valid**, plus the same 12 in the
browser lab:

| screen | insets | note |
|---|---|---|
| 375×667 | top 20 | iPhone SE — the tightest case |
| 393×852 | 59/0/0/34 | iPhone 15 with notch + home indicator |
| 852×393 | 59/0/59/21 | landscape (notch left, indicator right) |
| 412×915 | 24/16 | Pixel 8 |
| 1024×1366 | 24/20 | iPad Pro |
| 320×480 | none | worst case |

Three behaviours are worth stating explicitly because each one was a real bug found by the tests:

1. **Buttons are hit-tested before the look surface.** A thumb resting on FIRE must fire, not start a
   camera drag. (Ordering, not geometry — the first failing test looked like a layout bug.)
2. **Button ownership is per pointer** (`touch_owner_[8]`). Two thumbs = move + fire; lifting the
   stick thumb releases movement only, and the fire latch survives.
3. **The stick rescales from `dead_out` once engaged.** Rescaling from `dead_in` after engagement
   snaps the output to zero inside the hysteresis band and chatters at 60 Hz.

`pointercancel`, `lostpointercapture`, `contextmenu`, `user-select`, `touch-action: none`,
`overscroll-behavior: contain` and the legacy click path are all handled in the lab's pointer layer
(`viewer/controls_lab.html`), because those are the seven ways a browser touch game breaks.

---

## 4. Gamepads: the same pad is two devices

Bluetooth and USB ship **different HID descriptors**, so one controller can be `mapping: "standard"`
on the cable and unmapped wirelessly. Both cases are covered: the fixture scenario
`dualsense-edge-usb` and profile `dualshock-4-usb` pin the bus, and `resolve Wireless Controller`
proves the Bluetooth name still lands on the Edge profile.

Trigger handling on top of that:

* analog triggers with **hysteresis** (press 0.35, release 0.25) — no chatter at the threshold;
* d-pad as `Src::Hat` for pads that report a hat, `Src::Button` for pads that report four buttons
  (SDL2 vs SDL3 d-pad numbering differs — the binding source makes that a data change, not code);
* **gyro aim** on any profile with `feat::Gyro`: body-frame yaw/pitch from `RawInput.gyro` with a
  0.03 rad/s dead band, additively blended with the right stick; `invert_y` applies to both;
* stick response: radial deadzone from the *profile*, quadratic curve, vector magnitude clamped so a
  diagonal never outruns a cardinal (the same clamp exists on the keyboard path).

Determinism rules that keep the router replayable: no clock, no RNG, `dt` clamped to 0.1 s, and the
only curve in the hot path is `t * t` (a multiply), so C++ and JavaScript produce identical floats.

---

## 5. XR: no buttons at all

visionOS hands the app **gaze + pinch**, never a raw gaze vector for security reasons, and never a
controller — so the gesture set has to cover all 10 actions on its own:

| Gesture | Action |
|---|---|
| gaze ray | `aim_yaw, aim_pitch` (direct, not accumulated — a head-mounted ray *is* the aim) |
| right pinch | `fire` (right-hand weapon) |
| left pinch | `fire_left` (left-hand weapon) |
| double pinch | `swap` |
| triple pinch | `interact` |
| pinch held > 0.6 s (36 ticks @ 60 Hz) | `venom` |
| wrist pushed forward (`hand_z > 0.30`) | `sprint` |
| hand lowered (`hand_y < −0.25`) | `crouch` (and suppresses sprint) |
| hand high + pinch (`hand_y > 0.10`, `hand_z > 0.25`) | `mount` |
| wrist offset from head (`hand_x/hand_y`, 0.012 dead band) | `move_x, move_z` |

A paired DualSense overrides the gestures the moment it reports — the same "auto-switch instead of a
Settings toggle" rule Apple states for visionOS games. PSVR2 Sense arrives on the same XR path with
its own sticks (`xr-spatial-controller`), because a 6DoF controller only needs the pose, not the
gesture set.

Note the sign convention that cost a round trip: `apply_move(x, y)` writes `move_z = -y`, and the XR
path passes `-clamp1(hy * scale)`, so the two negations cancel — **a lowered hand walks backwards**.
The JS port now mirrors that expression verbatim, which is exactly the kind of thing the
cross-language fixture catches and a screenshot does not.

---

## 6. Hot-plug: switching devices never loses a held input

`InputRouter::configure()` calls `release_all()`, which zeroes every latch (buttons, keys, triggers,
stick, look, touch owners, pinch timer). So:

* swapping pad → touch mid-sprint cannot leave `sprint` stuck;
* a disconnect while a trigger is held produces a clean `CommandFrame` on the next poll;
* `pointercancel` (an incoming call, a system gesture) leaves no stuck control — asserted directly.

The determinism suite then proves the whole thing is an input→output function: two routers fed the
same stream produce byte-identical frames, and the fixture replay in C++ and in JavaScript agree on
all 30 frames of the 6 scenarios.

---

## 7. Verification: what "bolted down" means here

| Gate | Command | Result on this machine |
|---|---|---|
| unit + integration suite | `./build/gridfall_tests` | **68 cases / 18,127 assertions, all pass** |
| M3 controls suite | `[devicedb] [coverage] [touch] [layout] [stick] [look] [router] [autoconfig]` | **23 cases / 453 assertions** |
| routing fixture is current | `tools/ci/check_input_golden.sh` | fixture identical to a fresh `--inputtest --dump` (10,934 B) |
| Controls Lab is current | `python3 scripts/pack_viewer.py --controls` | 17 profiles, 6 scenarios, 30 frames embedded |
| Controls Lab headless | `node tools/ci/check_controls.js viewer/controls_lab.html` | `PASS controls: 17 profiles, 12 layouts valid, 30 routing frames match the C++ router, multi-touch + cancel ok` |

The last gate is the interesting one. `viewer/controls_lab.html` is a **JavaScript port** of the same
resolver, layout generator and router; the gate boots it in a `vm` with a DOM stub, replays the C++
fixture through the port, and fails on any field differing by more than 2e-3. A port that is never
compared to the original is a liability; this one is checked on every `scripts/test.sh` run. The lab
is also the tool a human uses: live `CommandFrame`, a real multi-touch surface you can drag two
thumbs on, an XR gaze/pinch simulator, and the fixture self-test rendered as a table.

Caveat, same as the studio viewer: the lab is verified **headlessly** (a `vm` with a DOM stub), not
screenshotted — there is no browser in this sandbox, so "the JS behaves and the numbers are right" is
the claim, not "the panels look good". Opening the file in any browser does render it, because every
style is inline and no asset is fetched.

The 23 M3 cases, in the words of their assertions: every profile covers every action; layout valid on
6 geometries × 2 hands with all targets ≥ 44 px inside the safe area; floating-stick engage/release
hysteresis and radial normalisation; drag-look accumulate-then-consume; trigger hysteresis; keyboard
diagonal ≤ 1.0; two-thumb move+fire then a finger-up releasing only its own control; `pointercancel`
leaving nothing stuck; rotation mid-session relayouting; the full XR gesture set; device swap clearing
held inputs; identical input → identical frames.

Run them with:

```bash
bash scripts/build.sh                       # builds runtime + tests (also: build.bat on Windows)
./build/gridfall_runtime --inputtest        # prints 17 profiles, 5 resolves, 6 scenarios
node tools/ci/check_controls.js viewer/controls_lab.html
bash scripts/test.sh                        # all 17 gates
```

---

## 8. Transport layer (WS-2)

The router is the *policy*; the **transport** is the platform adapter that turns real hardware into
`RawInput` + `DeviceDescriptor`. Decoders are OS-free (`src/input/transport.hpp`) so every byte path is
unit-tested on any host; the OS files only own handles. Gate 21 (`tools/ci/check_transport.sh`).

| Platform | Transport | Status |
|---|---|---|
| Windows | `transport_win32.hpp`: Raw Input (`WM_INPUT`) keyboard/mouse/HID, XInput loaded at run time (1_4 → 1_3 → 9_1_0, ordinal 100 for Guide), DualSense output via `CreateFileW` + `WriteFile`, feature 0x05 via run-time `hid.dll` | **written**; cross-compiles with `-Werror`; decoders unit-tested; **not run on Windows hardware here** |
| Linux / Steam Deck | `transport_linux.hpp`: non-blocking evdev (ranges, face-label quirk, SYN_DROPPED resync), hidraw for DualSense (enhanced BT mode, output reports), inventory scan, `content/data/70-gridfall-input.rules` | **written**; driven through real `pipe()`/`SOCK_SEQPACKET` fds in tests; udev hot-plug is a rescan, Steam Input passthrough arrives as an evdev pad |
| macOS | `GameController.framework` (`GCController`, `GCMotion`, `GCDualSenseAdaptiveTrigger`) | **not written** |
| iOS / iPadOS | `GCController` + `UITouch` (multi-touch) + `UIScreen.safeAreaInsets` | **not written** |
| visionOS | `ARKit` hand tracking (90 Hz) + `GameController` spatial accessories; gaze is *never* exposed raw | **not written**; would need `GCSpatialAccessory` on visionOS 27 |
| Android | `InputDevice` + `MotionEvent` (pointer ids) + `WindowInsets` | **not written** |
| Web | `viewer/shared/gridfall_input.js` in the studio's 60 Hz PLAY LIVE loop: Gamepad API through the router's semantics, Pointer Events floating stick + 8-cell ladder, WebHID DualSense output (+ gyro from input reports) | **written**; WebHID bytes match the C++ driver byte for byte; driven in real Chromium with a synthetic pad, touch and HID device. WebXR is still lab-simulated |
| Consoles | first-party gamepad APIs (NDA) | **unreachable** in this repo |

Two facts that make that table a requirement rather than a nicety:

* The **W3C Gamepad API exposes no adaptive-trigger forces, no touchpad, no gyro, no HD rumble** — those
  need WebHID or a native raw-HID path, which is why `dualsense_edge_hid.hpp` (48 B USB / 78 B BT
  output reports, CRC32) exists beside this module.
* **visionOS apps never receive raw gaze** (hover only) and WebXR has no controllers, so the XR scheme
  is designed around pinch + pose rather than around a pointer.

What remains a claim about *policy and geometry* rather than hardware: the Apple, Android and console
rows, and the physical feel of the adaptive triggers. `gridfall_runtime --input-probe` is the smoke
test for anyone with a controller on Linux or Windows. That is deliberately the half of the problem that
can be proven without hardware in the room — and it is the half where "auto-configure perfectly"
actually lives.

---

## 8b. Look direction and vehicles in the studio

**One sign rule for every look device (ADR-122).** The world is right-handed with +Y up and
forward = (sin yaw, 0, cos yaw), so a larger yaw turns **left** and the camera's right is
(−cos yaw, 0, sin yaw). Every look device therefore produces a world-yaw delta:

| Device | Turn right gives | Look up gives |
|---|---|---|
| Mouse | `aim_yaw` < 0 (mouse right) | `aim_pitch` > 0 (mouse up, unless inverted) |
| Right stick | `aim_yaw` < 0 (stick right) | `aim_pitch` > 0 (stick up) |
| Gyro (SDL pad frame) | `aim_yaw` < 0 (−gy, pad turned right) | +gx (nose up) |
| Touch look pad | `aim_yaw` < 0 (drag right) | drag up |

`content/golden/input_routing.json` pins these signs, and the browser input, the controls lab and the
studio follow the same rule. The studio applies look every rendered frame and interpolates the
camera's position between 60 Hz ticks (ADR-125), so turning stays smooth at 120 or 144 Hz.

**Vehicles (studio live mode).** Walk up to a vehicle and press **E** (or the pad's mount button) to
get in by the driver's door. Press it again to get out on the driver's side; if that side is blocked
you exit on the other side, or behind, and with every door against a wall you climb out where the
vehicle stands. If the ground outside is lower (a roof edge, a ramp, a basement) you drop onto it.

| Input | Wheeled (cars, trucks, APC, bike) | Tank | Helicopter |
|---|---|---|---|
| W / S, left stick | throttle / brake, then reverse | the same | cyclic forward / back |
| A / D | steer (cannot turn at rest) | skid-steer, pivots in place | yaw |
| Space / C | — | — | climb / descend |
| Mouse, right stick | head or gun look, limited by the seat | turret | gunner look |
| Fire | the mounted gun: interceptor minigun, APC autocannon, technical 12.7 mm HMG (the others are unarmed) | 120 mm main gun | rockets |

The mounted guns hit people as well as walls, and a round is traced from the gunner's sight line, so
a wall the nose or the turned turret is touching stops it. The HUD shows the vehicle's name, km/h and,
in the helicopter, altitude. The console command `spawn_veh <type>` drops a vehicle just ahead of
you, or at the nearest clear spot if that would put it through a wall. The types are `car`
(interceptor), `apc`, `tank`, `heli`, `suv`, `bike`, `technical`, `swat`, `sedan` and `truck`.

## 9. References that shaped the decisions

Indirect input & controller auto-switch — Apple WWDC24 10094 (indirect input substitutes a tap; support
a controller past two simultaneous inputs; auto-switch instead of a Settings toggle).
Spatial accessories — WWDC25 289/317, visionOS 26 `GameController` spatial accessories, 90 Hz hand
tracking, visionOS 27 `GCSpatialAccessory` / `AccessoryTrackingProvider`, hot-swappable IR-LED+IMU.
Safe areas & colliders — WWDC26 358 (`safeAreaInsets`, whole-half-screen stick colliders: "players
can't feel where their finger is"). WebXR input — `webxr-gamepads-module-1`, `select/selectstart/
selectend`, `xr-standard` b0 trigger / b1 squeeze / b2 touchpad / b3 stick; `immersive-vr` only.
Web Gamepad — `w3.org/TR/gamepad/` standard-mapping indices (0-3 face bottom/right/left/top, 4-5
bumpers, 6-7 triggers, 8-9 back/start, 10-11 L3/R3, 12-15 d-pad, 16 guide; axes LX/LY/RX/RY with −Y
up) and `playEffect("dual-rumble")`. Mappings database — `SDL_GameControllerDB` GUID format
(bus,VID,PID,version,CRC16(name)) and `SDL_AddGamepadMapping` precedence, `SDL_GetGamepadSensorData`.
Mobile touch pitfalls — CSS conflict table (`touch-action:none`, `overscroll-behavior-y:contain`,
cancel `contextmenu`/`touch-callout`, `user-select:none`, 20–24 px edge margin) and the observation
that Bluetooth and USB descriptors differ for the same pad.

## 10. In-level verbs (Level 1, `viewer/shared/gridfall_level.js`)

The level runtime adds verbs on top of the live studio's bindings; the tutorial teaches each one
with a chalk doodle and only shows its key cap after the player has been stuck there a while.

| verb | keyboard / mouse | notes |
|---|---|---|
| crouch | C | needed under the fallen lockers and any low slab; headroom keeps you crouched |
| sprint / jump | Shift / Space | the hole in the floor is a running jump |
| takedown, pick up, interact | F (E also interacts) | takedown from behind an unaware guard within 2 m |
| lamp | L | lights the way and makes you visible |
| Venom | V | slows the world: the fire shutter |
| notebook | Tab | the five whys; pauses |
| report card | Enter continue, T retake | at the exit gate |

