# Calc-Tracker Alpha 1

**A 16-bit tracker and beat maker for the ClockworkPi PicoCalc** (Raspberry Pi Pico 2 / RP2350 or Pico / RP2040).

It boots into an ASCII tracker with a 16-step drum machine, a synth engine (filter, envelopes, LFO, PWM, 2-op FM, chords, arpeggiator, glide, unison, sub-oscillator), sample playback, a looper and resampling. Behind it there is a DOS-style command line with a file system and a text editor. Songs are plain text `.song` files in a small C-like language. You can type one in the editor, load it into the tracker, edit it there and save it back as text.

```
SONG: demo.song      T:120  O:4  PAT:00/04  BAR:1 >PAT  CPU 23%
BPM:120  Swing:18  Rec:*  Ch:1  Vol:7  swing  808      PATTERN
## 1Kick    2Snare   3Hats    4Bass
00|KCK .. F --- .. . CHH .. 8 A-1 .. .
01 --- .. . --- .. . --- .. .  |  .. .
02 --- .. . --- .. . CHH .. A --- .. .
03 --- .. . --- .. . --- .. . A-1 .. B
04|KCK .. F SNR .. D CHH .. 8  :  .. .
T1 C-2 i01 drums   v120 p100% l--                        len 16 st1
[Enter] Play  [F5] Play All  [i] Inst  [n] Step  [Ctrl+S] Save
```

## Downloads and flashing

| File | For |
|---|---|
| `dist/calc-tracker-alpha1-rp2350.uf2` | PicoCalc with a **Pico 2 / Pico 2 W** (RP2350) |
| `dist/calc-tracker-alpha1-rp2040.uf2` | PicoCalc with a **Pico / Pico W** (RP2040) |

Hold BOOTSEL while plugging the Pico in over USB (or type `bootsel` in an older Calc-* firmware), then drop the `.uf2` on the drive that appears. Insert a FAT32 or exFAT SD card.

## First boot

1. On first boot, Calc-Tracker writes `/CT/calctracker.conf` with every setting.
2. Type `install` at the prompt. This writes the eight demo songs to `/CT/WIP`, renders the acoustic and 808 kits to WAV in `/CT/samples/kits`, adds example kits to `/CT/kits` and a drum loop to `/CT/loops`.
3. Type `t` (or `tracker`) to open the tracker, and press **Enter** to play the pattern or **F5** to play the whole song. **F10** (or **Ctrl+Q**) goes back to the command line.

By default it starts straight in the tracker (`boot_tracker = 1`). Holding **Esc** at power-on gives safe mode, which skips the clock change and autoexec.

## Demo songs

`install` writes these to `/CT/WIP`. Open one with Ctrl+O in the tracker, or with `play /CT/WIP/NAME.song`.

| Song | Style | Shows off |
|---|---|---|
| `demo.song` | A minor groove, 120 BPM | every part of a song: drums, bass, lead, chords, acid, arp |
| `acid.song` | *Acid Factory*: acid house, 128 | 909 kit, 303-style glide and resonance, a filter sweep written as a `for` loop of `Cxx` effects |
| `house.song` | *Deep Hours*: deep house, 122 | swing, minor-seventh stabs, FM keys, shuffled shaker |
| `lofi.song` | *Rainy Tape*: lofi hip hop, 84 | lofi kit, heavy swing, maj7/min7 keys, master bitcrush and downsampling |
| `trap.song` | *Neon 808*: trap, 140 | a custom kit with a long tuned 808, hi-hat rolls with the `R` effect, a gliding sub |
| `dnb.song` | *Breakline*: drum & bass, 172 | acoustic (sample-based) kit, ghost notes with probability, a detuned reese bass |
| `chip.song` | *Pixel Quest*: chiptune, 150 | chiptune kit, pulse lead, arpeggiated chords, triangle bass |
| `euclid.song` | Euclidean rhythms, 104 | `euclid()` on every drum track, shuffle groove, FM bass, chain transposes |

## Sample library

The `sdcard/` folder in this repository holds a ready-made library of 135 WAVs, all rendered by the Calc-Tracker engine (mono, 16-bit, 22.05 kHz, trimmed and normalised). **Copy `sdcard/CT` onto the root of the SD card**; it merges with the `/CT` folder the firmware makes.

| Folder | What's there |
|---|---|
| `/CT/samples/drums/{808,909,lofi,chiptune,acoustic}/` | all 16 pads of every kit (80 hits) |
| `/CT/samples/synth/` | one-shots of every synth preset at two pitches (bass, acid, fmbass, subbass, lead, pluck, fmbell, pwm, pad, power, chiparp, noise) |
| `/CT/samples/stabs/` | C chord stabs and pad chords: major, minor, maj7, min7, sus4, power |
| `/CT/samples/fx/` | riser, downlifter, impact, laser, sweep up, zap down, coin, vinyl crackle |
| `/CT/loops/` | 2-bar loops cut to the exact length: boombap 90, house 124, techno 130, trap 140, breakbeat 172, lofi 84, chip 150, funk 105, dembow 95, plus acid, reese, chip-arp and lofi-keys loops |

