# Sound

The AICA sound chip and its ARM7 driver CPU are emulated in `source/core/sound/` (`aica.c`, `arm7.c`).
AICA RAM is not in the snapshot either, so the ARM7 sound driver the game
uploaded at boot is gone. The SH-4 sound library still thinks it is running.
Without it, every Sofdec movie stalls after 4 frames, waiting for the audio
clock.

`dc_boot` therefore reads `/SONICAD/MASARU.DRV` from the disc's ISO9660 file
system (`gd_read_file` in `hle.c`). This is a Manatee-style `SDRV` image:
32-byte header, ARM code from offset 0x20. It is copied to sound RAM address 0
and the ARM7 is started, exactly as the game did at boot. The fresh driver
accepts the SH-4's host commands (queue at `0x13000`/`0xB000`, status at
`0x13400`/`0x13A00`) and plays the PCM streams the SH-4 decodes, so the
Sofdec/ADX clocks advance.

- `arm7.c`: ARMv4 ARM-state interpreter (data processing, multiplies, all
  transfer forms, SWP, MRS/MSR, banked modes, FIQ). LDR/STR with a register
  offset must not pass bit 25 to the data-processing shifter, which reads it as
  "rotated immediate": the offset would become the Rm register NUMBER.
  The driver's pitch conversion (ARM 0x7D68, two `ldrb r6,[r7,r6]` table
  lookups) therefore forced OCT -2 on every stream (movies at 1/4 speed, music
  1-2 octaves low), the sound-bank footer check failed (no sound effects or
  voices at all), and pan tables and reply slots were wrong. Every stream's
  pitch now matches the sample rate in its ADX header. Lesson: the
  interpreter-vs-recompiler check cannot see bugs in shared code; compare
  with independent ground truth. It runs 128 instructions
  per 44.1 kHz sample. The driver spends most of its time polling an empty
  command queue. When a backward branch returns to the same target with
  identical registers, no memory-changing store and no AICA register read in
  between, the ARM sleeps until a FIQ or an SH-4 write to sound RAM / AICA
  registers (`g_arm_wake`). This cut ARM work 4.2x without changing behaviour
  (the same frames, sectors and TA bytes).
