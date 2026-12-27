# Sound

The AICA and its ARM7 driver CPU are emulated in `source/core/sound/` (`aica.c`, `arm7.c`). The RAM snapshot holds no
sound RAM, so the driver the game uploaded at boot is gone while the SH-4 library still expects it, and movies would
stall waiting for the audio clock. `dc_boot` (`source/core/hw/dc_hw.c`) therefore loads `/SONICAD/MASARU.DRV` from the
disc into sound RAM and starts the ARM7, as the game did.

## The ARM7

`arm7.c` is an ARMv4 interpreter running `ARM_PER_SAMPLE` (128) instructions per sample, a guess the driver's timing
depends on. An idle poll loop sleeps until a FIQ or an SH-4 write (`g_arm_wake`).

## The AICA

`aica.c` models 64 channels (PCM16, PCM8, ADPCM, loops, pitch, release), the slot monitor, timers and the interrupt
registers. Behaviours the game depends on: a one-shot channel that ends clears its KYONB; idle slots report SGC 3; LEA 0
is a real loop end (the banks have empty layers with LSA = LEA = 0); an ADPCM difference saturates before it is added.

The mix follows the hardware's dB laws through an integer table, so host and 3DS mix the same samples, keeps the bus's
12 dB of headroom, and interpolates samples linearly. Not modelled: DSP effects, LFO, filter, LPSLNK. Banks loaded before
the snapshot are missing until a stage loads its own.

The listener's envelope: each channel has a second envelope following the chip's attack and decays, folded into the
mixer's attenuation (`att_gain4`); the rules and their sources are in the comment above `Env` in `aica.c`. It is output
only. The slot monitor and registers keep the old model, because the driver polls the monitor to pick voices, and a real
envelope there would change every recording. Only the `ex` column of state lines depends on it.

## Mono

Bit 15 of the common register `0x2800` is the chip's mono. The game's driver writes `0x000F` there for Stereo and
`0x800D` for Mono: the bit, and master volume 13 instead of 15. What the chip does with it, by two public
descriptions:

- Sega's "AICA Sound-block User's Manual": the pan settings no longer count, neither a channel's (DIPAN) nor those of the
  effect outputs and the two CD inputs (EFPAN), so every sound goes to both sides at full level. A sound that was on one
  side then has twice the power, and the manual says to lower the master volume: 13 is -6 dB. MAME's `aica.cpp` does the
  same.
- flycast's `sgc_if.cpp`: both sides get half the sum of the finished left and right.

For a sound on one side, and so for a film's or a song's two tracks, which the game plays as two channels panned hard
left and right, both come to the same: each ear hears half of both tracks. They differ for a sound in the middle: with
the driver's volume 13 the first makes it 6 dB quieter than in stereo. The mixer takes the second way, the mean of the
two sums before the clip. In a trial with the game the first way made voices and effects in the middle 6 dB quieter
for long stretches; with this one the opening films were 0.6 dB quieter than in stereo and eight places 0.2 dB. Where
the music is wide, ten seconds can be up to 3 dB quieter (2.7 dB at most in the recordings). The mean is never larger
than the louder side, so nothing clips that does not clip in stereo. The master volume is not modelled, in mono as in
stereo. Of what else mono touches in the chip, the DSP effects and the CD inputs are not modelled at all; films and
songs come as ordinary channels.

The bit counts from the very sample of the write on, also inside a piece of the runs (`g_run_mono`). Its cost: two
tests a piece in stereo; in mono there is one side less to clip, and the loop that writes a piece out is 20 instructions
a sample in the 3DS build, in stereo 25 (counted, not timed on a console; a PC took 0.7 clock ticks a sample more, of 19
with no channel playing and 322 with 48). `tests/mono_check.c` compares it with sums of its own.

A kept Mono ([boot-and-hle.md](boot-and-hle.md), "The console's settings in the flash"): on a console the game reads
the setting at its start and orders the driver to Mono. That lies before the start-up image, and the driver itself
starts after it, with `0, 0, 0x000F`. So the first of those writes with a volume in it becomes `0x800D`
(`aica_start_mono`). After it the register is the game's: counted over films, eight places, menus and a soft reset,
nothing but the Options page writes the bit again, and the driver's volume order writes the low byte alone.

## The ARM7's address space

The sound CPU decodes 24 address bits (`arm7.c`, `rd8/16/32` and `wr8/16/32`): sound RAM below `0x800000` (2 MB,
repeated), the AICA registers up to `0xFFFFFF` (32 KB, repeated), and the whole 16 MB again above. This follows flycast;
it was not measured on a Dreamcast.

It matters in Sand Hill. The stage asks for a program its bank lacks; the driver refuses but keeps an old tone pointer,
and the next note-on walks a layer list from about 20 MB until a layer fits. With zeros up there the walk ran for minutes
of ARM7 time and the driver stopped taking commands. With the repeat it ends. How long it takes depends on what lies in
sound RAM: at most about 3,200 accesses a second in the gate's runs of the stage. One second of 28,435 in the emulator's
logs had 103,780: the sound queue ran dry up to four times and about 70 ms of sound were lost. No console log has shown
that. The walk is the game's own, so it stays.
`tests/arm7_decode_check.c` checks the decode and the walk; the gate `sound-driver` rides eight Sand Hill histories, and
every gate fails a run whose driver hangs. `g_arm7_far` counts accesses at `0x810000` and above (`far` on the `aica:` and
`aud:` lines).

