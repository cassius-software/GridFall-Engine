# GRIDFALL audio: mixer, automatic mix, object-based 3D audio, gunfire

This page covers the studio's sound: what is built, how the automatic mix
decides, what the player can change, how the gunshots are made, what gate 25
checks, and where it falls short.

| file | what it holds |
|---|---|
| `viewer/shared/gridfall_audio.js` | `GFAcoustics` (the JS port of `src/audio/acoustics`), and `GFAudio`: the WebAudio engine (buses, object renderer, synthesis, offline renderer) |
| `viewer/shared/gridfall_mixer.js` | `GFMixer`: the mixer settings model, presets, storage, the loudness meter, the realtime automatic mix and the options panel |
| `viewer/studio/index.html` (WS-6 section) | glue: live and replay cues into the engine, the **mixer** button, rebuilding the engine when the output changes |
| `tools/ci/check_audio.js`, `check_audio.sh` | gate 25 |

`scripts/pack_viewer.py` puts the mixer script into the packed page right after
the engine.

## 1. Signal flow

```
voice (one per cue) -> gain -> occlusion low-pass -> air absorption -> object renderer --+
     |                                                                                   |
     +--> room / outdoor-echo / LFE sends (through the bus's fx follower) --------+      |
                                                                                  v      v
 music, ambient, ui (beds)        sfx, weapons, voice (objects)          reverb return   LFE
            \______________________________|______________________________/            |
                                           v                                           |
   strip: EQ low shelf / mid peak / high shelf -> auto EQ -> compressor (+ pan)        |
          -> make-up -> duck -> auto gain -> fader -> mute -> master                   |
                                           v                                           |
   master -> master fader -> master auto gain -> limiter -> ceiling clipper -> output <+
      |                                            (the LFE has its own limiter in 5.1 and up)
      +-> program loudness taps (what the loudness rider measures)
```

**Buses.** Every sound kind has a bus (`GFAudio.KIND_BUS`):

| bus | carries | type |
|---|---|---|
| music | the drill beat | bed (stereo) |
| ambient | rain bed, hum | bed |
| sfx | bodies, vehicles, structures, collapses | object |
| weapons | gunfire, cracks, brass, explosions, snaps, flashbangs | object |
| voice | radio | object |
| ui | ticks and confirms | bed |
| reverb | the three convolution rooms (0.4 / 1.2 / 3.0 s) and the outdoor echo | return |
| lfe | the 25-80 Hz effects channel | LFE |

**A strip** has a fader with a real OFF (gain exactly 0), pan (beds), mute, solo,
a 3-band EQ, a compressor (threshold, ratio, attack, release, knee, make-up), a
reverb send (on by default for music and voice) and peak and RMS meters. Object buses carry every
output channel, so their compressor runs per channel pair (L/R, C, Ls/Rs, ...),
and the LFE (channel 3) passes beside it.

**Meters** read every channel separately (one analyser per channel). Peak is
the highest sample on any channel; RMS is the summed power of the channels, so
a centred sound reads the same in stereo and 5.1. The master's RMS leaves the
LFE out. Both cover the last 1024 samples (about 21 ms).

**Solo** works as on a desk: soloing a bus silences the other buses but not the
reverb return or the LFE when they carry the soloed bus ("solo-safe"). Soloing
the reverb return keeps the sends that feed it. Mute and OFF give digital
silence, and the bus's sends and LFE go silent with it.

**The master** has a fader, an automatic gain (the loudness rider below), a
look-ahead limiter and, after that, a clipper. The limiter is two of the
browser's compressors in series (20:1, hard knee, fastest attack, threshold
1 dB under the ceiling, each with its automatic make-up cancelled): one stage
holds a steady signal but lets the first millisecond of a gunshot through,
and the second catches that. In 5.1 and up the limiter runs per channel pair
(L/R, C, the surround pairs) and the LFE channel has a limiter of its own. The
clipper's tanh knee starts 0.3 dB under the ceiling, above what the limiters
let through, so it only rounds a stray overshoot; it guarantees that no sample
goes over the ceiling (default -1 dBFS, adjustable). Gate 25 drives 30 rifle
shots with every fader at +6 dB: the limiters alone hold every channel, the
LFE included, at about -1.3 dBFS, and no sample reaches the clipper's knee.
The panel header shows the loudness.