To use them:
- **Loops:** in the sampler (F9), `o` imports a loop, `s` slices it across the pads, and `i` turns a sample into an instrument.
- **Library kit:** `kit load /CT/kits/library.kit` loads a kit built from the library samples.

`tools/make_library.py` rebuilds the library.

## The tracker

One row is one 1/16 step. An empty cell holds the note above it: rows where a note still sounds show `|` (for a set length) or `:` (held until the next note or `OFF`). Bar lines are yellow, and the playhead row is inverse (or a bright colour, `playhead = bright`). The view follows the playhead a page at a time.

### Views

| Key | View |
|---|---|
| F1 | Help (every key) |
| F2 | Pattern: the tracker grid |
| F3 | Drum machine: 16 pads on `1234 qwer asdf zxcv` |
| F4 / `i` | Instrument editor (`k` opens the kit editor on a drum instrument) |
| F5 | Play / stop the whole song |
| F6 | Song: the order of chains, and each chain's patterns (transpose, repeats) |
| F7 | Performance: mute/solo, pattern launch and queue, scenes, fills, looper |
| F8 | Mixer: track volume/pan/send/crush plus master delay, compressor, clipper and groove |
| F9 | Sampler: import WAVs and loops, slice, stretch, reverse, looper, bounce |
| F10 / Ctrl+Q | Command line (`:q` works too) |
| `n` | Step view: tracks x steps, like an x0x box |

### Pattern keys

| Key | Does |
|---|---|
| Arrows | move; **Shift+arrows** select a block |
| Space | record (edit) mode on/off (`Rec:` in the status bar) |
| `a`-`g` | enter a note in the current octave; **Shift** for the sharp |
| `0`-`9` | set the octave of the note under the cursor |
| `1`-`9` `0` `!@#$%^` | pads 1-16 on a drum track |
| `=` | note off; `.` or Del clears; Backspace clears and moves up |
| `[` `]` | octave down/up; `<` `>` previous/next pattern |
| `+` `-` `*` `/` | transpose the selection (or the track) by a semitone or an octave |
| Tab | 4 tracks (note, instrument, velocity) or 2 wide tracks (adds probability, length, effect) |
| `m` `s` | mute / solo the track |
| Ctrl+C / X / V | copy, cut, paste |
| Ctrl+D | duplicate the selection below itself (no selection: double the pattern) |
| Ctrl+R / G | reverse / randomize the selection (or the track) |
| Ctrl+E | Euclidean rhythm on the track (hits, steps, rotation) |
| Ctrl+F | drum fill in the last bar |
| Ctrl+L | pattern length 16 / 32 / 48 / 64 |
| Ctrl+Z | undo (press again to redo) |
| Ctrl+S / O / N | save / open / new |
| Ctrl+T | edit the song as `.song` text, then reload it |
| `:` | command line: `bpm 128`, `groove shuffle`, `euclid 5 16 2`, `render`, `bounce`, `kit 909` ... |

When record mode is off, the note keys just play the track's instrument. A chord instrument plays its triad or power chord from a single key.

### Effects

Effects are written as a letter plus hex digits in the wide view (Tab), or in a `.song` file:

| | | | |
|---|---|---|---|
| `Bx` bitcrush the track | `Cxx` filter cutoff | `Dx` delay the note x/16 step | `Gxx` glide to the note |
| `Kxx` cut after xx/16 step | `Pxx` pan (40 = centre) | `Rxx` retrigger xx times | `Sxx` delay send |
| `Txx` tempo | `Vxx` track volume | `Wxx` pulse width | |

### Grooves

`straight`, `swing` (set with Swing 0-100, 50 = triplet feel), `shuffle`, `dotted`, `triplet` (steps become 1/8 triplets), `human` (small random timing and velocity), `push`, and `lazy`. Set the groove in the mixer (F8) or with `:groove NAME`.

## Sound