- `aica.c`: 64 channels with key on/off (KYONEX), PCM16/PCM8/ADPCM and loops, OCT/FNS pitch, a release envelope, the
  MSLC slot monitor (CA, LP, SGC, EG), timers A-C, SCIEB/SCIPD/SCIRE/SCILV0-2 (ARM FIQ, level on `0x2D00`),
  MCIEB/MCIPD/MCIRE (SH-4, Holly external bit 1) and ARMRST. It produces a stereo mix using TL, DISDL and DIPAN (dB
  laws, see below), with the attack and decay phases of the amplitude envelope applied to what is heard only ("The
  listener's envelope" below). Not done: DSP effects, LFO, filter, LPSLNK, and the attack/decay phases in the chip
  state the guest reads (the slot monitor). A one-shot channel that
  reaches its end clears its KYONB, as in MAME and flycast; otherwise the next KYONEX for any channel replays it (132 of
  231 key-ons in 6,000 START40 frames). Idle slots report SGC 3 (release), as after a reset on hardware; with
  SGC 0 the driver's allocator took never-keyed voices for busy (only 22 of 48 free), and it wrote 2,410 KYONEX instead
  of 314. LEA 0 is a real loop end (else the Emerald Coast static): a one-shot slot with LEA 0 ends after
  its first sample, as in MAME (no loop: stop at address >= LSA and >= LEA) and flycast (`CA >= LEA`: disable). The
  game's sound banks (`.MLT`, `SMPB` units) have empty layers whose split is all zero (tone offset 0, PCM16, LSA = LEA =
  0); the driver keys them like any other layer (`SA` = bank base). Emerald Coast's banks 1 and 5 have them (62 key-ons
  in the play3 session, all in that stage: the waves ambience and 59 sound effects); the model treated LEA 0 as "no
  end", so each one played all 2 MB of sound RAM as PCM16 at full level, up to 11 at once (flatness 0.81, 27% of samples
  clipped over the stage; now 0.16 and 3.5%). The driver sees those voices end now, so the play3 recording (made before
  the fix) differs in one byte of sound RAM at its checkpoints 18,000, 21,000 and 24,000 (the layer table at ARAM
  0xE843, 0xFF -> 0x00); CPU and main RAM match at all 10 and sound RAM again from 27,000. ADPCM: the difference (step x
  (2n + 1) / 8, up to 46,080) saturates at 0x7FFF before it is added, as in MAME and flycast. Without the limit, loud
  tones that hit it drifted to a DC offset of up to 12,000 that lasted to their end (decoding the tones from a sound RAM
  dump: the limited decoder returns to about 0 at their ends, the unlimited one ends at -12,016 for a menu sound at
  0x02083A and -8,547 for 0x10D7C8). The title menus had a 1-second DC of 10,700; Emerald Coast stacks six copies of
  0x10D7C8 in the orca chase (clipped samples there 22.9% -> 8.9%, 2.6% over the stage). Volume follows the hardware's
  dB laws, as in MAME and flycast: TL 0.375 dB per step, DISDL 3 dB per step below 15 (0: no direct
  output), DIPAN 3 dB per step on the attenuated side (15: silent). The three add up as attenuation in TL steps and a
  16-entry table gives the gain, 32768 x 2^(-a/16) (flycast's `tl_lut`; integers only, so the host and the 3DS mix the
  same samples). The mix used linear approximations before: TL 0x0C (most of Emerald Coast's sound effects) gave -0.5 dB
  instead of -4.5, the waves' TL 0x1A -1.0 instead of -9.8, TL 0x39 -2.2 instead of -21.4, and DISDL had 6 dB steps; the
  music (TL 2) was close (-0.1 instead of -0.8). Effects were therefore much too loud against the music, and Emerald
  Coast clipped. The dB laws rebalance the whole mix, not only the loud scenes: no scene of the play3 session is
  sample-identical to the earlier linear-law mix, in which Station Square (night and day) and the opening and Tails
  cutscenes were still sample-identical to the earlier mix (the LEA 0 fix and the ADPCM limit changed only the title
  menus, the Chaos 0 sequence and Emerald Coast). The streams (slots 48-50: ADX music, voices, movie sound; TL 0-2) lose
  0.4 to 0.6 dB, the sound-bank voices (effects, ambience; mostly TL 0x0C-0x1A) 4 to 8 dB, so effects sit 3.6 to 7.1 dB
  lower against the music. play3 host WAV, linear law -> dB law:

      scene                RMS dBFS         clipped samples   effects vs music
      title, menus         -13.4 -> -14.2   0.26% -> 0.21%    -5.8 dB
      Station Square night -12.1 -> -13.3   0.10% -> 0.02%    -5.9 dB
      opening cutscene      -8.0 ->  -9.6   2.55% -> 0.83%    -3.6 dB
      Chaos 0 fight         -9.6 -> -12.2   0.86% -> 0.09%    -7.1 dB
      Station Square day   -10.7 -> -12.2   0.51% -> 0.23%    -6.0 dB
      Emerald Coast         -7.7 -> -11.2   2.61% -> 0.21%    -5.4 dB
        its orca chase      -5.4 ->  -8.4   8.86% -> 1.28%    -4.0 dB
      Tails cutscene        -9.4 ->  -9.8   1.13% -> 0.93%    -5.3 dB

  Seconds of Emerald Coast with more than 5% clipped: 36 -> 0 (the worst 16.4% -> 3.4%). This changes no emulated state:
  only the `ex` field of state logs (which hashes the mix) differs, so reverting the dB laws would bring back the old
  balance and the old `ex` values and nothing else. MVOL stays 15 (0 dB) and the mono bit 0 over the whole session, so
  neither is modelled. Still approximate: the release is linear in amplitude (the hardware's is logarithmic, 0.094 dB
  per step), with approximate rates. The attack and decay phases exist for the listener only (below), so looping
  effects with a decay fade as on the hardware.
  **Headroom:** the mix bus is 18 bits and the output is its top 16 bits (DAC18B 0, SA's setting), so one
  full-scale slot at 0 dB comes out at -12 dB and the sum saturates at 4 x full scale. Before, the sum was clipped at 1
  x. The evidence (no hardware measurement): over az-0001, attract1, play3b and movie1 (76 minutes) the pre-clip mix
  peaks at 3.3 x full scale and passes 2 x in 21 blocks of 0.1 s, 4 x never; at 1 x, 0.4 to 1.1% of all samples clipped
  (cutscenes up to 3.1%, the boot movies 0.25%), and the Windy Valley act 2 wall break (az-0001 field 69100: 13 copies
  of one crash, requested by the game, one per stone block) clipped up to 33% of a 0.1 s block. MAME's AICA clips at 2 x
  and lists "Sound clips a bit too much" in its TODO; flycast and Highly Theoretical clip at 1 x (flycast divides by 4
  only with DAC18B 1). Output only (the `ex` field of state logs changes; replay checkpoints do not), and the game plays
  12 dB quieter: the 3DS audio output adds a gain and a soft limiter (`audio_limit.h`, "Output gain and soft limiter"
  under "Audio output (3DS)"). **Interpolation (merged with it):** samples are interpolated linearly between the current
  and the next one (14 fraction bits, as Highly Theoretical; MAME and flycast also interpolate). Before, each sample was
  held, so sounds played below 44.1 kHz kept their images: the wall-break crash plays at 7.8 kHz (OCT -3) and its 8-22
  kHz band was 10 dB louder than interpolated; the Windy Valley wind loops play at 11 kHz. The next sample is peeked
  (ADPCM decoded on a copy of the predictor) and cached until the slot moves; output only. Slots at pitch 1.0 (music,
  voices, movies) are unchanged. **Cost of the interpolation (Azahar, play3b, 31,835 fields, bench builds
  without the DSP firmware, the base against the change):** the sound worker (core 2) went from 3.20 to 3.30 ms per
  field (+3.1%; gameplay 3.55 to 3.70, +4.2%; cutscenes 3.01 to 3.09; menus 3.09 to 3.13; movies 2.66 to 2.66, their
  streams have no fraction); the main thread did not move (SH-4 9.09 to 9.10 ms, render 0.37, present 0.21, sound-sync
  wait 1.33 to 1.33). Emulated speed: all categories 96.9 to 96.5 fps (-0.4%), gameplay 90.5 to 89.9 (-0.7%, 1% low 43.2
  to 43.0, full speed 98.2 to 98.1%), cutscenes 104.9 to 104.7, movies 61.4 to 61.4, menus 84.7 to 84.6; the 10
  checkpoints match on both and are the recording's. **The wall-break whistle (not fixed):** the high
  whistle that was still heard with headroom and interpolation is a comb filter, not a missing slot feature. The crash
  sample (bank 1 program 10) rings at about 1.55 kHz some 1.45 s into it; the driver keys 13 copies in three ticks, and
  inside a tick 26-30 samples apart (0.6 ms: the ARM7's time per note-on at the emulator's 128 ARM7 instructions per
  sample). Identical copies 27 samples apart add up in phase at 44,100 / 27 = 1.6 kHz and its multiples, so the sum's
  1.4-1.8 kHz band is 12-24 dB above one voice instead of the 11 dB of an incoherent stack: 30-65% of the crash's energy
  from 1.1 to 2.9 s, and at 2.5-2.6 s 91% of the whole mix is one 1,540 Hz tone at -11 dBFS. Every slot sounding then
  has an open filter (FLV 0x1FF8, Q 4) and no LFO, so the filter, the LFO and the DSP do not explain it. The spacing
  comes from `ARM_PER_SAMPLE`, an unmeasured guess: MAME clocks the ARM7 at 2.8224 MHz (64 cycles per sample), flycast
  at 22.5792 MHz (512 cycles), and one forum benchmark on hardware reports about 2.7 MIPS. Runners built with
  `-DARM_PER_SAMPLE=n` (state-changing; az-0001's checkpoints then all differ, but the gameplay reaches the wall at the
  same field): at 64 the voices start 50-150 samples apart, irregularly, the crash's 1.4-1.8 kHz share from 1.1 to 2.4 s
  falls from 15-49% to 5-20%, and the 2.5 s tone drops 5 dB (headroom + interpolation render) to 14 dB
  (an expected-envelope render that changed the slot order, so the copies interfered differently); at 56
  it drops 10 dB and at 40 20 dB (headroom + interpolation); at 61 the stage's sound banks did not load (no wall-break
  sounds at all), so the game's driver handshake is timing-sensitive in this model. Census of filter use (key-ons
  with LPOFF 0 and Q > 4 or an FLV below 0x1FF0): movie1 2 of 219, play3b 42 of 896, attract1 148 of 2,223, az-0001 98
  of 2,201; most are the spin dash (SA 0x10A206: Q 31, FLV0 0x1E57 rising to 0x1FF8 at FAR 20, a few ms) and in attract1
  sounds held at a fixed resonant cutoff (FAR 0).