## 2. The automatic mix

Automix is on by default. Each bus is **AUTO** or **MANUAL**; the button on
each strip switches it. Every automatic move shows on the strip as a readout:
duck dB, auto EQ dB, auto gain dB and compressor gain reduction.

| rule | what it does | numbers (`GFAudio.AUTO_RULES`) |
|---|---|---|
| weapon ducking | a shot pulls music and ambient down, more for louder shots | depth = (base + extra x a) x a, where a is the shot's audibility (0 at -40 dBFS peak at her ears, 1 at 0 dBFS): music down to -10 dB, ambient down to -8 dB; 10 ms attack, 120 ms hold, 600 ms release |
| what does not duck | sounds she can barely hear, and brass | audibility under 0.1 (a peak under -36 dBFS: a far or fully occluded shot, a suppressed pistol) triggers nothing; a landing casing never ducks |
| radio ducking | the radio is always heard | music -10, ambient -8, weapons -3 dB; 40 ms / 450 ms |
| density carve | during sustained fire, music and ambient give up their low-mids | each shot adds its audibility to a running density that decays over 1.2 s; carve = max x (1 - e^(-density / 2.5)), up to -6 / -3 dB at 350 Hz, 50 ms attack |
| harshness | overlapping transients on the weapons bus are tamed | the same with up to -4 dB at 3.2 kHz, 4 ms attack, 250 ms release |
| bus dynamics | a compressor profile per bus | e.g. weapons -14 dB / 3:1 / 2 ms; voice -22 dB / 3:1 with a 200 Hz cut and 2.5 kHz presence |
| loudness rider | the master follows a loudness target | target -24 LUFS (changeable); see below |
| spatial | how each object is rendered | HRTF for up to 28 objects at once (more use equal-power panning); spread for sources within 1.6 m; more room sound with distance; the listener follows the view every frame, so sounds already playing turn with it (up to 96 objects tracked) |

**How the ducks are played.** Each duck is a trapezoid in dB and a bus follows
the deepest one. The engine works out the corners of that envelope and writes
them as a few native exponential ramps (a straight line in dB), so the browser
plays exactly what the readout shows. A shot within 50 ms of the previous duck
and no deeper than it extends that duck's hold instead of adding another, so a
minigun at 3000 rpm keeps one or two ducks alive. The carve and harshness
lanes are one native time-constant segment per shot. Gate 25 measures the
cost: about 24 automation events per shot, with no growth over a long burst.

**The loudness rider** measures the program after the bus faders and before
the master fader and its own gain, so it never undoes the player's master
volume and has no feedback loop. Its goal is the target minus the gated
loudness of the last 30 s, within +-6 dB, and never so much gain that the
last 3 s would come out more than 3 LU over the target. It moves toward that
goal with an 8 s time constant going up and 1 s coming down, so a firefight
after a quiet stretch is pulled down within about two seconds. Because it
measures after the bus faders, turning one bus down (music off, say) lowers
the program and the rider makes up part of it, within its 6 dB range; the
balance between buses stays as the player set it.

-24 LUFS is a common integrated-loudness target for broadcast and console
game mixes. The meter follows ITU-R BS.1770: K-weighting, 400 ms blocks every
100 ms, a -70 LUFS absolute gate and a -10 LU relative gate. Integrated
loudness is kept as a histogram of block loudness (0.1 LU bins), so reading it
costs the same after an hour as after a minute; the relative gate is applied
at bin resolution. The K-weighting filter is the standard's own: BS.1770
publishes it as two biquads at 48 kHz, and the engine takes each back to the
analogue section a prewarped bilinear transform makes from it (closed form)
and designs it again at the context's sample rate. Gate 25 checks that 48 kHz
gives the published coefficients back and that 44.1 kHz has the same response
within 0.005 dB to 10 kHz.