- **Synth instruments**: pulse (with PWM), saw, triangle, sine, noise (pitched, for hats and snares) and 2-operator FM waves. Each has a state-variable low/high/band-pass filter with cutoff, resonance, drive, a filter envelope and an LFO (on cutoff, pitch, pulse width or amplitude), plus an ADSR, sub-oscillator, up to 4-voice unison with detune, glide, chord mode (major, minor, power, sus4, maj7, min7, octave) and an arpeggiator (up, down, up-down, random, as played; rate, gate and 1-3 octaves). The arpeggiator steps through the chord; with no chord, "as played" latches the notes you enter until an `OFF`. There are 14 presets: lead, bass, acid, fmbass, pad, pluck, chiparp, subbass, noise, pwm, kit, sample, fmbell and power.
- **Drum kits**: 808, 909, lofi, chiptune and acoustic. Each has 16 pads built from 16 drum models (kick, snare, clap, closed/open hat, tom, rim, cowbell, crash, ride, shaker, zap, blip, noise, conga, clave). Each pad has tune, decay, tone, level, pan, choke group, bitcrush, tone wave and room. A pad can play a WAV instead, which makes the drums sample-based; the acoustic kit uses rendered samples after `install`. Edit pads in the kit editor and save them as `.kit` files.
- **Samples**: WAVs (8/16/24-bit PCM or 32-bit float, mono or stereo, any rate) are converted to the engine rate with cubic interpolation and an anti-alias filter. They can be sliced across pads (equal parts or detected hits), time-stretched by overlap-add (25-400 %, pitch kept), reversed or normalised, and turned into instruments.
- **Looper and resampling**: the looper records the next 1-8 bars of the mix and loops them. `R` (sampler) or `r` (performance) turns the loop into a sample, which you can then play from a track.
- **Bounce**: `:bounce` (or `b` in the sampler) renders the pattern to `/CT/samples/bounceNN.wav` and makes it a sample instrument, so you can layer more than 8 voices.
- **Master**: delay (tempo-synced, with feedback and mix; each track and instrument has a send), compressor, soft clipper, bitcrush and sample-rate reduction. Tracks and instruments also have their own crush and downsampling.

Voices: 8 tracks (each one synth voice of up to 4 oscillators), 10 drum voices with choke groups, 2 live-play voices, a sample preview voice and a metronome/key-click voice.

## Audio and rates

| Setting | Values |
|---|---|
| `sample_rate` | 8000, 16000 (default), 22050, 32000: the live synth rate |
| WAV playback | up to 48 kHz, including 44.1 kHz; streamed from the SD card (`play song.wav`) |
| `export_rate` | rendered songs and bounces: 44100 by default |
| `bit_depth` | 16 (default); 8 = lofi engine; 32 = 32-bit float master bus (RP2350; RP2040 stays integer) |
| `export_bits` | 8, 16 (TPDF dithered), 24, or 32 (float) |
| `channels` | 2 = stereo (panning), 1 = mono |
| `buffer_size` | 64-1024 frames per buffer (latency vs. safety) |
| `core_split` | 1 = core 0 runs the UI and file system, core 1 mixes audio; 0 = everything on core 0 (audio in the DMA interrupt) |

The speakers are driven by PWM on GP26/GP27. A DMA timer paces it at the sample rate, so the real output resolution is about 10-11 bits, and the engine is 16-bit internally. The sequencer runs inside the audio render, so steps, swing and grooves are timed to the exact sample.

**Rendered songs**: `:render` in the tracker, or `render` at the CLI, writes `/CT/songs/NAME.wav` at `export_rate` (44.1 kHz). Unrendered songs (`.song` text) live in `/CT/WIP`.

## The command line

`help` lists every command. Beyond the file commands (`ls cd mkdir rm cp mv cat more hex tree df`) there are:

| Command | Does |
|---|---|
| `tracker [FILE]`, `t` | open the tracker |
| `play FILE.song` / `play FILE.wav` / `stop` | play in the background / stream a WAV |
| `render [FILE.song] [OUT.wav]` | render a song to WAV |
| `songs` | list the WIP and rendered songs |
| `kit [NAME \| list \| load FILE \| save NAME]` | drum kits |
| `samples [FILE.wav]` | list or load samples |
| `bpm`, `rate`, `audio [restart]` | tempo, live rate, engine status |
| `clock [MHZ] \| clock play MHZ \| clock idle on\|off` | CPU speed |
| `set KEY VALUE` / `set` | change or list any setting (saved at once) |
| `edit FILE` | the editor: in a `.song`, **F9** checks it and **F5** loads it into the tracker and plays it |
| `install [-f]` | demo songs, kits, rendered drum samples and a loop |
| `mem`, `battery`, `temp`, `backlight`, `bootsel`, `bye` ... | system |

The cursor is a blinking bar (`cursor_style = 2`; also `underline` or `block`).

## Settings: `/CT/calctracker.conf`

Every setting lives in this one file: `key = value` lines with `#` comments. You can edit it with `edit /CT/calctracker.conf`, or change a value with `set KEY VALUE`.