- **The listener's envelope (output only).** A short looped bass (breaking an item box, touching a hint orb) repeated
  for seconds on the console without it. It is sample 0x028CAE, keyed on two slots an octave
  apart (OCT -1 and -2, loops of 0.435 and 0.870 s) with AR 13, D1R 12, DL 7, D2R 14, KRS 0: the sound program leaves
  its fade to the chip, and with no attack or decay phase both layers stayed at full level until the game's key-off
  2.0 s later (4.1 s in a slow stretch on the real-time clock, since the key-off comes in game time). attract1 has both
  cases (the hint orb at field 44,153, Amy; an item box at 54,152, E-102), and a larger one of the same kind: a looped
  tick in E-102's stage (0x02608E: AR 31, D1R 31, DL 0, D2R 17, a 52.6 ms loop, keyed every 4 fields from field 53,126),
  up to 26 copies loud at once. `aica.c` now keeps, per channel, a second envelope that follows the chip's
  attack, decay 1 and decay 2 in sample time and is folded into the mixer's attenuation (before the gain lookup, in
  quarter TL steps: `att_gain4` interpolates between neighbouring TL steps, so a slow fade does not move in 0.375 dB
  stairs). The rules, with their sources (the comment above `Env` in `aica.c` has the detail):
  - the level is a 10-bit attenuation, 64 steps a halving (0.094 dB), silent from 0x3C0 (90 dB) [N];
  - the effective rate is E = 2 x R + S (at most 63), S = 0 with KRS 15, else 2 x max(0, KRS + OCT) + FNS bit 9
    [M pp. 23 and 31; the limit at zero: F]; every key-on of SA has KRS 0 and an octave of 0 or below;
  - the level moves (4 + (E & 3)) << (E >> 2) steps per 32,768 samples (one step every 4,096 samples at E 4) [N]: a
    full decay of 960 steps at E 4 takes 89.2 s (the manual's table: 88.6 s), at E 24 2.79 s (2.8 s), an attack at
    E 26 128 ms (130 ms);
  - attack from 0x280, each step taking 1/16 of the level and one more [N]; AR 31 is full level from the first sample
    ([M]: 0.0 ms); decay 1 adds a step until DL x 32 (DL 0: at once) [S][N]; decay 2 until silence; a rate register of
    0 holds ([S]; the project's choice when the scaling term is positive, which SA never has);
  - rates are worked out at key-on, at a phase change and when the slot's 0x10, 0x14 or 0x18 is written; at key-off
    this envelope stops where it is and the old release shapes the tail as before.

  Sources: [M] Sega, "AICA (FQ8005) Sound-block User's Manual" v1.00 (the rate formula, the attack and decay time
  tables, KRS 15 = off); [S] Sega, "SCSP User's Manual" 4.2 (the predecessor's EG: the phases, DL, D2R 0); [N] Neill
  Corlett's Yamaha AICA notes (hardware research: the step intervals, the 1/16 attack step, the levels 0x280 and
  0x3C0); [F] Flycast's commit 265c5c6 of 2025-10-27, whose message reports a test on a real Dreamcast (a negative
  KRS + OCT is ignored). Only facts about the chip were taken; the code and its arithmetic are the project's own. Checked against all
  62 finite rows of the manual's tables, the rule's decays are within 5.5% and its attacks within 6.4% up to E 48
  (within 15% above, where an attack lasts under 2.4 ms).

  The item bass now: full level at 0.128 s, -12.0 dB at 0.5 s, decay 2 from 0.778 s (-21 dB), -27.0 dB at 0.87 s,
  -54.8 dB at 1.3 s, silent at 1.846 s, for both layers; the E-102 tick -10 dB after one loop pass, -20 dB after two,
  silent at 0.46 s. Streams (AR 31, D1R 0 or DL 0, D2R 0) and plain one-shots mix exactly as before, so the mix of a
  run is sample-identical until the first key-on whose envelope does something: in the g5600 run the jump loop
  (0x10A206, D2R 7) keyed in field 3,894 moves `ex` from field 3,895 on (fast mode: 3,862), in attract1 from field
  10,973. Measured in attract1 (per slot, 0.1 s windows, before -> after): the bass layers at 0.5 s -12 dB, at 0.9 s
  -28 dB, at 1.3 s -54 to -55 dB, gone by 1.8 s; in E-102's stage the loud copies of the tick (above RMS 500) are at
  most 4 at a time instead of 26.

  **What the guest still sees, and why.** The slot monitor (0x2810: SGC, EG), the release and the channel's end, every
  register and sound RAM keep the old model: SGC 0 and EG 0 while a key is held, whatever this envelope does. The ARM7
  driver polls the monitor to choose its voices (653,661 reads in play3b), so a real EG there would change what it
  writes to sound RAM and every recording's checkpoints with it (a separate emulation change if ever made). So nothing the game or the driver can read changes: CPU, RAM, sound RAM, pc and ta
  are identical on every line of g5600 and g5600-fast (5,600 each) and of attract1 (78,000), and every replay
  checkpoint matches (movie1 5/5, play3b 10/10 with card EFF7BCEE, attract1 26/26); only
  the `ex` column (the mixed output's hash) moves, and the references that carry it were re-made (`tools/gates.sh`,
  `docs/TESTING.md`, `si.txt`, `si_fast.txt`).

  **Still gaps.** A voice that faded to silence stays allocated in the chip state (and runs every sample) until the
  game's key-off, as before; on hardware it would end, and the driver would see it free sooner. Release tails are as
  short as before (the old linear release ends the channel: 256 samples at RR 23; the hardware's logarithmic release
  is longer), and output-only code cannot lengthen them. The DSP effects (this bass sends IMXL 0xA to the DSP), the LFO
  and the filter are still missing; LPSLNK (decay 1 waiting for the loop start) is left out because no key-on of SA in
  the recordings sets it. Approximations of the envelope itself: the average step rate instead of the chip's pattern of
  long and short gaps, a step counter per channel, the 1/16 attack step above E 48 (attacks up to 15% short, all under
  2.4 ms; SA has no AR 25-30), AR 31 exactly instant (the chip may ramp for about 20 samples), the level turned into
  a gain as 2^(-level/64), by straight lines between the mixer's 16 steps a halving (the chip's own curve is
  piecewise linear within a halving; under half a dB apart), and no upper limit on KRS + OCT (the two related chips
  stop at 15; unreachable with KRS 0). The limit at zero for a
  negative KRS + OCT rests on one hardware report (F) and the two related chips; read literally, the manual's formula
  would make the item bass's low layer 1.4 times slower (still -17 dB at 1.3 s, a clear second pass): listening on a console tells
  the two apart.
- Sound effect banks (`.MLT`) that the game loaded before the snapshot are
  missing, so some effects are silent until a stage loads its own banks. Music
  is streamed ADX and plays.
- Host: `SA_WAV=out.wav` writes the mix (`SA_WAV_INDEX=idx.txt` also writes
  the WAV's length after each field, for `tools/research/audio_sim.c`). 3DS:
  `audio.c` streams it through `ndsp`; see "Audio output" below. It
  (config `audio_gate`, default 0) plays at
  any speed, with gaps where the game makes less than a second of sound per
  second. `audio_gate=1` brings the old rule back.

## The ARM7's address space

The sound CPU decodes 24 address bits (`arm7.c`, the out-of-line paths of `rd8/16/32` and `wr8/16/32`): below
0x800000 sound RAM (2 MB, repeated), from 0x800000 to 0xFFFFFF the AICA registers (32 KB, repeated), and the whole
16 MB again above. This is flycast's decode (`aica::arm::readMem/writeMem`: `addr &= 0x00FFFFFF`, sound RAM below
0x800000, else the registers at `addr & 0x7FFF`); it was not measured on a Dreamcast here, and MAME is said to map
only the 2 MB and the 32 KB block (not checked). Stores up there land in sound RAM or in a register's repeat (key-on and the ARM's reset bit included),
as on flycast; none was seen to do harm in the runs below.