The mixer does its realtime work at 10 Hz (loudness and rider). With the panel
closed it reads no meters; open, the readouts refresh at 15 Hz.

**MANUAL wins.** On a MANUAL bus nothing automatic touches it: no ducking, no
carve, no harshness EQ, and its EQ and compressor are what the player set.
Editing the EQ or compressor of an AUTO bus copies the automatic values and
switches that bus to MANUAL, so the edit sticks. Turning automix off turns
every rule off. A bus that is muted or OFF never triggers ducking.

**Styles** change the AUTO compressors. *Night* (from the Night preset) gives
small dynamic range: lower thresholds, at least 5:1, faster attack. *Cinematic*
gives wide dynamic range: thresholds 6 dB higher, ratios x0.6.

## 3. The options panel

The **mixer** button in the top bar (next to *notices*) opens a desk with 9
strips: 8 buses plus the master. The panel floats over the game and does not
pause it. Key presses, wheel turns and mouse or touch drags inside it stay in
it, so WASD typed there does not move the player and a fader drag does not
turn the camera. Key releases do reach the game, so a key held down when the
panel opens is still let go. Escape closes it. While any bus is soloed or
muted, the button reads *mixer · solo* or *mixer · mute*.

- **Faders:** drag with a mouse, pen or finger. Arrow keys move 0.5 dB,
  PageUp / PageDown 3 dB, Home goes to 0 dB, End goes to OFF, and a
  double-click restores the default. 0 dB sits at 75 % of travel, and the top
  is +6 dB.