| Group | Keys (defaults) |
|---|---|
| Clock | `cpu_mhz = 100` (base; max 300 on RP2350, 200 on RP2040), `cpu_mhz_play` (while playing/rendering; 0 = base), `idle_clock = 1` (drop to the base clock when idle) |
| Audio | `sample_rate`, `bit_depth`, `channels`, `buffer_size`, `core_split`, `volume`, `mute`, `key_click`, `ui_beeps`, `metronome`, `sample_pool_kb` |
| Tracker | `grid = comfortable` (8x10 font, 27 rows) or `compact` (8x8 font, 34 rows), `playhead = inverse\|bright`, `follow = 1`, `follow_page`, `count_in = 1` (bars, when recording), `transpose` (master), `octave`, `edit_step`, `beat_every`, `bar_every`, `autosave = 1`, `autosave_min = 10`, `boot_tracker` |
| Export | `export_rate = 44100`, `export_bits = 16`, `export_channels = 2`, `export_format = wav` |
| Folders | `song_dir = /CT/songs`, `wip_dir = /CT/WIP`, `kit_dir`, `sample_dir`, `loop_dir` |
| Colours | `color_bg`, `color_fg`, `color_dim`, `color_beat`, `color_bar`, `color_playhead`, `color_playhead_bg`, `color_cursor`, `color_select`, `color_status_bg`, `color_status_fg`, `color_note`, `color_inst`, `color_fx`, `color_rec`, `color_accent`, all as hex (`#FFE14D`) |
| Display/CLI | `width`, `fg`, `bg`, editor colours, `cursor`, `cursor_style`, `backlight`, `kbd_backlight`, `history`, LCD panel options |

## The `.song` language

See **[docs/SONG-FORMAT.md](docs/SONG-FORMAT.md)**. A taste:

```c
song "Demo" { bpm = 120; swing = 18; groove = swing; }
kit "808";
inst 2 bass "Bass" { cutoff = 34; res = 55; fenv = 42, 0, 40; sub = 80; }
track 1 "Kick" { inst = 1; }
pattern 0 {
    length = 16;
    for (i = 0; i < 16; i += 4) note(i, 1, KCK, 0, 120);
    euclid(3, 7, 16, 0, CHH);
    0: 4 A-1 l2;  6: 4 C-2 l2 v100;  12: 4 E-1 C40;
}
chain 0 { 0, 0, 1 +5 x2 }
order { 0 }
```

## Memory

| | RP2350 (520 KB) | RP2040 (264 KB) |
|---|---|---|
| Sample pool (`sample_pool_kb`) | 256 KB | 72 KB |
| Delay line | 16384 samples | 8192 samples |
| Patterns | 64, 4 KB each, allocated as used | 64, as RAM allows |
| Audio buffer | up to 1024 frames | up to 512 frames |

On the RP2040, kit samples load at 11 kHz with short tails. Any pad that doesn't fit in the pool plays its synth model instead.

## Building

```bash
make            # host build: build-host/calctracker (terminal) and build-host/ctrender
```

```bash
make test       # 23 checks: the .song language, pitch, chords, arp, every kit pad, exports, CLI, tracker
```

```bash
PICO_SDK_PATH=/path/to/pico-sdk tools/build_firmware.sh   # both .uf2 files into dist/
```

`tools/shot.py OUT.png "keys"` takes a screenshot of the host build after a list of keystrokes.

## Project layout

```
src/engine.c      voices, drum synth, filter, FX, mixer, sequencer, looper
src/song.c        song model, presets, pattern operations (copy, euclid, fill ...)
src/songfile.c    the .song / .kit language: parser and writer
src/kit.c         built-in kits, kit samples, install renders
src/sample.c      sample pool, WAV in/out, slicing, time-stretch
src/render.c      offline render and bounce
src/audio.c       live output, WAV streaming, key clicks
src/ui.c          tracker main loop, pattern/step views, prompts, file browser, : commands
src/ui_views.c    pads, instrument, kit, song, performance, mixer, sampler, help
src/scr.c         line-diffing screen (only changed rows are sent to the LCD)
src/shell.c       the CLI      src/editor.c  the editor      src/config.c  settings
platform/picocalc LCD, keyboard, SD, PWM+DMA audio, clocks     platform/posix  host build
```

## Credits

This builds on [INSCCOIN/Calc-ide](https://github.com/INSCCOIN/Calc-ide) and [INSCCOIN/CalcOS](https://github.com/INSCCOIN/CalcOS) (LCD, keyboard and SD drivers, console, shell, line editor and editor), takes ideas from [Dzubin/picocalc-music-maker](https://github.com/Dzubin/picocalc-music-maker), and uses the [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk), [FatFs](https://elm-chan.org/fsw/ff/) by ChaN and the public-domain font8x8 and X11 5x8 fonts. MIT licence.