It matters in Sand Hill. With every access at 0x810000 or above reading 0 and writing nothing, the sound stuck on a
loop on the console 26 s into the stage for the rest of the session (the music stream no longer fed, the sound worker
busy all the time). The board asks for
program 23 of bank 1 there, and the stage's bank 1 (`SANDHILL.MLT`'s second bank) has 8 programs (Ice Cap's and
Station Square's have 30). MASARU's program change (driver code 0x1368) refuses it: it writes -1 into the part's bank
base and leaves the part's old tone pointer. Every refused request leads to reads above 0x810000 (runs with the decode
differ from runs without it from the first refused request on, also on parts that never had a tone; how, was not
traced). Where the part has an old tone (the note-on's check at 0xB10), the note-on adds the base -1 to it, reads a
tone entry from driver code (an unaligned word: the ARM7 rotates it), may find a layer count of 0 and walks the layer
list from about 20 MB in steps of 0x30 until a layer's key and velocity range fits and a voice is free. With zeros
above 0x810000 no layer fitted until the pointer wrapped past 4 GB (about 90 million steps, 900 million ARM7
instructions: two to three minutes of sound time, longer in wall time on the console): the driver took no further
command, its looped voices stayed on, nothing was keyed off, pause did not reach them. The driver gets the refused
request once each time the game restarts that board sound (about once a second under the warp bot); which part gets
it, and so whether the walk meets a count of 0, depends on everything played since boot.

With the 16 MB repeat the walk is back in sound RAM at once and ends within a few steps. What the driver then plays
(the PC, Sand Hill act 0 as Tails, 9,000 fields, `-DAICA_DEBUG` slot log): 39 key-ons of a garbage tone (start
0x53A94C, sound RAM 0x13A94C, PCM16, no loop, TL 166 to 168, about -62 dB), each after a walk of 64 high accesses,
heard at most 0.2 s at a peak of 2 of 32,767 in the direct mix (this mixer has no DSP send, so its effect path was
not measured), none keyed for more than 0.1 s; and three long walks (about 3,100 high accesses each, the kind that
hung) that end in ordinary key-ons of the stage's own board sound. Nothing to hear.

The PC reproduced the hang on every engine and clock (the interpreter with the emulated clock, the fast engine with
the real-time clock) and in eight histories of the warp
bot (Tails and Sonic, acts 0 and 1, from a fresh boot or after Twinkle Park, the Mystic Ruins or Casinopolis): each
hung 5 to 16 s after the arrival, and none does with the decode. Casinopolis as Tails gets refused requests too.
`tests/arm7_decode_check.c` checks the decode and the walk; the gate `sound-driver` rides the eight histories on the
real-time clock, and every gate fails a run whose driver hangs (`tools/gates.sh` run()). The count of accesses at
0x810000 and above (`g_arm7_far`) is on the host runner's `aica:` line (`far`) and on the console's `aud:` line
(`far`, a second): above 0 means the refused request came and its walk ended.

## Channels nobody can hear

The mixer (`mix_sample`, `aica.c`) steps every keyed channel every sample, and a silent channel used to cost as much as
a loud one: the fetch, the interpolation's peek and every ADPCM nibble passed. As Tails, Casinopolis act 2 keeps 9 to
15 copies of one looped ADPCM sound keyed on at TL 247-254, an octave up, with the listener's envelope at its end:
57% of the mixer's work went to channels that add nothing, and the console's sound worker ran out of time (choppy
music). Three shortcuts, each switchable (`aica_set_quiet`, 0 = none,
3 = all, the default; the PC runner reads `SA_AICA_QUIET`), none of which changes a sample heard or a hashed field:

- **The quiet step (mode 1).** Before its step a channel is quiet when DISDL is 0, or, outside the envelope's attack,
  the envelope is silent (level 0x3C0) or TL + DISDL + the level reach 961 quarter TL steps. `att_gain` is 0 from 241
  TL steps (1 at 240) and `att_gain4` from 961 quarter steps (1 at 960), on the louder side; DIPAN only attenuates the
  other side. Outside the attack the level only rises until the next key-on, TL and DISDL change only between samples,
  and the step writes no register a heard channel keeps, so such a channel adds exactly 0 after its step (the full
  path added `x * 0 >> 15`). It takes `channel_step_quiet`: everything the full step changes (position, fraction,
  predictor, loop save, lp, the wrap, the one-shot end and its KYONB clear, the release, the envelope, the stream mute's
  block and ramp), nothing that only feeds the output: no fetch, and the peek only when its result outlives the sample
  (the position stands). A PCM position moves in one go when it passes no loop end. Nobody listening (`g_aica_mix` 0)
  steps every channel this way.
- **The peek reused (mode 2).** The interpolation's ADPCM peek decoded one nibble on a copy of the whole channel; the
  advance then decoded the same nibble with the same predictor again. The peek now decodes on locals and keeps the
  predictor it reached (`pk_*`, derived, not hashed); the advance takes it for its first nibble when the nibble is
  the same. The predictor cannot change while the position stands, and every advance and key-on clears the record.
- **The lazy step (mode 3).** An ADPCM channel (format 2; the streamed rings excluded) silenced by the envelope makes no
  sound until its next key-on, which resets its predictor; nothing but `aica_state_hash` reads the predictor (the
  guest sees the position, lp, sgc and eg). `channel_step_lazy` moves all of those exactly and owes the decoding: n
  nibbles from a position, never across a loop wrap (a wrap that restores the loop's predictor clears the debt and
  keeps the lap's part before it for `last`; a wrap without a saved loop predictor and the first crossing of LSA pay
  at once). `lz_pay` decodes what is owed before the channel ends, before a write that changes its SA, format, loop
  bits, LSA or LEA, before an SH-4 store or AICA DMA into the owed bytes, before a sound driver load, at a mode
  change, and in `aica_state_hash`, so every state line of the gates is the one of the full step; a key-on drops the
  debt. On the console nothing hashes: the debt is paid only at those events, so one pay may decode up to a whole
  lap or one-shot sample (LEA is at most 65,535 nibbles) inside one sample of the worker; a looped slot with LEA 0
  never wraps and pays whenever it owes 65,536 nibbles (`LZ_CAP`; a pay is exact at any point). Not covered:
  sound RAM under an owed channel changed by the ARM7's own stores or by a GD-ROM read through the SH-4's DMA pointer
  (`mem_phys_ptr`, emulated clock), which write sound RAM outside `aica.c`. No sample anyone hears can change (the
  channel is silent until its key-on, which drops the debt), but a host state line (its `ex` column) could then
  differ from mode 0's; for such a recording `SA_AICA_QUIET=0` is the reference. No gate's recording does it (every
  reference line is unmoved in mode 3). A hook in those writers (`mem.c`, `arm7.c`) would close it.

`tests/aica_quiet_check.c` runs every mode against mode 0 on forged channels (every format, loops, positions at
the loop start and end, every envelope phase, the gain boundary, the stream mute, register writes, key-ons, stores
and DMA between samples, state hashes mid-run) and requires equal samples and equal state; 15 planted faults must be
found. `AicaStats.quiet_samples`, `lazy_samples` and `lazy_decoded` count the shortcuts.

## Audio output (3DS)

The AICA produces each field's samples (735.7 at 59.94 fields/s) when the
field is emulated; ndsp plays them on the DSP's clock. Queueing every pump's samples as one wave buffer (4 x 2048 frames)
queues about one field (17-33 ms): one late frame runs the DSP dry, and a few
percent of slowdown (the night rooftop cutscene and parts of Emerald Coast at
90-95%) leaves a gap after every field, a 40-55 Hz buzz of clicks.
`audio_ctl.c` (no 3DS calls; `audio.c` is its ndsp side) sits in between, on the output side only (no emulated state changes):

- **Output gain and soft limiter** (`audio_limit.h`, applied in
  `audio.c`'s pop, before the fades; presentation only: the AICA ring, the
  state hashes and `SA_WAV` keep the unscaled mix). The AICA mix has the
  hardware's 12 dB of headroom, so the game would play 12 dB quieter than
  before; `config.txt` `audio_gain_db` (0 to 12, default 6) multiplies the
  samples (10^(dB/20)) and a static soft knee keeps the loudest moments inside
  full scale: up to -3 dBFS (23,197 of 32,767) the output is exactly gain x
  input; above it `out = knee + (FS - knee) * t / sqrt(1 + t^2)` with
  `t = (|in| - knee) / (FS - knee)`, which leaves the knee with slope 1 and
  zero curvature (C2: no audible onset), keeps falling off, and stays below
  full scale for any input (a 4 x overload comes out at -0.01 dBFS). No state:
  no attack or release to pump, no click when it engages. Per channel and per
  sample, in integers below the knee (the gain has 14 fraction bits; a
  multiply, a shift, two compares: 16 ARM instructions and no VFP
  compare, whose transfer of the flags the ARM11 pays for each time: a first
  float version had four per sample); only samples above the knee convert to
  float and add a square root and a division. At 88,200 samples a second
  that is about 1.5 million cycles a second on the main thread (0.2% of one
  core at 804 MHz), 0.03 ms per field. At the default 6 dB only a bus sum above
  1.42 x full scale reaches the knee: the loudest moment of 76 minutes
  of recordings (3.3 x on the bus) comes out at -0.13 dBFS instead of clipping,
  and a sine of 1 x full scale after the gain keeps its third harmonic 30 dB
  down (2 x: 13 dB). Measured on the mix of two replays (host `SA_WAV`, the
  limiter applied offline with the same integer arithmetic): play3b (8.9 min)
  had 0.275% of its samples at or beyond the old 1 x clip; with 6 dB the
  limiter shapes 0.008% of them (366 of 5,317 blocks of 0.1 s, at most 1.2% of
  a block) and the output peaks at -0.97 dBFS; movie1 (4.2 min): 0.77% old
  clip, 0.088% shaped, at most 8.9% of a block, peak -0.26 dBFS. With 12 dB:
  1.9% and 3.3% (a block at most 49%). `audio_gain_db=12` brings every level
  back to what it was before the headroom (a sum above 1 x is then shaped by
  the knee instead of cut flat). The `aud:` line ends with `gain`, the samples shaped in the
  second (`limited`) and the loudest sample after the gain in dBFS (`peak`:
  above 0 means the limiter had work); on Azahar with the DSP firmware, the
  play build's boot movies (movie1's replay) show `gain 6 limited 0 peak -6.0
  dB`: the movie's full-scale ADX stream is -12 dB on the bus and +6 dB after
  the gain. `tests/audio_limit_check.c` tests it on
  the host for every gain from 0 to 12 dB: no output beyond +-32767 for any
  16-bit input, gain x input exactly below the knee, odd symmetry,
  monotonic, slope 1 and no curvature step at the knee.
