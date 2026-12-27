# What is new: the update notice's bullet points and longer list

When a newer version is out, the page "A new version is out" lists a few points that say what changed. They come from
the signed notice (`manifest-v1.txt` on the `update-manifest` branch), inside the signature, so the game shows only text
the project signed. From 0.5.1 on the page also has a row "What's new" when the notice brings a longer list (`note`
lines, below). The page is drawn by the installed version: 0.5.0 shows the points alone, and the first update that can
show the longer list is the one after 0.5.1. The grammar is in `source/platform/3ds/update_core.h`; the parser is
`update_core.c` (`take_text`); the checks are in `tests/update_check.c` (part 3b).

## The line

    point <name> <text>

- `<name>` is the game's name in the notice, `sarecomp3ds`. The game reads only its own points; the line of the retired
  separate 3D game, `sarecomp3ds-3d`, never gets any.
- `<text>` is everything after the space that follows the name: 1 to 56 characters, printable ASCII (0x20 to 0x7E),
  no space at the start or the end. It may contain spaces.
- At most 4 points per game are kept, in the order of the file. The lines may stand anywhere between line 1 and
  `end`.

Example:

    sarecomp3ds-update 1 release
    seq 3
    game sarecomp3ds 0.5.2 <size> <sha256> v0.5.2/sarecomp3ds.cia
    point sarecomp3ds Faster update download
    point sarecomp3ds Check now in Settings > Game
    end
    sig k1 <88 base64 characters>

## The longer list

    note <name> <text>

The same rules at other bounds: 1 to 110 characters, at most 12 per game, in the order of the file. A note never needs a
point, nor a point a note.

0.5.0 does not know this line and ignores it (below): its own parser, built from its commit `7b2948a5`, read 19,945 of
20,000 signed notices with random notes field for field as the same notices without them, up to 4,093 bytes; the other 55
were over 4,096 bytes and refused.

How much fits beside four points in the file: everything but points and notes takes about 390 bytes, four points of 56
characters 300, a note 18 and its text. Twelve notes of 110 characters are 1,536 bytes, the whole file then about 2,230.
By size alone 26 such notes would fit, 34 of 80 characters; the format takes 12.

## Bounds and what the game does with a bad line

- The whole file stays within 4,096 bytes, as before. A file over that is refused whole, points or not. Four points
  of 56 characters take 300 bytes.
- A point line that breaks a rule (too long, a space at either end, no text, another name, a fifth point) is ignored,
  and so is such a note (a thirteenth, for example). It never makes the notice unreadable: a point is text to show, and
  a mistake in one must not hide a new version from every console.
- The file's byte rule still applies first: a control character, a tab, a CR or a byte above 0x7E anywhere refuses
  the whole file. The parser checks the point's bytes again on its own (the host test calls it directly).
- Line kinds the game does not know are ignored, as since the first version that checks (0.5.0). The host test pins this
  with lines a later format might add (`whatsnew`, `link`, `image`, `game-v2`, `min`, a `note` for another name), so
  that a later addition never makes 0.5.0 refuse a notice, as long as it keeps to the file's byte rule and its 4,096
  bytes (0.5.0 refuses a file that breaks either). The `point` line's meaning is fixed by 0.5.0, the `note` line's by
  0.5.1: a later variant of `point` (for example a language tag after the name) would be shown to 0.5.0 as part of the
  text. A second `seq` line, or a second `game` line for one name, is still refused, points or not.
- A notice without point lines is read exactly as before.

`tools/packaging/update_manifest.py` is strict where the game is lenient: `set` refuses a point or a note the game would
not show, and a file over 4,096 bytes, and prints how long the file is. Its bounds only repeat those of
`update_core.h`, so it then compares what the game's own parser reads (`update_verify`) with the texts it was given, and
refuses when one is missing.

## On the page

The points of this start's answer are listed under the first paragraph ("Sonic Adventure 0.5.2 is out. You have
0.5.1."), one per line, each after a bullet (the system font's U+2022, or "-" without it). With points, the third
paragraph ("This page shows once for each new version. ...") is left out to make room. A page shown for an answer kept
from an earlier start has no points and no Update now (update.txt keeps only the version).

The page picks the largest of three text sizes at which every paragraph fits above its rows, measured with the
console's own font. While the paragraphs do not fit even at the smallest size, the last point is left out, then the one
before it (never the first paragraph itself), and the log says how many (`update: page: N points left out (no room on
the page)`). A point that is one word wider than the line is cut where it fits.

Four points fit beside the long "Update now" paragraph when each stays on one line, on a console up to about 50
characters. The emulator's letters are narrower: a point that just fits there wraps on a console, and then the last
points are left out. So write the most important point first and keep each to 50 characters. The page with points was
seen in the emulator, not yet on a console (the width is reckoned from a photo of its letters). To look at a page before
a release, serve a test manifest (`update_manifest.py test-install ... --point ... --note ...`, the test server's
`install` mode).

### The row "What's new"

It stands last, under Not now and Update now (or OK), only when this start's answer has notes for the game. Not now
stays the row selected at first. A opens the page "What's new in 0.5.2": the notes in the text size 0.50, each after a
bullet, its further lines set in under the first. Up and Down scroll by one line while there is more, with a bar at the
right as in long lists; B goes back to the update page, on the same row, with nothing chosen (`warpmenu.c`: `P_NOTES`,
`notes_lines`). HOME works there as on the update page.

