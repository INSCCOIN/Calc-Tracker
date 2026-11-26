# The `.song` language

A `.song` file is plain text in a small C-like language, made only for sound. The tracker reads and writes the same files:

- **Text to tracker**: `edit mysong.song`, then F5 loads it into the tracker and plays it. F9 only checks it. Or open it in the tracker with Ctrl+O.
- **Tracker to text**: Ctrl+S saves the song as `.song` text in `/CT/WIP`. Ctrl+T opens that text in the editor and loads it back into the tracker when you quit.

Saving always writes the plain form: loops and generators (`for`, `note()`, `euclid()`, `fill()`) are written out as the rows they made.

Comments are `// ...` and `/* ... */`. Whitespace doesn't matter, and statements end with `;`.

## Blocks

### `song`

```c
song "Title" {
    bpm = 120;              // 20-400
    swing = 18;             // 0-100 (50 = triplet feel)
    groove = swing;         // straight swing shuffle dotted triplet human push lazy
    scale = 4;              // steps per beat: 4 = 1/16, 3 = 1/8 triplets, 2, 6, 8
    transpose = 0;          // whole-song transpose
    volume = 112;           // master 0-127
    delay = 3, 55, 40;      // time in steps (1-16), feedback, mix
    comp = 96, 3;           // threshold (127 = off), ratio
    clip = 10;              // soft clipper drive
    crush = 0;              // master bitcrush (bits, 0 = off)
    downsample = 0;         // master sample-rate reduction
}
```

### `kit`

```c
kit "808";                                  // built-in: 808 909 lofi chiptune acoustic
kit file "/CT/kits/boombap.kit";            // a kit file
kit "mine" {                                // or a kit written out here
    base = "909";                           // start from a built-in kit
    pad 1 = kick { name = "KCK"; tune = -2; decay = 70; tone = 40; level = 120; }
    pad 4 = chat { choke = 1; crush = 8; }
    pad 9 = kick { sample = "/CT/samples/mykick.wav"; }   // a sample pad
}
```

**Drum models:** `kick snare clap chat ohat tom rim cowbell crash ride shaker zap blip noise conga clave`

**Pad settings:**

| Setting | Range |
|---|---|
| `name` | 3 letters |
| `tune` | -24..24 semitones |
| `decay`, `tone`, `level` | 0..127 (64 = normal for decay and tone) |
| `pan` | -64..63 |
| `choke` | 0..4: pads in the same group cut each other off |
| `crush` | 0..15 bits |
| `wave` | `sine`, `tri` or `square` |
| `room` | 0..127: used when a pad is rendered to a sample |
| `sample` | path to a WAV; `file.wav#3/8` is slice 3 of 8 |

A `.kit` file holds one `kit "name" { ... }` block.

### `inst`

Instruments are numbered 1-32. By default, 1 is the drum kit, 2 bass, 3 lead, 4 pad, 5 acid, 6 fmbass, 7 chiparp, 8 pwm, 9 noise, 10 pluck, 11 subbass, 12 fmbell, 13 power and 14-16 sample.

```c
inst 2 bass "Bass" {            // optional preset name, then a display name
    type = synth;               // synth | kit | sample
    wave = saw;                 // pulse saw tri sine noise fm
    pw = 64; pwm = 16, 0;       // pulse width; PWM rate, depth
    filter = lp, 34, 55;        // lp|hp|bp|off, cutoff, resonance
    fenv = 42, 0, 40;           // filter envelope amount (-64..63), attack, decay
    drive = 10;
    adsr = 0, 50, 80, 15;       // amp attack, decay, sustain, release
    lfo = cutoff, 20, 0;        // target (cutoff pitch pw amp), rate, depth
    fm = 2, 70, 50;             // modulator ratio in halves (2 = 1:1), index, decay
    sub = 80;                   // sub-oscillator, one octave down
    unison = 2, 16;             // voices (1-4), detune in cents
    glide = 20;                 // portamento
    chord = minor;              // off major minor power sus4 maj7 min7 octave
    arp = up, 4, 55, 2;         // off up down updown random played; notes per step, gate %, octaves
    vol = 110; pan = 0; transpose = 0; fine = 0;
    crush = 0; downsample = 0; send = 0;
    sample = "/CT/samples/bounce00.wav"; root = 60; loop = 0;   // sample instruments
}
```

**Presets:** `lead bass acid fmbass pad pluck chiparp subbass noise pwm kit sample fmbell power`

### `track`

```c
track 1 "Kick" { inst = 1; vol = 120; pan = 0; send = 0; mute = 0; solo = 0; crush = 0; downsample = 0; }
```

### `pattern`

Rows count from 0 and tracks from 1 to 8.

```c
pattern 0 {
    length = 16;                    // 1-64 (rows past it grow the pattern)

    // ROW: TRACK NOTE [INST] [vVEL] [pPROB] [lLEN] [FX];
    0: 4 A-1 02 v110 l2;
    3: 4 A-1 v90 p50;               // 50 % probability
    6: 4 C#2 C40;                   // effect: cutoff 0x40
    8: 4 OFF;
    15: 5 --- T78;                  // no note, just an effect (tempo 0x78 = 120)
    4: 2 SNR;                       // drum tracks: pad names, or pad1..pad16

    // loops, arithmetic and the sound functions
    for (i = 0; i < 16; i += 4) note(i, 1, KCK, 0, 120);
    for (i = 0; i < 16; i++) note(i, 3, CHH, 0, 60 + (i % 4 == 0) * 40);
    euclid(3, 7, 16, 0, CHH, 0, 75);    // track, hits, steps, rotate, note [, inst, vel]
    fill(2, 12, SNR);                   // track, from row, note [, style 0-2, inst]
    fx(8, 4, C, 0x60);                  // row, track, effect letter, value
}
```

**Notes** are written `C-4`, `C#4`, `Db4` or `C4`; `OFF` (or `===`) is a note off, `---` means no note, and a number is a MIDI note (`36 + i`). C-4 is MIDI 60, and A-4 is 440 Hz.

**Pads** are `pad1` to `pad16`, or the kit's pad names (`KCK`, `SNR`, `CHH` ...). Pad 1 is MIDI note 36.

**Effects** are a letter and two hex digits:

| Effect | Does |
|---|---|
| `B` | bitcrush |
| `C` | cutoff |
| `D` | note delay (x/16 of a step) |
| `G` | glide |
| `K` | cut |
| `P` | pan |
| `R` | retrigger |
| `S` | delay send |
| `T` | tempo |
| `V` | volume |
| `W` | pulse width |

**Expressions** use `+ - * / %` and brackets. Comparisons (`== != < > <= >=`) and `&&` `||` give 1 or 0 inside brackets. A `for` loop needs its own variable, a condition, and `++`, `+=` or `-=`.

### `chain`, `order`, `scene`

```c
chain 0 { 0, 0, 1 +5 x2, 2 -12 }   // patterns; +/- transpose; xN repeats
chain 1 { 3, 3 }
order { 0, 0, 1 }                   // the song: chains in order (it loops)
scene 1 { pattern = 2; mutes = 0x10; }   // performance scenes (mutes: bit 0 = track 1)
```

## Errors

Errors name the line, for example `line 12: track out of range (1-8)`. In the editor, F9 jumps to the line with the error.
