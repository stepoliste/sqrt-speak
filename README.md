# SQRT speak — real-time LPC codec (Speak & Spell, vocoder, talkbox)

## Download

Ready-to-install zips (macOS universal Intel + Apple Silicon, Windows 64-bit) are on this repository's
**Releases** page. Every push to `main` rebuilds everything (**Actions** tab); to publish a new version, create a
release on GitHub (**Releases > Draft a new release**, new tag `vX.Y.Z`) and the zips are built and attached to it
automatically. Alternatively: **Actions > Build > Run workflow** and type the new tag in *release_tag*.
Installation steps are in the README file inside the zip.

JUCE audio effect (AU, VST3, Standalone) with MIDI input. It analyses the incoming audio (pitch, level,
voiced/unvoiced and formants), throws the audio away and rebuilds it with an oscillator, noise and a
lattice filter, like the TI talking chips of the '80s. Dependency-free C++17 DSP engine (`src/`).

## Building

```
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j4 --target SqrtSpeak_AU SqrtSpeak_VST3 SqrtSpeak_Standalone
```

JUCE 8.0.4 is downloaded on the first configure (or pass `-DJUCE_DIR=/path/to/JUCE` to reuse a local checkout).
After the build the plugin is copied to `~/Library/Audio/Plug-Ins/Components` (AU, type "music effect", aumf Sqsp Stpl)
and `~/Library/Audio/Plug-Ins/VST3` (on Windows: `C:\Program Files\Common Files\VST3`); `-DSQSP_COPY_PLUGIN=OFF` disables that.
On Windows drop the `_AU` target. For a universal Mac build add `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"`.
Engine test: target `engine_test` (prints PASS/FAIL); demo renderer: `render_demo voice.wav folder/`.

## How to use it

Put it on a track with a voice (or any sound: drums, synths, field recordings).
In Ableton Live, to play it with MIDI: create a MIDI track and route it to the plugin (MIDI To → voice track → SQRT speak).

- **PROGRAM**: 10 presets (Speak & Spell, Robot monotone, Speaking toy, Whisper, Vocoder, Talkbox, Chip choir,
  Freeze loop, Sample & hold, Drone talk). The ones marked (MIDI) only sound while you hold keys.
- **TALK** (the display): on the left the formants the codec is playing, scrolling in time (1-bit dithered
  spectrogram); on the right the envelope of the current frame, on the same frequency axis. Above: voiced/unvoiced,
  input pitch, played pitch and note, level. With freeze on it shows FROZEN and the position in the loop.

**Voice**
- **MODEL**: *Speak&Spell* = integer emulation of the TI **TMC0281** (TMS5100) chip, the one in the 1979 Speak & Spell:
  real ROM tables (4-bit energy, 5-bit pitch, K1–K10 at 5/5/4/4/4/4/4/3/3/3 bits, 52-sample chirp, decapped and
  verified by the MAME project), 25 ms frames in 8 interpolation periods with the chip's shifts, interpolation
  inhibit on voiced/unvoiced/silence transitions, K5–K10 zeroed on consonants, LFSR noise, 14-bit arithmetic with
  overflow and 8-bit clipped analog output, 8 kHz DAC with no filter. Sample-for-sample identical to MAME's TMS5110
  core (test included). The incoming voice is encoded into the chip parameters in real time, the way encoders for these
  chips do it (python_wizard / BlueWizard): pre-emphasis 0.9373, 50 ms Hamming window, coefficients snapped to the
  nearest ROM value, energy from the residual, unvoiced when k1 ≥ 0.3. *LPC-10* = 8 kHz 10-pole floating-point codec,
  no quantisation. *Hi-Fi* = 22 kHz, 24 poles: a clean vocoder, much more intelligible.
- **WAVE**: the oscillator. *Chirp* = the "buzz" of the TI chip (in Speak&Spell it is the original chirp ROM),
  *Pulse* = flat pulse train (classic LPC), *Saw* = sawtooth (analog vocoder).
- **NOISE**: 0 = natural (noise only on consonants). Towards +100% it adds breath up to a whisper.
  Towards -100% consonants also become buzz (a robot that "sings" everything).

**Pitch**
- **SOURCE**: *Track* = the oscillator follows the pitch of the voice. *MIDI* = the notes you play set the pitch
  (up to 8 notes: vocoder chords). With no keys held the vowels are silent and only consonants pass.
- **PITCH**: transposition in semitones (±24).
- **TRACKING**: how much of the voice's intonation is kept. 100% = follows it fully, 0 = monotone. In Track at 0 it plays
  a fixed C3 (+ PITCH); in MIDI at 0 it plays exactly the note, and turning it up adds the voice's inflections around the note.
