# update-manifest

This branch holds one file, `manifest-v1.txt`. Sonic Adventure 3DS reads it when it starts, to learn whether a newer
version is out. The file names the newest version of each game with the size and SHA-256 of its release file, and it
is signed: the game believes it only if the signature fits one of the two keys built into the game. The game sends
nothing; it only reads this file.

The source code is on the branch `main`. How this file is made and checked: `CONTRIBUTING.md` there, "Releases".

Do not edit `manifest-v1.txt` by hand: with one byte changed, every copy of the game ignores it.