- 32 wave buffers of 1024 frames (128 KB linear memory), filled in ring
  order; a **target depth** of 90 ms (`config.txt` `audio_ms`), measured as
  of the frame's start (queued minus played, plus what the DSP played since
  the frame began, so the frame-time jitter does not show).
- **Rate control:** a PI controller on the filtered depth error sets the
  channel's playback rate (`ndspChnSetRate`, the DSP's interpolator
  resamples, no CPU cost): at most 1% slower (`audio_stretch`), 0.5% faster (only to drain extra depth). Sound stays gapless
  down to about 99% speed (96% with `audio_stretch=5`)
  at a slightly lower pitch when the slowness is smooth (no long frames);
  for slowness with stalls in it see the next two points.
- **One-off stalls are not slowness.** One frame far longer than the rest
  (the play build's 55 ms checkpoint hash every 3000 frames, a load the
  limiter resyncs past) takes its length out of the queue at once, and the
  game is at full speed before and after. When the frame-start depth falls
  by more than 30 ms in one pump, the depth the controller holds drops with
  it and climbs back to the target at 0.5% of real time (5 ms per second),
  so the queue is rebuilt over up to 11 s at 0.5-0.7% slower (9-12 cents;
  the rate eases into it over a second or two). Only a gradual fall (the
  game slower than real time) is taken back like slowness (up to the whole
  stretch), and so is the part of a stall that would put the held depth less
  than 5 ms above the soft-underrun threshold (that floor is about 30 ms;
  a queue resting just above it gets no extra push). If the queue comes
  back by itself (the limiter catching up after a long frame), the held
  depth follows it. After a refill the controller starts from the depth it
  finds (about a field below the target, where the fill stops) and from a
  fresh filtered error.
