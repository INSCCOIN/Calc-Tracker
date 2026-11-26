#!/usr/bin/env python3
"""Screenshot the host build: run it with scripted keys, convert the
framebuffer to a PNG (2x).

  tools/shot.py OUT.png "keys" [--root DIR]

Key names in {}: {F1}..{F10} {UP} {DOWN} {LEFT} {RIGHT} {ENTER} {ESC}
{TAB} {BS} {DEL} {PGUP} {PGDN} {HOME} {END} {SUP} {SDOWN} {SLEFT} {SRIGHT}
{C-x} (Ctrl+letter) {WAIT} (a pause)."""
import os, re, subprocess, sys, tempfile, time
from PIL import Image

KEYS = {"F1": "\x1bOP", "F2": "\x1bOQ", "F3": "\x1bOR", "F4": "\x1bOS", "F5": "\x1b[15~",
        "F6": "\x1b[17~", "F7": "\x1b[18~", "F8": "\x1b[19~", "F9": "\x1b[20~", "F10": "\x1b[21~",
        "UP": "\x1b[A", "DOWN": "\x1b[B", "RIGHT": "\x1b[C", "LEFT": "\x1b[D", "ENTER": "\r",
        "ESC": "\x1b\x1b", "TAB": "\t", "BS": "\x7f", "DEL": "\x1b[3~", "PGUP": "\x1b[5~", "PGDN": "\x1b[6~",
        "HOME": "\x1b[H", "END": "\x1b[F", "SUP": "\x1b[1;2A", "SDOWN": "\x1b[1;2B", "SRIGHT": "\x1b[1;2C",
        "SLEFT": "\x1b[1;2D"}

def encode(s):
    out = []
    for tok in re.split(r"(\{[^}]+\})", s):
        if tok.startswith("{") and tok.endswith("}"):
            k = tok[1:-1]
            if k.startswith("C-"): out.append(chr(ord(k[2].lower()) - 96))
            elif k == "WAIT": out.append(None)
            else: out.append(KEYS[k])
        else: out.append(tok)
    return out

def main():
    out, keys = sys.argv[1], sys.argv[2]
    root = sys.argv[sys.argv.index("--root") + 1] if "--root" in sys.argv else tempfile.mkdtemp()
    fb = out + ".raw"
    env = dict(os.environ, CALCIDE_BATCH="1", CALCIDE_ROOT=root, CALCIDE_FB=fb)
    exe = os.path.join(os.path.dirname(__file__), "..", "build-host", "calctracker")
    p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, env=env)
    for part in encode(keys):
        if part is None: time.sleep(0.6); continue
        p.stdin.write(part.encode("latin-1")); p.stdin.flush(); time.sleep(0.03)
    time.sleep(0.4)
    p.stdin.close()
    p.wait(timeout=20)
    raw = open(fb, "rb").read()
    img = Image.new("RGB", (320, 320))
    px = img.load()
    for y in range(320):
        for x in range(320):
            v = raw[(y * 320 + x) * 2] | (raw[(y * 320 + x) * 2 + 1] << 8)
            px[x, y] = (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
    img.resize((640, 640), Image.NEAREST).save(out)
    os.remove(fb)

main()
