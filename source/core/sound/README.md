# source/core/sound: the AICA

| Files | What |
|---|---|
| `aica.c/h` | the AICA sound chip: its registers, the 64 channels (PCM and ADPCM playback, pitch, envelopes), the stereo mix, timers and the interrupt controllers |
| `arm7.c/h` | the ARM7DI interpreter of the sound CPU; with the generated `source/recomp/arm7_static.inc` (`tools/recomp/arm7gen.py`) it also runs the game's sound driver as compiled code |