- **Recurring stalls are slowness.** Forgiving every stall (the second
  version) failed when stalls came every few seconds while the game was a
  little slow: they cost more than the 0.5% the rebuild gives back, the
  held depth walked down to the floor, and the next 45+ ms frame emptied
  the queue (a cut). Simulated over Emerald Coast with 16 random hitches
  of 30-60 ms in 50 s (6 seeds) at 99% speed: 39 gaps, 24 clicks against
  the first version's 31 and 9. Now a stall less than 12 s after the
  previous one (the slow rebuild of the deepest step takes 12 s) raises
  the target x1.5 like an underrun (up to 160 ms; the held depth climbs to
  it at 0.5%, and the target drifts back 5 s after the last underrun or
  recurring stall), and its loss is taken back like slowness unless the
  previous stall's loss came back by itself within 0.5 s (the frame
  limiter caught up, as it does after a long frame of less than 4 fields
  when the next frames have time to spare: that stall cost nothing). So of
  a series of stalls whose losses last, only the first is rebuilt slowly,
  and the integral learns the rest as the slowness it is. The first
  forgiven stall of a series still leaves the queue low for a second one
  2-3 s later, which can still cut or fade once; the raised target then
  holds the series (see the results below). The `aud:` line counts
  `recurring` stalls and `kept` losses.
  A first version (80 ms, PI on the target) rebuilt every
  stall within a second or two at up to 3.7% slower (65 cents): in play3's
  full-speed seconds 24 stretches below -1% (20.5 s, 4.5% of that time),
  13 below -2%, lowest 0.9628, most of them after one-off stalls (every
  checkpoint hash: 0.965-0.993); plus 41.8 s above +0.5% (draining at up
  to +1%).
- **What remains at full speed** (play3's 458 full-speed seconds,
  simulator, default settings): the rate is within 0.1% of 1 for 60% of
  the time, within 0.3% for 72%, within 1% for 98.8% (the second version:
  64%, 76%, 98.8%; the difference is the raised target after play3's 5
  recurring stalls, built up at 0.5% and drained at up to +0.5%). Stalls
  give 0.5-0.7% slower for up to about 10 s (lowest 0.9926 after the 10
  hashes, as before). In all 26 stretches below -0.5% (27.8 s; second
  version 26, 25.7 s). Below -1%: 9 stretches, 5.5 s (1.2%), below -2%:
  5, 1.3 s; lowest 0.9675 (-3.25%, 57 cents), the same as the second
  version: all of those but one 0.04 s dip follow real slowness (the
  seconds before ran at 88-96% with most frames slow): the rate was down
  for the slow stretch and takes 0.1-2 s to come back, or the queue a
  short slow patch emptied is taken back. Never above +0.5%. Of play3's 5
  recurring stalls only one loss is kept as slowness (frame 1427, in the
  slow opening cutscene); the hash at 15032, two seconds after a 56 ms
  frame the limiter caught up on, stays a one-off (rate 0.993, as before)
  but raises the target to 135 ms for about 15 s. `audio_stretch=1` keeps
  the pitch within 1% everywhere (play3: 32 gaps, 7 clicks), at the cost
  of fading out now and then wherever the game runs below 99% instead of
  playing it slower.
- **Soft underruns:** when the queue after a pump is below max(20 ms, 1.5
  average pump intervals; one long frame counts as at most two), the
  samples just pulled end with a 6 ms fade, the queue refills to the target
  and resumes with a 6 ms fade-in. Underruns less than 3 s apart (or less
  than 3 s after a recurring stall) raise the target (x1.5, up to 160 ms):
  fewer, longer gaps while the game stays slow; after 5 s without either
  it drifts back. A frame longer than the queue (loads, 85-440 ms in
  play3) still cuts the sound (a "hard" underrun); it then refills and
  fades in.
- The **50% gate** (config `audio_gate=1`): when it closes, the field mixed
  while it was open ends the stream with a fade; when it opens, the queue
  fills to the target first. The gate and `g_aica_mix` are unchanged, so
  emulated state, the state hashes and replays are unchanged. The
  default is `audio_gate=0`: sound plays at any speed (`main.c`: `play = audio && (!audio_gate || speed >= 0.5)`; mixing is
  skipped only while nothing plays). The load analysis below was made with
  the gate.
- The log gets an `aud:` line per second in every build (state, depth, its
  min-max, target, rate and its min-max, mean |rate-1|, hard/soft
  underruns, restarts, drops, stalls, recurring stalls, kept losses); the
  hardware-test `snd:` line has `under` (hard), `soft` and `depthmin_ms`.
- **Loads.** A 21-minute Azahar session (`az-0001`, a recorded session,
  16 loads): every time it loads a section, the music stutters,
  then runs fast to compensate, then balances. What the `aud:` lines and
  `frames.csv` show: a load starts with two long frames while the gate is
  still open (it closes after a whole second below 50%), one of 140-220 ms
  and about 16 fields later one of 670-870 ms, so the sound was cut, came
  back for a blip (the queue refills in 0.2 s) and was cut again; after the
  gate opens the level is uneven for 10-15 s (a 30-70 ms frame about every
  second: the log flush, 1,288 of the session's 1,357 frames
  with 15 ms or more of excluded time, median 34 ms; frames of 1-2 s while
  the level streams in). Every new
  stream reset the target to 90 ms, the first stalls raised it again
  (90, 135, 160 within seconds, the `aud:` target column), the clocks of the
  underrun rules stood still while stopped (the hard cut at the start of a
  load and the soft underrun after it counted as a series), every fill
  stopped up to a field plus a chunk (17-40 ms) above the target, which the
  rate control read as an error and drained at the +0.5% limit for seconds
  (the "runs fast"), and the rate swung over the whole 0.99-1.005 range
  from second to second. Now (all in `audio_ctl.c`, output side only):
  - after a cut (a frame longer than the queue) the sound stays off until
    0.4 s have passed without a frame longer than 80 ms (`calm_s`,
    `long_ms`): a load is one cut and one fade-in (60 ms, `fade_in_ms`)
    instead of cut, blip, cut. Meanwhile what is pulled is trimmed to the
    target. A refill after a soft underrun and a gate opening do not wait;
  - every start trims the pending samples to the target exactly (the
    oldest go), so the rate control starts with no error;
  - a stream that starts after the gate was closed takes `resume_ms`
    (135 ms, 1.5 x the target, also with `audio_ms`) as its target and holds
    it for `hold_s` (12 s): no decay and no raise by stalls (underruns still
    raise it);
  - the clocks of the underrun and stall rules run while the stream is stopped;
  - the playback rate changes by at most 0.3 x `audio_stretch` per second
    (`rate_slew`: 0.3%/s at 1%), starts a stream from the learned rate, and
    the held depth falls toward a lowered target at 0.25% of real time
    (`ref_slew`) instead of showing the whole excess as an error.
  The pitch limits are unchanged (1% slower, 0.5% faster).

