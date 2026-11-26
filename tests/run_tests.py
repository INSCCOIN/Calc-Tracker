#!/usr/bin/env python3
"""Host tests for Calc-Tracker: run with 'make test'.

Checks the .song language (round trips), the audio engine (pitch, chords,
arpeggiator, every drum pad of every kit, no clipping), the CLI (install,
kit files, render) and the tracker UI (note entry and save)."""
import os, shutil, subprocess, sys, tempfile, time, wave
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
B = os.path.join(ROOT, "build-host")
SD = tempfile.mkdtemp(prefix="ct-sd-")
ENV = dict(os.environ, CALCIDE_ROOT=SD, CALCIDE_BATCH="1")
fails = 0


def check(name, ok, detail=""):
    global fails
    print(("PASS " if ok else "FAIL ") + name + (("  " + detail) if detail else ""))
    if not ok:
        fails += 1


def ctrender(*args):
    r = subprocess.run([os.path.join(B, "ctrender")] + list(args), env=ENV, capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def wav(path):
    w = wave.open(os.path.join(SD, path.lstrip("/")))
    d = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).reshape(-1, w.getnchannels()).astype(float)
    return d, w.getframerate()


def peaks(x, sr, n):
    sp = np.abs(np.fft.rfft(x * np.hanning(len(x))))
    f = np.fft.rfftfreq(len(x), 1 / sr)
    out = []
    for i in np.argsort(sp)[::-1]:
        if f[i] > 20 and all(abs(f[i] - q) > 15 for q in out):
            out.append(f[i])
        if len(out) >= n:
            break
    return sorted(out)


def cli(script):
    p = subprocess.Popen([os.path.join(B, "calctracker")], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=ENV)
    for line in script:
        if isinstance(line, float):
            time.sleep(line)
            continue
        p.stdin.write(line.encode())
        p.stdin.flush()
        time.sleep(0.15)
    time.sleep(0.5)
    p.stdin.close()
    out = p.stdout.read().decode("latin-1")
    p.wait(timeout=30)
    return out


# --- the song language --------------------------------------------------
for s in sorted(os.listdir(os.path.join(ROOT, "songs"))):
    rc, out = ctrender("--roundtrip", os.path.join(ROOT, "songs", s))
    check("round trip " + s, rc == 0, out.strip().splitlines()[-1] if out.strip() else "")

bad = os.path.join(SD, "bad.song")
open(bad, "w").write('song "x" { bpm = 120; }\npattern 0 {\n  0: 9 C-4;\n}\n')
rc, out = ctrender("--roundtrip", bad)
check("errors name the line", rc != 0 and "line 3" in out and "track out of range" in out, out.strip())

