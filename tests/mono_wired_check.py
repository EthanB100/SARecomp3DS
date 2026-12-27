"""mono_wired_check.py ROOT: the lines that carry the player's Sound Output from the game's Options to settings.txt and
back into the sound chip at the next start. Each part has a check of its own (mono, flash, settings); this one holds that
the program still calls them: in the right function and in the right order. With one of these lines gone the choice is
forgotten, or the Options page and the ears disagree, and nothing else fails. Every line is also taken out of the text
once, and turned into a comment once: the check has to notice."""
import re
import sys

MAIN = "source/platform/3ds/main.c"
SETTINGS = "source/platform/3ds/settings.c"
HW = "source/core/hw/dc_hw.c"
HLE = "source/core/hw/hle.c"

# file, the function (None: the whole file), the lines in the order in which they have to stand
RULES = [
    (MAIN, "sound_output_keep", ["now = dc_sound_output()", "settings_set(SK_SOUND_OUTPUT, now)", "settings_save(fr)"]),
    (MAIN, "main", ["g_rl.have_sound && g_rl.sound : g_cfg.sound_output", "dc_set_sound_output(mono);", "vmu_sd_frame(fr);",
                    "sound_output_keep(fr);", "sound_output_keep(g_hw_frame);"]),
    (SETTINGS, None, ['[SK_SOUND_OUTPUT] = {"sound_output"', "case SK_SOUND_OUTPUT: return c->sound_output;"]),
    (HW, "dc_set_sound_output", ["g_sound_out = mono != 0;", "aica_start_mono(dc_sound_output());"]),
    (HW, "dc_flash_settings_written", ["flash_settings_sound(g_flash)", "g_sound_out = s;"]),
    (HW, None, ["aica_load_driver(drv, drv_size)", "aica_start_mono(g_sound_out);"]),
    (HLE, None, ["flash[off + i] &= mem_read8(src + i);", "dc_flash_settings_written();"]),
]


def code(text):
    """The text without its comments, every run of white space one blank."""
    text = re.sub(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', lambda m: m[0] if m[0][0] == '"' else " ", text, flags=re.S)
    return re.sub(r"\s+", " ", text)


def body(text, name):
    """The body of the function NAME in a text without comments; None when it is not defined there."""
    for m in re.finditer(r"\b%s ?\([^;{}]*\) ?\{" % re.escape(name), text):
        depth = 0
        for i in range(m.end() - 1, len(text)):
            depth += (text[i] == "{") - (text[i] == "}")
            if depth == 0:
                return text[m.end():i]
    return None


def faults(files):
    bad = []
    for path, func, lines in RULES:
        text = code(files[path])
        if func:
            text = body(text, func)
            if text is None:
                bad.append("%s: %s is not there" % (path, func))
                continue
        at = 0
        for line in lines:
            i = text.find(line, at)
            if i < 0:
                bad.append("%s%s: missing or out of order: %s" % (path, ", " + func if func else "", line))
                break
            at = i + len(line)
    return bad


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else "."
    files = {p: open(root + "/" + p, encoding="utf-8").read() for p in {r[0] for r in RULES}}
    bad = faults(files)
    planted = missed = 0
    for path, func, lines in RULES:
        for line in lines:
            # the line as it stands in the file, its blanks being any white space
            seek = r"\s+".join(re.escape(w) for w in line.split(" "))
            spots = [m.span() for m in re.finditer(seek, files[path])]
            if not spots:
                continue  # reported above, or broken by a comment: nothing to plant
            for new in (lambda s: "", lambda s: "/* " + s + " */"):
                text = files[path]
                for a, b in reversed(spots):
                    text = text[:a] + new(text[a:b]) + text[b:]
                planted += 1
                if not faults(dict(files, **{path: text})):
                    missed += 1
                    print("  planted fault not found: %s without %s" % (path, line))
    for b in bad:
        print("  " + b)
    n = sum(len(r[2]) for r in RULES)
    print("mono_wired: %d lines in %d places, %d wrong; %d of %d planted faults found"
          % (n, len(RULES), len(bad), planted - missed, planted))
    return 1 if bad or missed or planted != 2 * n else 0


if __name__ == "__main__":
    sys.exit(main())