`tools/research/audio_sim.c` runs the same `audio_ctl.c` (and a copy of the old
logic) against a model of the ndsp channel (160-sample DSP frames at
32728.5 Hz, linear interpolation, status as of the last frame), fed with a
replay's real AICA output and a session's timing: each second's frames get
work times with the `perf:` line's ftmin/ftavg/ftmax, the excluded time
goes to the second's last frame and main.c's limiter runs on them (play3:
596.4 s simulated against 599.2 s logged); `--lag N` models the AICA worker
thread running up to N frames behind, `--hitch F:MS` adds one long frame
(up to 16), `--nolimit` turns the limiter off (benchmark builds), and
`--events` lists every stall with whether it recurred and kept its loss.
Besides gaps and clicks it reports the pitch in the session's full-speed
seconds and the excursions there (stretches below -0.5, -1 and -2%, and
above +0.5%). Results on play3 (514 s with the gate open): 715 gaps, 613
of them clicks, with the old `audio.c`; 33 gaps, 10 clicks with the first
version; 32 gaps, 7 clicks with the second (every stall forgiven); 31
gaps, 7 clicks now (loads of 85-440 ms, the game's slow stretches, a few
checkpoint hashes); gap time 7.7 s -> 7.1 s -> 7.3 s -> 7.4 s; audio lag
33, 79, 88, 91 ms mean. The slow rebuild after stalls costs about 3 of
those gaps (at the same 90 ms target the first version gets 29 gaps, 6
clicks, with its sags), and `audio_ms=80` about 5 more (36 gaps, 10
clicks, 87 ms lag); `audio_ms=100` gives 24 gaps, 6 clicks at 96 ms lag
but 15.5 s below -1% at full speed (the slow stretches drain a deeper
queue that full-speed seconds then rebuild). Seeds 1-3 of the frame-time
placement and worker lag up to a field give the same picture (29-33 gaps,
6-11 clicks; first version 35-37 and 8-13). Recurring stalls, constant
speed over Emerald Coast (frames 18000-21000, 50 s): with 16
random hitches of 30-60 ms (6 seeds, 18 runs) 41 gaps, 20 clicks, against
76/27 for the first version and 89/54 for the second (99%: 16/5 against
31/9 and 39/24); with a hitch every 2, 3, 5 or 10 s of 30-70 ms at
96-100% (100 cases) 293 gaps, 137 clicks, against 451/214 and 495/237.
A 40 ms hitch every 2 s at 99% leaves 2 gaps (1 click: the second hitch,
while the first is rebuilt slowly; first version 0, second 8 with 6
clicks); 60 ms every 3 s at full speed 1 gap (first version 15 faded,
second 7 cuts). One-off stalls and smooth slowness are handled exactly as
before. At a constant 99/97/95/90% over Emerald Coast: 419, 1169, 1684,
2423 clicks per minute with the old `audio.c`; 0, 0, 2 (faded), 23
(faded) gaps per minute with every version since. The pump costs about
0.4 us on a 3.9 GHz PC (25 us per emulated second; the sample copy
dominates).

**Session mode.** `audio_sim ... --session frames.csv` takes
the pump times of a real session from its `frames.csv` (a
field's pump ran at `t_end - sleep`, its frame started at the previous
field's `t_end`, `F_PLAY`/`F_MIX` are the gate) instead of synthesising
them from the `perf:` lines, so a load's long frames, the log flush every
second and the streaming hitches after a level opens are exactly the
session's. The log has no AICA output: the samples per field come from the
`perf:` lines (59.94 or 50 fields per emulated second) and the content is a
loud synthetic tone (`tone` as the WAV, `-` as the index: every cut is a
click). It prints a table per load (the `scene:` lines: from the first
loading line to 900 fields after the next gameplay line) and for the whole
run: gaps, clicks, hard and soft underruns, fades, restarts, target raises,
seconds at the slow and fast rate limits, `wob` (seconds in which the rate
moved by 0.5% or more), `tv` (total variation of the rate). Checked against
the log's own `aud:` counters over the session (before the change: hard 70
logged / 82 simulated, soft 64 / 69, restarts 155 / 156, recurring stalls
915 / 635 (the log counts more of the small flush stalls), kept 136 / 141).
`tools/research/audio_sim_suite.sh` runs the cases above (play3, seeds, constant
speeds, the hitch series) with one build of the simulator and sums them.

`az-0001`, 21 minutes, 16 loads (loads 2..16 = the 15 level loads, the first
window is the boot; windows overlap a little, so the totals count a few
fields twice), controller before the change -> now:

| | before | now |
|---|---:|---:|
| whole session: gaps / cuts (clicks) | 151 / 82 | 138 / 77 |
| hard / soft underruns, restarts | 82 / 69, 156 | 77 / 61, 140 |
| target raises | 70 | 43 |
| gap time | 81.9 s | 92.5 s |
| seconds the rate moved by 0.5% or more | 177 | 13 |
| seconds at the slow limit (0.99) / fast limit (1.005) | 162 / 43 | 72 / 21.5 |
| total variation of the rate | 490% | 281% |
| mean abs(rate - 1), seconds below -0.5% at full speed | 0.335%, 100 (145 s) | 0.296%, 68 (153 s) |
| loads 2..16: gaps / cuts | 70 / 46 | 54 / 39 |
| loads 2..16: hard / soft, fades | 46 / 24, 72 | 39 / 15, 54 |
| loads 2..16: target raises | 48 | 20 |
| loads 2..16: seconds at slow / fast limit | 27.6 / 27.7 | 12.1 / 17.2 |
| loads 2..16: seconds with a 0.5% swing, rate variation | 54, 195% | 1, 110% |
| Windy Valley start (61694-61935 + 900): gaps / cuts / soft | 10 / 4 / 6 | 8 / 6 / 2 |
| Windy Valley start: target, rate range, seconds with a swing | 90/135/160, 0.990-1.005, 6 | 135 held, 0.990-1.0008, 0 |