# --- the engine -----------------------------------------------------------
t = os.path.join(SD, "tone.song")
open(t, "w").write('''song "t" { bpm = 120; comp = 127, 1; clip = 0; delay = 3, 0, 0; }
inst 3 "s" { wave = sine; filter = off; adsr = 0, 0, 127, 0; }
inst 4 "c" { wave = sine; filter = off; adsr = 0, 0, 127, 0; chord = major; unison = 1, 0; lfo = cutoff, 0, 0; }
inst 5 "a" { wave = sine; filter = off; adsr = 0, 0, 127, 0; chord = minor; arp = up, 2, 100, 1; }
track 1 { inst = 3; }
track 2 { inst = 4; }
track 3 { inst = 5; }
pattern 0 { length = 16; 0: 1 A-4 l16; }
pattern 1 { length = 16; 0: 2 C-4 l16; }
pattern 2 { length = 16; 0: 3 A-3 l16; }
''')
for p, rate in ((0, 16000), (0, 32000)):
    ctrender(t, "/p.wav", str(rate), "16", str(p))
    d, sr = wav("/p.wav")
    f = peaks(d[sr // 4: sr // 4 + sr, 0], sr, 1)[0]
    check("A-4 = 440 Hz at %d Hz" % rate, abs(f - 440) < 2, "%.1f Hz" % f)
ctrender(t, "/c.wav", "32000", "16", "1")
d, sr = wav("/c.wav")
f = peaks(d[sr // 4: sr // 4 + sr, 0], sr, 3)
check("major chord C E G", all(abs(a - b) < 3 for a, b in zip(f, (261.6, 329.6, 392.0))), str([round(x) for x in f]))
ctrender(t, "/a.wav", "32000", "16", "2")
d, sr = wav("/a.wav")
st = sr * 60 // 120 // 4
seq = []
for k in range(6):
    s = d[k * st // 2 + sr // 200: k * st // 2 + st // 2, 0]
    sp = np.abs(np.fft.rfft(s * np.hanning(len(s)), n=16384))
    seq.append(round(np.fft.rfftfreq(16384, 1 / sr)[np.argmax(sp)]))
check("arpeggiator walks A C E", [round(x / 10) for x in seq[:3]] == [22, 26, 33], str(seq))

for kit in ("808", "909", "lofi", "chiptune", "acoustic"):
    k = os.path.join(SD, "kit.song")
    open(k, "w").write('song "k" { bpm = 60; }\nkit "%s";\ntrack 1 { inst = 1; vol = 127; }\n'
                       'pattern 0 { length = 64; for (i = 0; i < 16; i++) note(i * 4, 1, 36 + i, 0, 127); }\n' % kit)
    ctrender(k, "/k.wav", "32000", "16", "0")
    d, sr = wav("/k.wav")
    levels = [np.abs(d[i * sr:(i + 1) * sr, 0]).max() for i in range(16)]
    check("kit %s: 16 pads sound" % kit, min(levels) > 1000 and max(levels) < 32767,
          "quietest %d%%" % (min(levels) * 100 // 32768))

rc, out = ctrender(os.path.join(ROOT, "songs", "demo.song"), "/demo.wav", "44100", "16")
d, sr = wav("/demo.wav")
check("demo renders at 44.1 kHz", rc == 0 and sr == 44100 and len(d) > sr * 15, "%.1f s" % (len(d) / sr))
check("demo is not clipped", (np.abs(d) >= 32767).sum() < 10)
rc, out = ctrender(os.path.join(ROOT, "songs", "demo.song"), "/demo32.wav", "44100", "32")
w = open(os.path.join(SD, "demo32.wav"), "rb").read(44)
check("32-bit float export", rc == 0 and w[20] == 3 and w[34] == 32)
rc, out = ctrender(os.path.join(ROOT, "songs", "demo.song"), "/demo8.wav", "22050", "8")
w = open(os.path.join(SD, "demo8.wav"), "rb").read(44)
check("8-bit export", rc == 0 and w[20] == 1 and w[34] == 8)

# --- the CLI --------------------------------------------------------------
out = cli(["install\n", 4.0, "ls /CT/samples/kits/acoustic\n", "kit load /CT/kits/boombap.kit\n", "samples\n",
           "render /CT/WIP/demo.song\n", 3.0, "ls /CT/songs\n", "set sample_rate 22050\n", "set color_bg #102030\n"])
check("install writes the WIP songs", "/CT/WIP/demo.song" in out)
check("install renders the acoustic kit", "kck.wav" in out)
check("kit files load", "kit boombap" in out)
check("render from the CLI", "done: /CT/songs/demo.wav" in out)
check("set writes the config", "sample_rate = 22050" in out)
conf = open(os.path.join(SD, "CT", "calctracker.conf")).read()
check("config keeps hex colours", "color_bg          = #102030" in conf)

# --- the tracker UI -------------------------------------------------------
os.environ["CT_SCREEN"] = "1"
ENV["CT_SCREEN"] = "1"
out = cli(["t\n", 0.5, "\x1b[C" * 12, " ", "ceg=", 0.3, "\x13", 0.5])
song = open(os.path.join(SD, "CT", "WIP", "demo.song")).read()
check("tracker: notes typed into track 5 are saved", "0: 5 C-4;" in song and "3: 5 OFF;" in song)

shutil.rmtree(SD, ignore_errors=True)
print("\n%s" % ("all tests passed" if not fails else "%d test(s) failed" % fails))
sys.exit(1 if fails else 0)