The third row takes 18 pixels, and the points do not pay for it. They are left out by the room above two rows, exactly as
without notes. Then gives way, in this order:

1. the text's size: the next smaller of the three. On a console's letters (reckoned, not seen) the 0.5.1 page, four
   points of one line, uses the smallest already without the row, so nothing changes there;
2. a gap of 4 pixels before the third paragraph when that is empty, as it is with points. Four points of one line
   then end 1 pixel above three rows of full height;
3. the rows' height: when a point of two lines needs still more, the three rows stand 14 pixels apart instead of 18.

The Menu's page "Update to ..." does not show the longer list.

## When the page comes

Before the first picture of the game, if the answer is there by then: once for each version. On a console it came 1, 53 and
57 ms too late for that in three starts. So a late answer still shows its page at the same start, in a pause like the
Menu's, as long as nothing is being played: in the black before the logo, at the logo, at the title and in its menus. A
boot movie or a title demo is not interrupted; the page waits for the title. Once a story or a warp has begun, the line
"Version 0.5.2 is out: see the Menu" comes instead, and the page at the next start. An answer kept from an earlier start
(update.txt) leaves this start's own time until the title, because only that one brings Update now and the points.

Nothing ever waits for the answer, and a start without a page has no pause. The rule is `upd_place` (`update_core.c`) and
`update_late_due` (`update.c`); `update_late=0` in `config.txt` leaves the page to the start alone, as before. The log says
`update: frame N the page that was not ready at the start`. Checks: `tests/run.sh update_late update_check`.

## When no answer comes

The check is one try (is the console online, the network's start, the request, the network's end) and, if the network
ended that one before any server had answered, a second after a pause of two seconds, all inside the 30 seconds the check
has (`upd_check_again`, `upd_check_limits`). The first try gives its connection 5 seconds, the second 10. curl counts the
lookup of the name into them: on a New 3DS XL a lookup of more than 5 seconds that did find the address ended a check, and
the next start's came through at once. The note "Could not check for updates" comes only after the last try, and Check
now's page says "Checking..." until then. The log has a line for each:

    update: try 1 from 0 ms: no answer after 6330 ms; source 1 asked at 1290 ms: name 5040, connected - (0 waits of 20 ms, the socket ended 0), handshake -, first byte -, end 5040 ms; http 0, curl 28, phase dns
    update: try 2 from 8330 ms: answered after 1460 ms; source 1 asked at 8370 ms: name 10, connected 1010 (curl's own waits), handshake 1270, first byte 1420, end 1420 ms; http 200, curl 0

The times after `asked at` count from the request. A first try that comes through says, for example, `connected 50 (2
waits of 20 ms, the socket ended 0)`: while a connection comes about the worker asks every 20 ms at the latest whether it
stands (`net_perform`; `update_wait` in `config.txt`). The second try leaves the waiting to curl, as 0.5.0 did, so that no
console depends on the short waits, and so does the download after a check that needed its second try.

In the one console log that showed it, connections stood exactly 1000 ms after the name was found, which is the longest
curl waits by itself: the console's socket service seems not to report a finished connection. `the socket ended 0` in a
console's log says so; a 1 or more there says that it does report them, and that the second had another cause. In the
emulator, whose sockets do report it, a test build with a `poll` that keeps it back showed the same second with curl's own
waits (connected 1037 ms) and none with the short ones (36 ms).
Checks: `tests/run.sh update_again update_check`.

## At a release

The points and notes are given to `set` with the version, one `--point` or `--note` each:

    python -I tools/packaging/update_manifest.py set sarecomp3ds 0.5.2 --cia <dir>/sarecomp3ds.cia --tag v0.5.2 \
        --point "First change" --point "Second change" --note "The first change, told in full" --note "..."

`set` replaces the game's earlier points and notes and keeps the other line's. The notice's second line, `sarecomp3ds-3d`,
belongs to the retired separate 3D game (0.2.0-3d, which reads no notice): it stays at 0.2.0 for good, and `set` and
`withdraw` refuse it outside `--test`. `withdraw` removes the game's points and notes. `show` (or `print`) and `served`
print each game's points and notes and the file's size.

## Testing

- `tests/run.sh update_check`: the rules above, with hostile notices; copies of the parser with a note rule changed fail.
- `tests/run.sh update_page`: the page and its list, `warpmenu.c`'s own code on the PC with a player's keys and letters
  of 0.8 to 1.2 times the font's width: the same points with and without the row, nothing over the rows, every word of
  every note once, a scroll bar that fits every length of list, nothing chosen by a stuck key.
- `update_manifest.py test-fixtures` signs `tests/update/fixture-points.txt` with the test key (seq 13, version
  0.3.3, three points for `sarecomp3ds` and two for the `sarecomp3ds-3d` line, which the game must ignore) and
  `tests/update/fixture-notes.txt` (seq 14, version 0.3.4, four points and twelve notes).
- `tools/test/update_server.py --mode points` or `--mode notes` serves them to a test build, which needs
  `update_test_version=0.3.0` in its `config.txt` (the fixtures' versions are below the game's own).