The gap time grows because the sound now waits 0.4 s after a cut instead of
restarting into the next one (0.15-0.2 s per cut; the 15 level loads lose 16
gaps and 7 cuts); the cuts that remain are frames longer than the queue
(2-5 s hitches while a level streams in, the load's first long frame). The
original problem pairs (cut, blip, cut 16 fields later) are single cuts now.
Music keyed on during a slow load (fields 39010 and
40877 of the replay): the load runs at 40-80% speed, so the 50% gate is
closed, nothing is mixed and the sound that starts there is not heard until
the gate reopens (f39046 and f40900, 0.6 s and 0.35 s of emulated time
later); the controller can only play what the AICA mixed. This change does not
touch the gate, and the two keyed-on sounds are lost as before. It does move
the first audible sample after the gate reopens from 6 to 9 fields (0.10 ->
0.165 s) and from 6 to 9 fields (0.10 -> 0.14 s) because the new stream fills
to 135 ms, not 90, and starts with a 60 ms fade-in. A lower gate in the
simulator (`--gate 0.35`: the stream stays up through both loads, one cut,
restart 13 and 3 fields after the key-ons, f39023 and f40880) buys that at the price of
chopped sound through every load at 40% speed: gap time 92.5 -> 100.8 s
(0.30: 107 s, 0.20: 117 s), 142 gaps against 138. Playing a sound keyed on
during a slow load from its start needs the AICA to keep mixing into a
buffer the gate does not drop, and the picture and the later sounds then
lag by that buffer; not done here.

The existing cases (`audio_sim_suite.sh`, before -> now): play3 32 gaps / 7
clicks -> 28 / 6 (gap time 7.6 -> 9.0 s, mean lag 90 -> 99 ms, mean pitch
deviation at full speed 0.183% -> 0.224%, 23 -> 16 stretches below -0.5%), the
three seeds with a worker lag 101 / 23 -> 87 / 20, constant 99 / 97 / 95 /
90% over Emerald Coast 0 / 12 / 16 / 33 gaps -> 0 / 10 / 15 / 34, 16 random
hitches at 99 / 98 / 100% 40 / 24, 60 / 27, 7 / 6 -> 35 / 20, 54 / 24, 3 / 1,
the 100 periodic-hitch cases 965 / 386 -> 856 / 301, the two single cases 6 / 1
and 4 / 3 -> 6 / 1 and 4 / 2.

## The sound worker's core and the real-time sound clock

**Where the sound side runs.** The AICA and the ARM7 run on a worker thread ("Sound on a second core" under "3DS
performance work" has the protocol). The apps run the sound worker on core 3, else core 2, else core 1 (`sound_core`); a thread that cannot
be created, never runs or reports the main thread's core goes on to the next core (`main.c` `start_sound`).
`sound_core=N` tries only that core; `sound_core=main` keeps the sound on the main thread.

**The real-time sound clock** (the play app; detail in `docs/design/fast-runtime.md` section 5).
With the emulated clock the AICA makes only as much sound as the game lets emulated time pass: at half speed, half a
second per wall second. The output queue then runs dry, refills and fades in again and again (on a console: sound on for half a
second, off for half a second, whenever the game ran below 30 fps). A Dreamcast's sound
chip has its own clock. Config `audio_clock=real`, the play app's default, gives it one:
- the sound worker runs the ARM7 and the AICA by wall time and keeps about `audio_ms` (90 ms) queued at the DSP, at
  exactly 44.1 kHz, without the rate control above (`aica.c` "the real-time sound clock", `audio.c` `audio_rt_run`);
- the SH-4's stores to sound RAM go through the worker's queue in program order, and the driver's mailbox window
  (sound RAM 0x13000-0x13FFF) is published after every chunk;
- after `audio_hold_ms` (250 ms) of wall time without emulated time passing (a disc load) the sound fades out and the
  clock holds.

Such a session depends on wall time, so it does not replay exactly: its log's `engine:` line ends in ` sound=real` and
the fast replay path refuses it. A replay always runs with `audio_clock=emulated`, and so does the hardware test by
default (repeatable runs). That is the cause of the sound cuts in the hardware test's replays while the game is slow.
A recording that is to replay needs `record=1` and `audio_clock=emulated` in the play app. The clock needs the worker
thread, the DSP and the fast runtime; without one of them it falls back to the emulated clock and logs why (`sys:
audio_clock ...`). It was chosen over time stretching; `audio_stretch` keeps its 1% (`audio_ctl.c`). Checked on the host
and in Azahar, and it is the clock of the app's play sessions on the console.

With the driver running, the game goes through the Sonic Team logo, the opening
FMV, the title screen, the main menu and character select into Sonic's story in
Station Square (host runner with `SA_PRESS_START=1`, frame ~1600). All of it is
drawn correctly by the software rasteriser.

Debug view: `SA_FULLBRIGHT=1` (host) or `EXTRA_CFLAGS=-DSA_FULLBRIGHT ./build.sh`
(3DS) replaces every base colour with white, so textures show through fades.
`EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh` (or `./build.sh EXTRA_CFLAGS=-DSA_AUTOSTART`:
both forms are recorded in `build_id.h` and the flags stamp; the build name
`SA_FLAVOUR` is then `play-fast-bench`) taps START for unattended Azahar
runs (without `replay.txt`; no memory card, so no card screens): held in
frames 30-35 of every 40 until frame 2500 (last tap 2470-2475), the same
inputs as `SA_PRESS_START40=1` on the host, so the 3DS `hash: frame N` lines
equal a host run with `SA_PRESS_START40=1 SA_RTC_BASE=2400000000
SA_FRAMELOG=dir` (checked for every 3,000 frames up to 15,000 in video mode
60). In mode 60 it goes: the Sonic Team logo (from about frame 230;
without taps it runs to 600 and the opening movie follows) cut short at
about 320, the title fading in at about 460, "Press Start Button" from
about 650, the tap at 670 opens the main menu, 710 Adventure, character
select from 760, taps at 790 and 830 pick Sonic and Game, the Station
Square title card at about 1,200, the story's opening cutscenes, the Chaos
0 fight from about 7,750. With no input Sonic loses every life there: GAME
OVER from about 11,500 to 13,700, then the title again (about 14,000) and
the attract demos (from about 14,700, "Press Start Button" in the corner).
A title screen late in an unattended run is this return, not a missed tap
(an unattended run from before the video timing change was in the fight at
frame 9,252 and on the title at 14,994).

make does not track `EXTRA_CFLAGS`, so `build.sh` does: each build directory
keeps the flags it was built with (`build/3ds-fast/cflags.txt`,
`build/3ds-fast-hwtest/cflags.txt`), and when they change it deletes that
directory's objects before make runs. The generated `recomp_*.o` (minutes
each) are kept unless a changed `-D`/`-U` macro appears in their sources or
the headers their `.d` files list, or a flag other than a macro changed. So
switching between the app and a test build needs no touching; the boot still
refuses mixed objects of `main.c`, `hwlog.c` and `hwsys.c` (`main.c`
flavour_mix). A change of the Makefile's own `CFLAGS` is not covered: clean
then. `SA_AUTOSTART` and `SA_STATELOG` are used only by
`source/platform/3ds/main.c` (and the build name `SA_FLAVOUR` in `hw.h`);
`SA_HWTEST` (the `HWTEST` macro of `hw.h`) by `main.c`, `hwlog.c` and `hwsys.c`.
`main.c` passes in which kind of run it is (see [Saves
(VMU)](saves-vmu.md)). (The app and the hardware test build in
`build/3ds-fast` and `build/3ds-fast-hwtest`, each with its own
`cflags.txt`, so switching between them never rebuilds the generated files.
The macro lists above are those of the exact engine: `SA_HWTEST` also
reaches core files (the `where:` sampler in `where.h`, `recomp.c`,
`sh4.h`, `ninja_native.c`, `game_native2.c`) and more platform files
(`pvr_c3d.c`, `whereprof.c`, `hwprobe.c`, `fastapp.c`), and `vmu_sd.c`
gets `HWTEST` from `main.c` (where the boot card's copy goes: `vmu.bin`
in a run folder, else `log_vmu.bin`). The flags stamp covers all of
them.)
