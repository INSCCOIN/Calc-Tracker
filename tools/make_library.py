#!/usr/bin/env python3
"""Build the Calc-Tracker sample library into sdcard/CT/ (copy that folder
onto the SD card). Everything is rendered by the Calc-Tracker engine itself
(build-host/ctrender), so the sounds match what the PicoCalc plays.

  sdcard/CT/samples/drums/<kit>/<pad>.wav   every pad of the five kits
  sdcard/CT/samples/synth/<preset>_<note>.wav   synth one-shots
  sdcard/CT/samples/stabs/*.wav            chord stabs and pad chords
  sdcard/CT/samples/fx/*.wav               risers, impacts, lasers ...
  sdcard/CT/loops/<style>_<bpm>.wav        drum and melodic loops (2 bars)

All files are mono, 16-bit, 22050 Hz, trimmed and normalised to -1 dBFS
(loops are cut to exactly two bars so they loop and slice cleanly).
usage: tools/make_library.py [OUTDIR]"""
import os, shutil, subprocess, sys, tempfile, wave
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "sdcard")
EXE = os.path.join(ROOT, "build-host", "ctrender")
RATE = 22050
TMP = tempfile.mkdtemp(prefix="ctlib-")
ENV = dict(os.environ, CALCIDE_ROOT=TMP)
count = 0


