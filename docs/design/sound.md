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

## The ARM7's address space

The sound CPU decodes 24 address bits (`arm7.c`, `rd8/16/32` and `wr8/16/32`): sound RAM below `0x800000` (2 MB,
repeated), the AICA registers up to `0xFFFFFF` (32 KB, repeated), and the whole 16 MB again above. This follows flycast;
it was not measured on a Dreamcast.

It matters in Sand Hill. The stage asks for a program its bank lacks; the driver refuses but keeps an old tone pointer,
and the next note-on walks a layer list from about 20 MB until a layer fits. With zeros up there the walk ran for minutes
of ARM7 time and the driver stopped taking commands. With the repeat it ends within a few steps.
`tests/arm7_decode_check.c` checks the decode and the walk; the gate `sound-driver` rides eight Sand Hill histories, and
every gate fails a run whose driver hangs. `g_arm7_far` counts accesses at `0x810000` and above (`far` on the `aica:` and
`aud:` lines).

## Channels nobody can hear

The mixer (`mix_sample`) steps every keyed channel every sample. As Tails in Casinopolis many near-silent copies of one
sound kept the worker busy. Three shortcuts (`aica_set_quiet`, 0 none to 3 all, the default; host `SA_AICA_QUIET`), none
changing a heard sample or a hashed field:

1. A channel past the point where the gain is 0, outside its attack, adds exactly 0 and can only get quieter until its
   next key-on; `channel_step_quiet` advances its state without fetching or mixing.
2. The interpolation's ADPCM peek keeps its predictor for the advance.
3. An ADPCM channel silenced by its envelope is stepped lazily (`channel_step_lazy`), and `lz_pay` decodes what is owed
   before anything could read or change it. Not covered: the ARM7's own stores or a GD-ROM DMA into owed bytes, which
   could move a host `ex` value; `SA_AICA_QUIET=0` is the reference then.

`tests/aica_quiet_check.c` compares every mode with mode 0 on forged channels.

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
