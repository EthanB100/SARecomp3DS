# Logs and bug reports

Every file here is in `sdmc:/3ds/sarecomp/`, next to the game files and your save.

## The session log

The app keeps no log unless you turn it on: at the first start ("Help improve the game?") or later in the Menu,
Settings, Log, Session log. The choice takes effect at the next start.

If the game does not start at all, write the line `log=1` into `config.txt` in the same folder (make the file with a
text editor if there is none). If `settings.txt` there has a `log=` line, change that line instead: it wins.

With the log on, each start writes `log.txt` and keeps the previous one as `log_prev.txt`. It holds:

- the build, the console model, system, kernel and Luma3DS versions, the memory layout;
- the SD card's size, free space and speed, whether the DSP firmware is there, the names of your `.gdi` files and
  bottom-screen pictures;
- every setting, and a checksum of your memory card (not its contents);
- once a second: the speed, the sound's state, the 3D slider, and where you are in the game (level, act, character,
  position); warps, HOME and sleep, disc reads and errors;
- after a crash, `crash.txt`.

It never holds your name, friend code, serial number, MAC address, Mii, language, country or Wi-Fi settings: the app
never reads them. For the update check the app asks the system only whether the console is online, and the log's
`update:` lines record the app's version and the check's result (up to date, newer, offline, no answer and the like,
with its time). Each attempt of the check has a line of its own (`update: try 1`, and `try 2` when the network ended the
first): how it ended, and the times until the name was found, the connection made, its handshake done and the first byte
there. For Update now the app also reads the battery level, whether the charger is in and the SD card's free
space, and the `update: install` lines record them with the file's size, the start of its SHA-256, the HTTP status
and the host a download was sent on to, or refused to be sent on to: a GitHub host or, on a network that answers in
GitHub's place (a Wi-Fi sign-in page, for example), that page's host name. Each request of the download has a line of
its own: the host's name (never the full address, because GitHub's is signed), the times until the name was found, the
connection made, its handshake done and the first byte there, the bytes and KB/s, and the result. No line holds your
internet address or your Wi-Fi network's name. Times count seconds from the start.

## The bug-report recording

Settings, Log, Bug-report recording turns the log into a recording that replays your session exactly on the PC. It
adds the console's clock at the start, every controller change, a state checkpoint every 50 seconds and a copy of your
memory card as the session started (`log_vmu.bin`). Turn it on only when someone asks for a replay; the sound may cut
out while the game runs slowly.

The hardware test always logs and records, into a numbered run folder `logs/NNNN/`
([CONSOLE_TESTING.md](CONSOLE_TESTING.md)).

## Reporting a problem

Turn the log on, restart the app, make the problem happen again, then attach `log.txt` (or the run folder) to an
issue. Check that it is the new log: its date and its `sys: build` line.

Never attach:

- your save card: `vmu_a1.bin`, `vmu_a1.bak`, `vmu_a1.tmp`, `log_vmu.bin`, `log_prev_vmu.bin`, `replay_vmu.bin`, or
  a run folder's `vmu.bin`;
- the game: `postpal-main-ram.bin` or its packed copy, the `.gdi` or a track;
- the whole `sarecomp` folder.

Delete a run folder's `shots/` if you would rather not share pictures of your game.