- **M / S** mute and solo. **AUTO / MANUAL** per bus. Click a strip's name to
  open its inspector: an EQ curve (the browser's own filter response), 7 EQ
  sliders and 6 compressor sliders.
- **Header:** output (auto, headphones, stereo, 5.1, 7.1, 7.1.4), the
  automix switch, presets, and the live loudness.
- **Master:** AUTO / MANUAL for the rider, ceiling, loudness target, fader,
  mute.
- **Presets:**
  - *Default*
  - *Headphones*: HRTF output, less reverb, LFE -3 dB
  - *Night*: night style, ceiling -3 dB, LFE -8, weapons -3, music -8,
    voice +2, sfx -2
  - *Music off*: the music fader at OFF
  - *Cinematic*: cinematic style, more LFE and reverb

  Any edit after a preset makes it "Custom".

**Music off** means off. The beat keeps its timing, so turning music back up
lands on the bar, but no music voices are built and the bus outputs zeros.

**Settings persist** in `localStorage` under `gridfall.mixer.v1` (OFF is stored
as `"-inf"`). Solo is not stored: it is for listening now, and a solo left on
would silence the game next time. Mutes are stored, and the button shows them.
Every storage access is wrapped in try/catch. If storage is blocked, the panel
still works, the default mix is used and changes last until the page closes.
Anything read back is sanitised and clamped.

## 4. Object-based 3D audio

Each positioned voice is an object with a position. The renderer turns it
into speaker feeds for the chosen output.

| output | renderer | channels |
|---|---|---|
| headphones | HRTF (PannerNode, generic head) | 2 |
| stereo | equal-power | 2 |
| 5.1 | VBAP (pairwise, Pulkki 1997) on L R C Ls Rs | 6 (L R C LFE Ls Rs) |
| 7.1 | VBAP on 7 ear-level speakers | 8 (FL FR FC LFE BL BR SL SR) |
| 7.1.4 | VBAP ear ring plus a top layer weighted by elevation | 12 (... TFL TFR TBL TBR) |

*Auto* picks from the device's channel count: 12 or more gives 7.1.4, 8 gives
7.1, 6 gives 5.1, and anything else gives headphones. A mode that needs more
channels than the device has falls back, and the panel says so.

Heights are folded honestly. Only 7.1.4 has height speakers. 5.1 and 7.1
fold elevated objects into the ear-level ring, stereo carries no elevation,
and headphones get elevation from the generic HRTF.

The LFE is a separate channel in 5.1, 7.1 and 7.1.4. In stereo and headphones
it is folded into L/R after its 80 Hz low-pass. Its band is a 25 Hz
Butterworth high-pass and two 80 Hz Butterworth low-passes (a 4th-order
Linkwitz-Riley: -6 dB at 80 Hz, no bump below). Every Q in the engine is the
linear quality factor; Web Audio reads a low-pass or high-pass Q in dB, so the
engine converts for those two types.

**Orientation.** The listener is the camera: forward = (sin yaw, 0, cos yaw)
and right = (-cos yaw, 0, sin yaw). Gate 25 checks that a source to the
camera's right is louder on the right in HRTF, equal-power and 5.1, at two
yaws. The studio moves the listener every frame (her eyes in live play, Kira's
position with the camera's yaw in replay), skipping moves under 5 cm and
0.01 rad.

**Acoustics** come from `GFAcoustics`, which matches the C++ side on 130 golden
cases:

- occlusion low-pass and gain
- room size and RT60 for the reverb
- probes for the walls that give image sources

Per voice, the engine adds:

- **air absorption:** ISO 9613-1 at 20 °C / 70 % RH, as three biquads (a high
  shelf for the slow loss through the mids and two low-passes for the steep
  loss above), placed relative to the frequency where the table reaches 5 dB.
  The constants were fitted to the table at 8-400 m. Measured with the
  browser's own filter response, the chain is within about 1 dB of the table
  from 500 Hz to 8 kHz out to 250 m and within 1.4 dB to 8 kHz at 400 m; at
  10 kHz and beyond 250 m it under-states the loss where that is already over
  ~25 dB. Gate 25 checks it band by band at 30, 120 and 400 m.
- **propagation delay:** distance / 343 m/s
- **more room sound with distance**
- **outdoor sound:** sources with open sky above them get a sparse echo off
  distant facades instead of a room

## 5. Gunshots

Each shot is put together from physical parts. Every random choice comes from
a seeded generator (mulberry32), so the same seed gives the same shot.

- **Muzzle blast.** A Friedlander pulse (the standard blast-wave shape) with
  the profile's peak overpressure and positive-phase time, plus a band-passed
  jet noise and, for large bores, a low boom. It is DC-blocked and normalised.
  Each profile has 6 variants, and every shot adds ±2.5 % rate and ±1 dB level
  jitter.
- **Supersonic crack.** For a bullet faster than sound there is a crack. The
  shock that reaches the listener leaves the flight path where the ray makes
  the Mach angle acos(1/M), so it arrives at `s/v + h/(c sin(acos(1/M)))` with
  `s = x - h/sqrt(M^2-1)`. Downrange, that is before the blast, which arrives
  at r/c. Its N-wave length and peak follow Whitham's far-field formulas from
  the bullet's diameter, length, Mach number and miss distance. Subsonic rounds
  (9 mm suppressed, .45, the 40 mm) have no crack, and nothing is heard ahead
  of their blast.
- **Action.** Bolt, slide, pump or feed impacts are made from damped modal
  sine sums: 4 variants per action, loud for the shooter and quiet for others.
- **Low end.** Each profile has its own LFE thump (peak and length): a
  muzzle blast's low end is gone within tens of milliseconds, so a pistol
  gets 70 ms at 0.32, a carbine 120 ms at 0.6, the shotgun 220 ms at 0.9 and
  the 120 mm 450 ms at full level.
- **Suppressed.** The blast is 25 dB down with a slower rise, a short gas
  "thwip", a louder action, no crack and almost no LFE (60 ms at 0.05).
- **Shotgun.** A longer positive phase, a 95 Hz boom and a pump action. The
  hull is plastic: it clacks at about 1.1 kHz instead of ringing.
- **Casings by material.** Brass and hulls are bar modes per calibre. The
  floor under the casing is glass, drywall, concrete, steel or bedrock. Its
  restitution sets the bounce times and its plate modes ring along (steel rings
  at 640 Hz). The live game ejects a physical case to the right of the gun, and
  it sounds when it lands. The studio knows which brass it is from the case's
  size (9 mm, .45 or a 12 ga hull), not from whatever fired last.
- **Distance.** Propagation delay and air absorption (the blast gets darker
  and later), a larger reverb share, and ground and wall reflections. The
  reflections are first-order image sources from the world's geometry, so a
  facade 30 m away gives a slapback 175 ms late.
- **Interior / exterior.** Indoors the reverb crossfades between the 0.4,
  1.2 and 3 s rooms to match the RT60 measured at the source. Outdoors (open sky above) the outdoor echo is used.
- **No clipping.** Levels are set per profile class. The weapons compressor
  and the two-stage limiters keep 30 full-level rifle shots under -1 dBFS
  even with every fader at +6 dB, without help from the clipper.

**Profiles** (`GFAudio.WEAPONS`, 14):

- pistol-9
- pistol-9-suppressed
- pistol-45
- smg-9
- carbine-556
- rifle-762
- hmg-127
- shotgun-12
- launcher-40
- minigun-762
- autocannon-30
- cannon-120
- rockets-70
- flashbang

Replay cues map by SOUND kind (`KIND_WEAPON`: 1 carbine, 2 suppressed pistol,
3 shotgun, 4 launcher, 14 flashbang). Live shots map by the studio weapon or
vehicle gun that fired (`LIVE_WEAPON_PROFILE`). A shot counts as hers only
when its sound starts at the muzzle that just fired (the hand gun's muzzle, or
the vehicle gun's barrel end); anything else, such as a guard firing in the
same tick or near her tank, is a guard's carbine. The numbers are rounded
open-literature magnitudes for muzzle velocity, projectile size and blast
overpressure, not measurements of any particular firearm.

## 6. Gate 25

`bash tools/ci/check_audio.sh viewer/grided_studio.html` (or a packed studio
path) runs:

1. the C++ `[acoustics]` suite
2. the acoustics golden
3. `node tools/ci/check_audio.js <studio>`

The JS half checks the following.

- **Model (Node):**
  - BS.1770 K-weighting derived from the standard's 48 kHz coefficients
    (exact at 48 kHz, the same response at 44.1 kHz)
  - the Mach-cone time against a brute-force search
  - ISO air absorption
  - weapon coverage
  - the mixer model: solo, OFF, presets, MANUAL, sanitising, solo never
    stored, and storage that throws
  - the histogram loudness meter against brute-force gating, and its cost
    after an hour
  - the loudness rider: the master fader is not undone, no overshoot after a
    drop, a fast way down
- **Rendered offline in Chromium:**
  - every original synth check
  - the bus graph and routing: each bus heard when soloed, digital silence
    when it is muted, another bus is soloed or its fader is OFF
  - solo-safe reverb and music OFF
  - the limiter with 30 shots and every fader at +6 dB (stereo, 5.1,
    headphones, 7.1): the limiters alone, with the clipper bypassed, hold
    every channel including the LFE within 0.5 dB of the ceiling, under 0.1 %
    of samples reach the clipper's knee, and nothing passes the ceiling
  - per-channel meters: a hard-panned sine reads its own level in stereo, 5.1
    and 7.1
  - crack and blast arrival times against the geometry, and no crack for a
    suppressed subsonic round
  - right-of-camera on the right
  - the 7.1.4 height layer and the 5.1 fold
  - distance delay and darkening against ISO, the air chain's response band
    by band at 30 / 120 / 400 m, and the slapback
  - the LFE band filters' measured response: -3 dB at 25 Hz, about -6 dB at
    80 Hz, and no resonant peak anywhere from 15 Hz to 1 kHz
  - brass by floor material
  - automix ducking, with a MANUAL bus left alone; a shot at gain 0, a shot
    100 m away and a casing duck nothing; the automation cost per shot
  - the loudness rider on a real engine, master fader at 0 and -6 dB
  - the loudness meter (a -20 dBFS sine reads -20 LUFS)
  - repeatability (an identical graph; the samples agree to about -80 dB of
    peak, see the limits)
- **In the page:**
  - the live engine; the 12 ga's spent case lands as a hull; the listener
    follows the player's yaw with no new sound; her SMG and her tank's gun
    are hers while a guard's shot in the same tick or near the tank is not
  - a key held when the mixer opens is released (a real keyboard)
  - the options panel with keyboard, touch and AUTO/MANUAL, with no keys or
    drags leaking to the game; the solo warning on the button
  - persistence across a reopen
  - a second page whose storage throws

## 7. Limits

- **No Doppler.** A voice's position is fixed when it starts, and only its
  panning follows the listener.
- **HRTF** uses the browser's generic head. Elevation and front/back cues vary
  from person to person.
- **Channel order** for 7.1 and 7.1.4 follows the Windows multichannel order.
  Browsers expose discrete channels without labels, so other systems may map
  them differently. 5.1 uses the WebAudio order.
- **Height** exists only with 12 output channels. Elsewhere elevated objects
  are folded, and the panel says so.
- **The realtime loudness meter** reads analyser buffers that hold about
  170 ms; it reads them every 100 ms, so a page that stalls for longer than
  that measures part of the gap only (offline renders are exact).
- **The compressor knee** is browser-defined. The make-up compensation assumes
  a quadratic knee.
- **The limiters are not linked.** A browser compressor takes at most two
  channels, so in 5.1 and up each pair (and the centre and the LFE) limits on
  its own; when one pair limits harder than another the image can lean for
  the length of the release (120 ms).
- **Latency:** the mains are 18 ms late because of the look-ahead of the bus
  compressor and the two limiter stages (6 ms each). The LFE is delayed to
  match.
- **The crack** assumes a constant bullet speed (no drag) and a straight
  flight. AI shots have no aim direction in the cue stream, so they use the
  existing snap cue (delayed by distance at 880 m/s) instead of a geometric
  crack.
- **Repeatability is not bit-exact.** The same seed builds the identical
  graph bit for bit, and the gate hashes every node, connection, parameter
  event and buffer. The rendered samples of two runs agree only to about
  -80 to -97 dB of peak, because the browser sums three or more connections
  into one input in an order it does not keep (and float addition is not
  associative). The task asked for bit-repeatable renders; that is not met.
  One real case was fixed: the outdoor echo used a feedback loop, whose timing
  the browser decides per render. It is now written out as taps.
- **Auto output** chooses headphones on any 2-channel device, because it
  cannot tell headphones from speakers. Pick *stereo* for speakers.
- The `[acoustics]` C++ side has no mixer. Mixing exists only in the viewer.

## 8. Sources

Everything here is written from published equations and standards, not copied
code:

- ITU-R BS.1770-4: loudness and K-weighting (the 48 kHz coefficients it
  publishes; the any-rate design inverts the bilinear transform in closed
  form, worked out in the comment above `kWeighting` in `gridfall_audio.js`)
- ISO 9613-1 / ISO 9613-2 Table 2: air absorption
- V. Pulkki, "Virtual sound source positioning using vector base amplitude
  panning", JAES 1997
- G. B. Whitham, "The flow pattern of a supersonic projectile", 1952: N-wave
  duration and overpressure
- the Friedlander blast waveform
- Sabine: RT60
- the Web Audio API specification: compressor make-up, biquad formulas (Q in
  dB for low-pass / high-pass)
- Voss and Clarke / McCartney: pink noise