- **DETUNE**: a second oscillator per voice, detuned by ± half the value (0–100 cents): chorus, beating.
- **BEND**: MIDI pitch-bend range.

**Frames**
- **RATE**: how many times per second the voice is analysed (1–250). The chip used 40 (25 ms frames).
  Low = choppy, robotic speech; high = smoother.
- **SYNC**: locks frames to the DAW tempo (1 bar … 1/64, triplets). With the DAW playing, frames fall on the grid.
- **SMOOTH**: 100% = parameters glide from one frame to the next (in Speak&Spell with the chip's interpolation);
  0 = they jump (sample & hold, glitch; in Speak&Spell below 50% the chip always runs "inhibited"). With slow SYNC and
  SMOOTH 0 the voice becomes a tempo-synced sequence of vowels.
- **GATE**: frames below this threshold are silent.

**Freeze** — tempo-synced formant freezing
- **FREEZE**: freezes the formants (i.e. the vowel) and voiced/unvoiced; pitch and level keep following the input.
- **LENGTH**: *Hold* = keeps a single frame. From 1/16 to 2 bars = takes the formants of the last N beats and loops them
  locked to the beat (same position in the bar) while freeze stays on. Changing LENGTH with freeze on recaptures the loop.

**Output**: **MIX** dry/wet (the dry signal is delayed by the latency so it stays in phase), **OUTPUT** in dB.

## Structure

```
 input (stereo → mono) ─► resampler to 8 kHz / 22.05 kHz ─┬─► analysis buffer
                                                          │
     every frame (1/RATE s, or synced):  30 ms window ─► pre-emphasis ─► autocorrelation ─► Levinson-Durbin
                                         → reflection coefficients k1..kN (formants) + residual power (level)
                                        YIN on a low-passed copy at ~8 kHz → pitch and periodicity → voiced/unvoiced
                                        (Speak&Spell: encoding into TMC0281 ROM parameters → chip emulation)
                                        freeze: k and voicing taken from the beat-locked loop
                                                          │ interpolation between frames (SMOOTH)
                                                          ▼
 pitch (Track: from the voice; MIDI: notes + bend) ─► chirp/pulse/saw oscillators (+ detune) ─┐
 noise (white or LFSR) ───────────────────────────────────────────────────────────────────────┴─► all-pole lattice filter
                                                                       ─► de-emphasis ─► resampler to the host rate
```

- `src/lpc_analysis.*`: Levinson-Durbin, window, lag window, YIN.
- `src/lpc_engine.*`: the engine (frame clock, freeze, MIDI voices, excitation, lattice, models, chip encoder).
- `src/tms_chip.*`: integer emulation of the TMC0281 (Speak & Spell).
- `src/resampler.*`: fractional sinc-Kaiser resampler. Latency 2.6–2.7 ms, the same for every model
  (the host never sees it change when you switch MODEL).
- `plugin/`: processor (16 parameters, 10 programs), 1-bit editor in the same style as SQRT machine and SQRT sampler.
- `test/engine_test.cpp`: bit-exact comparison of the chip with the MAME core (`test/mame_tms5110_ref.h`), Levinson on
  AR(2), pitch on synthetic vowels, formants of /a/ and /i/, tracking, MIDI, silence, voiced/unvoiced, frame clock (free
  and synced), freeze hold and synced loop, all models at 44.1/48/96 kHz, fuzz. CPU measured on Linux: ~0.5% of a core
  (Speak&Spell), ~1.7% (Hi-Fi with 8 voices and detune).
- `test/plugin_check.cpp`: all programs, MIDI, state, editor PNG (`demo/editor.png`).

## How faithful the Speak&Spell model is

- With RATE 40 Hz, SYNC Off, SMOOTH ≥ 50%, SOURCE Track, TRACKING 100%, PITCH 0, DETUNE 0, NOISE 0, WAVE Chirp the sound
  comes out of the exact chip path: the same samples as the MAME core for the same parameters. The other controls
  change the parameters the way a "modded" chip would (off-table pitch in whole samples, longer or shorter frames,
  several excitations summed for MIDI chords).
- In Track the pitch is snapped to the chip's table (periods 41–153 samples, i.e. 52–195 Hz) when it fits,
  as in the original data; outside that range it uses whole-sample periods.
- What cannot be identical: the voice. The Speak & Spell words were recorded and encoded by TI (with offline analysis
  and hand editing); here the encoding is done in real time on the incoming voice. The toy's speaker is not
  emulated: the output is the chip's electrical output.
- Tables and synthesis loop come from MAME's TMS5110 core (BSD-3 licence, see `LICENSE-MAME-BSD3.txt`).
- The demos in `demo/` use a synthetic voice (espeak).
