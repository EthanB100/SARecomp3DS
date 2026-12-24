# What is new: the update notice's bullet points

When a newer version is out, the page "A new version is out" lists a few points that say what changed. They come
from the signed notice (`manifest-v1.txt` on the `update-manifest` branch), inside the signature, so the game shows
only text the project signed. The grammar is in `source/platform/3ds/update_core.h`; the parser is
`update_core.c` (`take_point`); the checks are in `tests/update_check.c` (part 3b).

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
    game sarecomp3ds 0.5.1 <size> <sha256> v0.5.1/sarecomp3ds.cia
    point sarecomp3ds Faster update download
    point sarecomp3ds Check now in Settings > Game
    end
    sig k1 <88 base64 characters>

## Bounds and what the game does with a bad line

- The whole file stays within 4,096 bytes, as before. A file over that is refused whole, points or not. Four points
  of 56 characters take 300 bytes.
- A point line that breaks a rule (too long, a space at either end, no text, another name, a fifth point) is
  ignored. It never makes the notice unreadable: a point is text to show, and a mistake in one must not hide a new
  version from every console.
- The file's byte rule still applies first: a control character, a tab, a CR or a byte above 0x7E anywhere refuses
  the whole file. The parser checks the point's bytes again on its own (the host test calls it directly).
- Line kinds the game does not know are ignored, as since the first version that checks (0.5.0). The host test
  pins this with lines a later format might add (`note`, `whatsnew`, `link`, `image`, `game-v2`, `min`), so that a
  later addition never makes 0.5.0 refuse a notice, as long as it keeps to the file's byte rule and its 4,096 bytes
  (0.5.0 refuses a file that breaks either). The `point` line's meaning is fixed by 0.5.0: a later variant of it
  (for example a language tag after the name) would be shown to 0.5.0 as part of the text. A second `seq` line, or a
  second `game` line for one name, is still refused, points or not.
- A notice without point lines is read exactly as before.

`tools/packaging/update_manifest.py` is strict where the game is lenient: `set` refuses a point the game would not
show.

## On the page

The points of this start's answer are listed under the first paragraph ("Sonic Adventure 0.5.1 is out. You have
0.5.0."), one per line, each after a bullet (the system font's U+2022, or "-" without it). With points, the third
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
a release, serve a test manifest (`update_manifest.py test-install ... --point ...`, the test server's `install` mode).

## When the page comes

Before the first picture of the game, if the answer is there by then: once for each version. On a console it came 1, 53 and
57 ms too late for that in three starts. So a late answer still shows its page at the same start, in a pause like the
Menu's, as long as nothing is being played: in the black before the logo, at the logo, at the title and in its menus. A
boot movie or a title demo is not interrupted; the page waits for the title. Once a story or a warp has begun, the line
"Version 0.5.1 is out: see the Menu" comes instead, and the page at the next start. An answer kept from an earlier start
(update.txt) leaves this start's own time until the title, because only that one brings Update now and the points.

Nothing ever waits for the answer, and a start without a page has no pause. The rule is `upd_place` (`update_core.c`) and
`update_late_due` (`update.c`); `update_late=0` in `config.txt` leaves the page to the start alone, as before. The log says
`update: frame N the page that was not ready at the start`. Checks: `tests/run.sh update_late update_check`.

## At a release

The points are given to `set` with the version, one `--point` per line:

    python -I tools/packaging/update_manifest.py set sarecomp3ds 0.5.1 --cia <dir>/sarecomp3ds.cia --tag v0.5.1 \
        --point "First change" --point "Second change"

`set` replaces the game's earlier points and keeps the other line's. The notice's second line, `sarecomp3ds-3d`,
belongs to the retired separate 3D game (0.2.0-3d, which reads no notice): it stays at 0.2.0 for good, and `set` and
`withdraw` refuse it outside `--test`. `withdraw` removes the game's points. `show`
(or `print`) and `served` print each game's points as the game reads them.

## Testing

- `tests/run.sh update_check`: the rules above, with hostile notices.
- `update_manifest.py test-fixtures` signs `tests/update/fixture-points.txt` with the test key (seq 13, version
  0.3.3, three points for `sarecomp3ds` and two for the `sarecomp3ds-3d` line, which the game must ignore).
- `tools/test/update_server.py --mode points` serves it to a test build, which needs `update_test_version=0.3.0` in its
  `config.txt` (the fixture's version is below the game's own).