## Channels nobody can hear

The mixer (`mix_sample`) steps every keyed channel every sample. As Tails in Casinopolis many near-silent copies of one
sound kept the worker busy. Three shortcuts (`aica_set_quiet`, 0 none to 3 all; 4, the default, is also "Many channels at
once" below; host `SA_AICA_QUIET`), none changing a heard sample or a hashed field:

1. A channel past the point where the gain is 0, outside its attack, adds exactly 0 and can only get quieter until its
   next key-on; `channel_step_quiet` advances its state without fetching or mixing.
2. The interpolation's ADPCM peek keeps its predictor for the advance.
3. An ADPCM channel silenced by its envelope is stepped lazily (`channel_step_lazy`), and `lz_pay` decodes what is owed
   before anything could read or change it. Not covered: the ARM7's own stores or a GD-ROM DMA into owed bytes, which
   could move a host `ex` value; `SA_AICA_QUIET=0` is the reference then.

`tests/aica_quiet_check.c` compares every mode with mode 0 on forged channels.

## Many channels at once

Sample by sample a heard channel costs the console's sound thread about 550 clock cycles a sample, 30 ms of every second
beside some 245 ms of its own, so it kept up with about 25 heard channels of the chip's 64. The game goes past that where it
starts a short sound again and again: in Twinkle Park a kart that scrapes along a barrier starts up to one a field, 44
copies at once for about a second. That is the game's own doing (the interpreter plays the same channels), free on the
Dreamcast's chip; here the 90 ms queued ahead ran out and the sound broke up. The title's own demo of Speed Highway act 1
has such a second too, some 39 seconds in (up to 40 channels): nobody has to press a key for it.

With the real-time clock the mixer now takes one channel at a time through a piece of up to 64 samples, with its registers,
gains and format worked out once ("the runs" in `aica.c`, `aica_set_quiet` 4; the app's `audio_runs=0` goes back). Channels
do not see each other, so only what looks at one or changes it in the middle of a piece must catch it up first: the slot
monitor's reads, a write to its registers, a KYONEX, a store into sound RAM. No copy is left out: the chip's state and every
value the ARM7 reads are the same, and so is every sample but a stray one now and then (6 in 5.2 hours of sound compared;
five of them by one step of 32,768, the largest by 1,242). When the driver takes a playing voice again, the slot reads the
driver's own memory for the 2 to 4 samples until the new start, and the driver writes there in the same moment.
`tests/aica_quiet_check.c` checks all this as the other modes, that case by itself too, and that 50 channels go in long
stretches at the rate at which the sound driver looks at them. In the hardware test in Azahar
(`audio_clock=real`) a heard channel took 18 ms of a second instead of 47, and that second of the demo came whole: with
`audio_runs=0` the thread made 568 ms of sound in it, with 19 gaps. On a New 3DS XL (2026-12-26) the sound had no gap in
99 seconds of play in Twinkle Park 1 and none in 67 in Speed Highway 1.

To see a place's load on the PC: `SA_SOUNDLOG=sound.txt` with a fast host runner, then `tools/reports/soundload.py`. On the
console the log's `aud:` lines have it (`busy`, `ch`, `keyons`, `late`).

## Audio output (3DS)

`source/platform/3ds/audio.c` streams the mix through ndsp; `audio_ctl.c` holds the queue logic without 3DS calls, so
`tools/research/audio_sim.c` (`audio_sim_suite.sh`) can run it against a model of the DSP. All output only.

- Gain and soft limiter (`audio_limit.h`): `audio_gain_db` (default 6) makes up for the bus headroom; a stateless soft
  knee keeps peaks below full scale. `tests/audio_limit_check.c` checks it.
- With the emulated clock (hardware test, replays): a target depth (`audio_ms`) held by changing the DSP's rate by at
  most 1% (`audio_stretch`), fades at every gap, and after a cut silence until frames are short again (`calm_s`).
- With the real-time clock, the default: wall-time production at exactly 44.1 kHz ([fast-runtime.md](fast-runtime.md),
  "The real-time sound clock").
- The exit (`audio_exit`): libctru's `ndspExit` waits for its thread and for the DSP without a limit, so it is called
  only when the thread sees a DSP frame within 200 ms; else the rest is left to the end of the process.
  `tests/audio_dsp_check.c` checks it against a DSP that says nothing more.

The worker runs on core 3, else 2, else 1 (`sound_core`, `start_sound` in `main.c`); `sound_core=main` keeps sound on
the main thread. libctru makes its own thread, which hands the DSP its wave buffers, on the game's core; `ndsp_core=2`
(the `threadCreate` wrap in `audio.c`) puts it on core 2, as `auto`, the default, does on a New 3DS (on a New 3DS XL the
sound had no more breaks that way in a replay, and none was heard in play). On the host `SA_WAV=out.wav` writes the mix
and `SA_WAV_INDEX` its length per field.

## Debug view

`SA_FULLBRIGHT` draws every base colour white. The benchmark build (`-DSA_AUTOSTART`) taps START in fields 30-35 of
every 40 until field 2500, as the host's `SA_PRESS_START40=1` does, so their `hash:` lines match. The taps reach Sonic's
story; with no more input he loses the Chaos 0 fight, GAME OVER comes near field 11,500 and the title returns near
14,000. A late title in such a run is that, not a missed tap.