def run(*args):
    r = subprocess.run([EXE] + [str(a) for a in args], env=ENV, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("ctrender %s failed: %s" % (" ".join(map(str, args)), r.stderr))
    return r.stdout


def load(name):
    w = wave.open(os.path.join(TMP, name.lstrip("/")))
    d = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(np.float64)
    return d.reshape(-1, w.getnchannels()).mean(axis=1)


def save(path, x, trim=True, norm=True):
    global count
    if trim:
        nz = np.where(np.abs(x) > 40)[0]
        end = min(len(x), (nz[-1] + RATE // 100) if len(nz) else len(x))
        x = x[:end].copy()
        f = min(len(x), RATE // 200)
        if f:
            x[-f:] *= np.linspace(1, 0, f)
    if norm and np.abs(x).max() > 0:
        x = x * (0.891 * 32767 / np.abs(x).max())
    full = os.path.join(OUT, "CT", path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    w = wave.open(full, "wb")
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes(np.clip(np.round(x), -32768, 32767).astype("<i2").tobytes())
    w.close()
    count += 1


HEAD = 'song "lib" { bpm = %d; comp = 127, 1; clip = 0; delay = 3, 0, 0; volume = 120; groove = %s; swing = %d; }\n'


def render_song(text, pat=0, rate=RATE):
    p = os.path.join(TMP, "x.song")
    open(p, "w").write(text)
    run(p, "/x.wav", rate, 16, pat)
    return load("/x.wav")


# --- drums: every pad of every built-in kit (offline renderer, with room) ---
run("--install")                      # acoustic samples, so loops can use them
KITS = ["808", "909", "lofi", "chiptune", "acoustic"]
for kit in KITS:
    for pad in range(1, 17):
        name = run("--pad", kit, pad, RATE, "/pad.wav").strip().lower()
        save("samples/drums/%s/%02d-%s.wav" % (kit, pad, name), load("/pad.wav"))

# --- synth one-shots ---
SYNTH = {
    "bass": ["C-1", "C-2"], "acid": ["C-2", "C-3"], "fmbass": ["C-1", "C-2"], "subbass": ["C-1", "C-2"],
    "lead": ["C-4", "C-5"], "pluck": ["C-4", "C-5"], "fmbell": ["C-5", "C-6"], "pwm": ["C-3", "C-4"],
    "pad": ["C-3", "C-4"], "power": ["C-2", "C-3"], "chiparp": ["C-4"], "noise": ["C-6"],
}
for preset, notes in SYNTH.items():
    for n in notes:
        ln = 16 if preset in ("pad", "chiparp", "pwm") else 6
        txt = (HEAD % (120, "straight", 0)) + ('inst 2 %s "x" { send = 0; }\ntrack 1 { inst = 2; vol = 120; }\n'
               'pattern 0 { length = 32; 0: 1 %s l%d; }\n' % (preset, n, ln))
        save("samples/synth/%s_%s.wav" % (preset, n.replace("-", "").replace("#", "s").lower()), render_song(txt))

# --- chord stabs and pad chords ---
for chord in ["major", "minor", "maj7", "min7", "sus4", "power"]:
    txt = (HEAD % (120, "straight", 0)) + ('inst 2 pluck "s" { wave = saw; chord = %s; unison = 2, 12; cutoff = 70; fenv = 35, 0, 35; send = 0; }\n'
           'track 1 { inst = 2; vol = 120; }\npattern 0 { length = 16; 0: 1 C-4 l2; }\n' % chord)
    save("samples/stabs/stab_c_%s.wav" % chord, render_song(txt))
    txt = (HEAD % (120, "straight", 0)) + ('inst 2 pad "p" { chord = %s; send = 0; }\n'
           'track 1 { inst = 2; vol = 120; }\npattern 0 { length = 32; 0: 1 C-3 l24; }\n' % chord)
    save("samples/stabs/pad_c_%s.wav" % chord, render_song(txt))

# --- effects ---
FX = {
    "riser": 'inst 2 noise "r" { filter = bp, 20, 70; adsr = 90, 127, 127, 10; vol = 120; }\ntrack 1 { inst = 2; vol = 120; }\n'
             'pattern 0 { length = 32; 0: 1 C-7 l32; for (i = 0; i < 32; i++) fx(i, 1, C, 20 + i * 3); }\n',
    "downlifter": 'inst 2 noise "d" { filter = bp, 110, 70; adsr = 0, 127, 127, 40; vol = 120; }\ntrack 1 { inst = 2; vol = 120; }\n'
                  'pattern 0 { length = 32; 0: 1 C-7 l24; for (i = 0; i < 24; i++) fx(i, 1, C, 110 - i * 4); }\n',
    "impact": 'kit "909";\ntrack 1 { inst = 1; vol = 127; }\ntrack 2 { inst = 1; vol = 110; }\n'
              'inst 3 subbass "s" { adsr = 0, 70, 0, 50; glide = 0; }\ntrack 3 { inst = 3; vol = 120; }\n'
              'pattern 0 { length = 16; 0: 1 KCK; 0: 2 CRS; 0: 3 C-1 l6; }\n',
    "laser": 'kit "808";\ntrack 1 { inst = 1; vol = 127; }\npattern 0 { length = 16; 0: 1 ZAP; }\n',
    "sweep_up": 'inst 2 acid "a" { glide = 120; res = 115; }\ntrack 1 { inst = 2; vol = 120; }\n'
                'pattern 0 { length = 32; 0: 1 C-2; 1: 1 C-6 G7F l16; }\n',
    "zap_down": 'inst 2 lead "z" { glide = 110; }\ntrack 1 { inst = 2; vol = 120; }\npattern 0 { length = 16; 0: 1 C-7; 1: 1 C-2 G70 l8; }\n',
    "coin": 'inst 2 lead "c" { pw = 32; adsr = 0, 40, 0, 10; }\ntrack 1 { inst = 2; vol = 120; }\n'
            'pattern 0 { length = 16; 0: 1 B-5 l1; 1: 1 E-6 l3; }\n',
    "vinyl_crackle": 'kit "lofi";\ntrack 1 { inst = 1; vol = 127; }\npattern 0 { length = 32; for (i = 0; i < 32; i++) note(i, 1, VIN, 0, 40 + (i % 3) * 20, 0, 70); }\n',
}
for name, body in FX.items():
    x = render_song((HEAD % (120, "straight", 0)) + body)
    if name == "vinyl_crackle":
        save("samples/fx/%s.wav" % name, x * (0.25 * 32767 / max(1, np.abs(x).max())), norm=False)   # a quiet bed
    else:
        save("samples/fx/%s.wav" % name, x)

# --- loops: two bars each, cut to the exact length ---
LOOPS = {
    "boombap_90": (90, "swing", 30, 'kit file "/CT/kits/boombap.kit";\n'
        'track 1 { inst = 1; vol = 125; }\ntrack 2 { inst = 1; vol = 110; }\ntrack 3 { inst = 1; vol = 85; }\n'
        'pattern 0 { length = 32; 0: 1 KCK; 7: 1 KCK v90; 10: 1 KCK; 16: 1 KCK; 23: 1 KCK v80; 26: 1 KCK v110;\n'
        ' for (i = 4; i < 32; i += 8) note(i, 2, SNR, 0, 115);\n'
        ' for (i = 0; i < 32; i += 2) note(i, 3, CHH, 0, 60 + (i % 4 == 0) * 30); 30: 3 OHH; }\n'),
    "house_124": (124, "straight", 0, 'kit "909";\n'
        'track 1 { inst = 1; vol = 125; }\ntrack 2 { inst = 1; vol = 100; }\ntrack 3 { inst = 1; vol = 85; }\ntrack 4 { inst = 1; vol = 70; }\n'
        'pattern 0 { length = 32; for (i = 0; i < 32; i += 4) { note(i, 1, KCK, 0, 125); note(i + 2, 3, OHH, 0, 90); }\n'
        ' for (i = 4; i < 32; i += 8) note(i, 2, CLP, 0, 110);\n'
        ' for (i = 0; i < 32; i++) note(i, 4, SHK, 0, 50 + (i % 2) * 30); }\n'),
    "techno_130": (130, "straight", 0, 'kit "909";\n'
        'track 1 { inst = 1; vol = 127; }\ntrack 2 { inst = 1; vol = 90; }\ntrack 3 { inst = 1; vol = 85; }\ntrack 4 { inst = 1; vol = 80; }\n'
        'pattern 0 { length = 32; for (i = 0; i < 32; i += 4) note(i, 1, KCK, 0, 127);\n'
        ' for (i = 0; i < 32; i++) note(i, 3, CHH, 0, 50 + (i % 4 == 2) * 50);\n'
        ' euclid(4, 5, 16, 2, RIM, 0, 90); 12: 2 CLP; 28: 2 CLP; 14: 2 RID; 30: 2 RID; }\n'),
    "trap_140": (140, "straight", 0, 'kit "trap" { base = "808"; pad 1 = kick { name = "808"; tune = -7; decay = 127; tone = 25; level = 127; } pad 2 = snare { name = "SNR"; tune = 3; tone = 70; level = 58; } pad 3 = clap { name = "CLP"; level = 85; } }\n'
        'track 1 { inst = 1; vol = 110; }\ntrack 2 { inst = 1; vol = 110; }\ntrack 3 { inst = 1; vol = 85; }\n'
        'pattern 0 { length = 32; 0: 1 808; 11: 1 808 v100; 20: 1 808; 27: 1 808 v90; 8: 2 SNR; 24: 2 CLP;\n'
        ' for (i = 0; i < 32; i += 2) note(i, 3, CHH, 0, 70 + (i % 4 == 0) * 25);\n'
        ' 6: 3 CHH R03; 14: 3 CHH R04; 30: 3 CHH R06; }\n'),
    "breakbeat_172": (172, "straight", 0, 'kit "acoustic";\n'
        'track 1 { inst = 1; vol = 125; }\ntrack 2 { inst = 1; vol = 115; }\ntrack 3 { inst = 1; vol = 80; }\ntrack 4 { inst = 1; vol = 65; }\n'
        'pattern 0 { length = 32; 0: 1 KCK; 10: 1 KCK; 16: 1 KCK; 26: 1 KCK v110; 8: 2 SNR; 24: 2 SNR;\n'
        ' 7: 4 SNR v45; 14: 4 SNR v50; 21: 4 SNR v40; 30: 4 SNR v55;\n'
        ' for (i = 0; i < 32; i += 2) note(i, 3, CHH, 0, 65 + (i % 4 == 2) * 30); }\n'),
    "lofi_84": (84, "swing", 46, 'kit "lofi";\n'
        'track 1 { inst = 1; vol = 120; }\ntrack 2 { inst = 1; vol = 105; }\ntrack 3 { inst = 1; vol = 80; }\ntrack 4 { inst = 1; vol = 55; }\n'
        'pattern 0 { length = 32; 0: 1 KCK; 6: 1 KCK v90; 10: 1 KCK v110; 16: 1 KCK; 22: 1 KCK v90; 26: 1 KCK v100;\n'
        ' for (i = 4; i < 32; i += 8) note(i, 2, SNR, 0, 105);\n'
        ' for (i = 0; i < 32; i += 2) note(i, 3, CHH, 0, 55 + (i % 4 == 0) * 25);\n'
        ' 0: 4 VIN; 16: 4 VIN; }\n'),
    "chip_150": (150, "straight", 0, 'kit "chiptune";\n'
        'track 1 { inst = 1; vol = 115; }\ntrack 2 { inst = 1; vol = 100; }\ntrack 3 { inst = 1; vol = 75; }\n'
        'pattern 0 { length = 32; for (i = 0; i < 32; i += 8) { note(i, 1, KCK, 0, 120); note(i + 4, 2, SNR, 0, 110); }\n'
        ' 20: 1 KCK v100; for (i = 0; i < 32; i += 2) note(i, 3, CHH, 0, 60 + (i % 4 == 0) * 30); 31: 2 SNR v80; }\n'),
    "funk_105": (105, "shuffle", 0, 'kit "acoustic";\n'
        'track 1 { inst = 1; vol = 125; }\ntrack 2 { inst = 1; vol = 115; }\ntrack 3 { inst = 1; vol = 80; }\ntrack 4 { inst = 1; vol = 60; }\n'
        'pattern 0 { length = 32; 0: 1 KCK; 3: 1 KCK v90; 10: 1 KCK; 16: 1 KCK; 19: 1 KCK v90; 22: 1 KCK v100; 26: 1 KCK;\n'
        ' 4: 2 SNR; 12: 2 SNR; 20: 2 SNR; 28: 2 SNR; 15: 4 SNR v45; 25: 4 SNR v40; 31: 4 SNR v50;\n'
        ' for (i = 0; i < 32; i++) note(i, 3, CHH, 0, 45 + (i % 2 == 0) * 40); 14: 3 OHH; }\n'),
    "dembow_95": (95, "straight", 0, 'kit "808";\n'
        'track 1 { inst = 1; vol = 125; }\ntrack 2 { inst = 1; vol = 110; }\ntrack 3 { inst = 1; vol = 80; }\n'
        'pattern 0 { length = 32; for (i = 0; i < 32; i += 4) note(i, 1, KCK, 0, 125);\n'
        ' for (i = 0; i < 32; i += 8) { note(i + 3, 2, RIM, 0, 115); note(i + 6, 2, RIM, 0, 115); }\n'
        ' for (i = 0; i < 32; i += 2) note(i, 3, SHK, 0, 70); }\n'),
    "acid_line_128": (128, "straight", 0, 'inst 2 acid "a" { cutoff = 24; res = 112; fenv = 58, 0, 35; glide = 25; drive = 40; }\n'
        'track 1 { inst = 2; vol = 120; }\n'
        'pattern 0 { length = 32; 0: 1 A-2 v120; 2: 1 A-3; 3: 1 A-2; 4: 1 C-3 G30; 6: 1 A-2; 7: 1 E-3 l2; 10: 1 G-2 v120;\n'
        ' 12: 1 C-3; 13: 1 D-3 G28; 14: 1 E-3 v120; 16: 1 A-2 v120; 18: 1 A-3; 20: 1 C-3; 22: 1 D-3 G30; 24: 1 E-3;\n'
        ' 26: 1 G-3; 28: 1 A-3 G40; 30: 1 E-3; }\n'),
    "reese_172": (172, "straight", 0, 'inst 2 bass "r" { wave = saw; unison = 3, 24; sub = 95; cutoff = 30; res = 30; lfo = cutoff, 9, 22; drive = 30; }\n'
        'track 1 { inst = 2; vol = 120; }\n'
        'pattern 0 { length = 32; 0: 1 F-1 l6; 8: 1 F-1 l2; 12: 1 G#1 l4; 16: 1 D#1 l8; 26: 1 C-1 l6; }\n'),
    "chip_arp_150": (150, "straight", 0, 'inst 2 chiparp "a" { chord = major; arp = up, 4, 50, 1; }\ninst 3 chiparp "b" { chord = minor; arp = up, 4, 50, 1; }\n'
        'track 1 { inst = 2; vol = 120; }\n'
        'pattern 0 { length = 32; 0: 1 C-4 l8; 8: 1 F-4 l8; 16: 1 A-3 03 l8; 24: 1 G-3 l8; }\n'),
    "lofi_keys_84": (84, "swing", 46, 'inst 2 pad "k" { wave = tri; chord = maj7; adsr = 2, 75, 60, 55; cutoff = 55; unison = 2, 10; crush = 10; }\n'
        'inst 3 pad "m" { wave = tri; chord = min7; adsr = 2, 75, 60, 55; cutoff = 55; unison = 2, 10; crush = 10; }\n'
        'track 1 { inst = 2; vol = 120; }\n'
        'pattern 0 { length = 32; 0: 1 F-3 l7; 8: 1 E-3 03 l7; 16: 1 D-3 03 l7; 24: 1 C-3 l7; }\n'),
}
os.makedirs(os.path.join(TMP, "CT", "kits"), exist_ok=True)
shutil.copy(os.path.join(ROOT, "kits", "boombap.kit"), os.path.join(TMP, "CT", "kits", "boombap.kit"))
for name, (bpm, groove, swing, body) in LOOPS.items():
    x = render_song((HEAD % (bpm, groove, swing)) + body)
    n = int(round(32 * 60.0 / bpm / 4 * RATE))
    x = x[:n] if len(x) >= n else np.pad(x, (0, n - len(x)))
    save("loops/%s.wav" % name, x, trim=False)

shutil.rmtree(TMP, ignore_errors=True)
print("%d samples in %s" % (count, os.path.join(OUT, "CT")))
