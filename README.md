# SQRT speak — codec LPC in tempo reale (Speak & Spell, vocoder, talkbox)

## Download

Gli zip pronti da installare (macOS universale Intel + Apple Silicon, Windows 64 bit) sono nella pagina
**Releases** di questa repo. Ogni push su `main` ricompila tutto (tab **Actions**); per una nuova release basta
creare un tag `vX.Y.Z` (es. `git tag v1.0.0 && git push --tags`). Istruzioni di installazione nel file LEGGIMI dentro lo zip.


Effetto audio JUCE (AU, VST3, Standalone) con ingresso MIDI. Analizza l'audio che entra (pitch, volume,
voiced/unvoiced e formanti), butta via l'audio e lo ricostruisce con un oscillatore, del rumore e un filtro
a reticolo (lattice), come i chip parlanti TI degli anni '80. Motore DSP in C++17 senza dipendenze (`src/`).

## Compilare e installare (Mac)

```
cd ~/Desktop/SQRT_speak
cmake -B build -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR=$HOME/Desktop/VST_artifacts/build/_deps/juce-src
cmake --build build --config Release -j4 --target SqrtSpeak_AU SqrtSpeak_VST3 SqrtSpeak_Standalone
```

Senza `-DJUCE_DIR` scarica JUCE 8.0.4 la prima volta. A fine build il plugin viene copiato in
`~/Library/Audio/Plug-Ins/Components` (AU, tipo "effetto con MIDI", aumf Sqsp Stpl) e `~/Library/Audio/Plug-Ins/VST3`.
Test del motore: target `engine_test` (stampa PASS/FAIL), demo: `render_demo voce.wav cartella/`.

## Come si usa

Mettilo su una traccia con la voce (o qualsiasi suono: batterie, synth, field recording).
In Ableton Live, per suonarlo col MIDI: crea una traccia MIDI e mandala al plugin (MIDI To → traccia della voce → SQRT speak).

- **PROGRAM**: 10 preset (Speak & Spell, Robot monotone, Speaking toy, Whisper, Vocoder, Talkbox, Chip choir,
  Freeze loop, Sample & hold, Drone talk). Quelli con (MIDI) suonano solo quando premi dei tasti.
- **TALK** (il display): a sinistra le formanti che il codec sta suonando, che scorrono nel tempo (spettrogramma
  retinato a 1 bit); a destra l'inviluppo del frame attuale, sullo stesso asse delle frequenze. Sopra: voiced/unvoiced,
  pitch in ingresso, pitch e nota suonata, livello. Col freeze attivo compare FROZEN e la posizione nel loop.

**Voice**
- **MODEL**: *Speak&Spell* = emulazione a interi del chip TI **TMC0281** (TMS5100), quello del Speak & Spell 1979:
  tabelle ROM vere (energia 4 bit, pitch 5 bit, K1–K10 a 5/5/4/4/4/4/4/3/3/3 bit, chirp di 52 campioni, decappate e
  verificate dal progetto MAME), frame da 25 ms in 8 periodi di interpolazione con gli shift del chip, inibizione
  dell'interpolazione nei passaggi voiced/unvoiced/silenzio, K5–K10 azzerati sulle consonanti, rumore LFSR, aritmetica a
  14 bit con overflow e uscita analogica a 8 bit con clipping, DAC a 8 kHz senza filtro. Campione per campione uguale al
  core TMS5110 di MAME (test incluso). La voce in ingresso viene codificata in tempo reale nei parametri del chip come fanno
  gli encoder per questi chip (python_wizard / BlueWizard): pre-enfasi 0,9373, finestra di Hamming da 50 ms, coefficienti
  sul valore più vicino della ROM, energia dal residuo, unvoiced quando k1 ≥ 0,3. *LPC-10* = codec 8 kHz 10 poli in virgola
  mobile, senza quantizzazione. *Hi-Fi* = 22 kHz, 24 poli: vocoder pulito, molto più intelligibile.
- **WAVE**: l'oscillatore. *Chirp* = il "ronzio" del chip TI (in Speak&Spell è la ROM del chirp originale),
  *Pulse* = treno di impulsi piatto (LPC classico), *Saw* = dente di sega (vocoder analogico).
- **NOISE**: 0 = naturale (rumore solo sulle consonanti). Verso +100% aggiunge fiato fino al sussurro.
  Verso -100% anche le consonanti diventano ronzio (robot che "canta" tutto).

**Pitch**
- **SOURCE**: *Track* = l'oscillatore segue il pitch della voce. *MIDI* = le note che suoni decidono il pitch
  (fino a 8 note: accordi da vocoder). Senza note premute le vocali tacciono e passano solo le consonanti.
- **PITCH**: trasposizione in semitoni (±24).
- **TRACKING**: quanta intonazione della voce resta. 100% = la segue tutta, 0 = monotono. In Track a 0 suona fisso su
  C3 (+ PITCH); in MIDI a 0 suona esattamente la nota, salendo aggiunge le inflessioni della voce attorno alla nota.
- **DETUNE**: un secondo oscillatore per voce, stonato di ± metà del valore (0–100 cent): coro, battimenti.
- **BEND**: range del pitch bend in MIDI.

**Frames**
- **RATE**: quante volte al secondo la voce viene analizzata (1–250). Il chip usava 40 (frame da 25 ms).
  Basso = parlato a scatti, robotico; alto = più fluido.
- **SYNC**: aggancia i frame al tempo del DAW (1 bar … 1/64, terzine). Con il DAW in play i frame cadono sulla griglia.
- **SMOOTH**: 100% = i parametri scivolano da un frame all'altro (in Speak&Spell con l'interpolazione del chip);
  0 = saltano (sample & hold, glitch; in Speak&Spell sotto il 50% il chip lavora sempre "inibito"). Con SYNC lento e SMOOTH 0 la voce diventa una sequenza di vocali a tempo.
- **GATE**: sotto questa soglia i frame sono silenzio.

**Freeze** — il freezing delle formanti a tempo
- **FREEZE**: congela le formanti (cioè la vocale) e il voiced/unvoiced; pitch e volume continuano a seguire l'ingresso.
- **LENGTH**: *Hold* = tiene un solo frame. Da 1/16 a 2 bars = prende le formanti degli ultimi N beat e le ripete in loop
  agganciate al beat (stessa posizione nella battuta), finché il freeze resta acceso. Cambiare LENGTH col freeze attivo
  ricattura il loop.

**Output**: **MIX** dry/wet (il dry è ritardato della latenza, quindi resta in fase), **OUTPUT** in dB.

## Struttura

```
 ingresso (stereo → mono) ─► resampler a 8 kHz / 22.05 kHz ─┬─► buffer di analisi
                                                            │
     ogni frame (1/RATE s, o a tempo):  finestra 30 ms ─► pre-enfasi ─► autocorrelazione ─► Levinson-Durbin
                                         → coefficienti di riflessione k1..kN (formanti) + potenza residua (volume)
                                        YIN su copia passa-basso a ~8 kHz → pitch e periodicità → voiced/unvoiced
                                        (Speak&Spell: codifica nei parametri della ROM del TMC0281 → emulazione del chip)
                                        freeze: k e voiced presi dal loop agganciato al beat
                                                            │ interpolazione tra frame (SMOOTH)
                                                            ▼
 pitch (Track: dalla voce; MIDI: note + bend) ─► oscillatori chirp/pulse/saw (+ detune) ─┐
 rumore (bianco o LFSR) ─────────────────────────────────────────────────────────────────┴─► filtro lattice all-pole
                                                                       ─► de-enfasi ─► resampler alla frequenza dell'host
```

- `src/lpc_analysis.*`: Levinson-Durbin, finestra, lag window, YIN.
- `src/lpc_engine.*`: il motore (frame clock, freeze, voci MIDI, eccitazione, lattice, modelli, encoder per il chip).
- `src/tms_chip.*`: emulazione a interi del TMC0281 (Speak & Spell).
- `src/resampler.*`: resampler sinc-Kaiser frazionario. Latenza 2,6–2,7 ms, uguale per tutti i modelli
  (l'host non la vede cambiare quando cambi MODEL).
- `plugin/`: processor (16 parametri, 10 programmi), editor 1-bit come Sqrt machine e SQRT sampler.
- `test/engine_test.cpp`: confronto bit-exact del chip col core MAME (`test/mame_tms5110_ref.h`), Levinson su AR(2), pitch su vocali sintetiche, formanti di /a/ e /i/, tracking, MIDI,
  silenzio, voiced/unvoiced, clock dei frame (libero e a tempo), freeze hold e loop a tempo, tutti i modelli a
  44.1/48/96 kHz, fuzz. CPU misurata su Linux: ~0,5% di un core (Speak&Spell), ~1,7% (Hi-Fi con 8 voci e detune).
- `test/plugin_check.cpp`: tutti i programmi, MIDI, stato, PNG dell'editor (`demo/editor.png`).

## Quanto è fedele il modello Speak&Spell

- Con RATE 40 Hz, SYNC Off, SMOOTH ≥ 50%, SOURCE Track, TRACKING 100%, PITCH 0, DETUNE 0, NOISE 0, WAVE Chirp il suono
  esce dal percorso esatto del chip: stesso campione del core MAME per gli stessi parametri. Gli altri controlli
  modificano i parametri come farebbe un chip "moddato" (pitch fuori tabella a campioni interi, frame più lunghi o corti,
  più eccitazioni sommate per gli accordi MIDI).
- Il pitch in Track viene arrotondato alla tabella del chip (periodi 41–153 campioni, cioè 52–195 Hz) quando ci sta,
  come nei dati originali; fuori da quell'intervallo usa periodi interi.
- Quello che non può essere uguale: la voce. Le parole del Speak & Spell le ha registrate e codificate TI (con analisi
  offline e ritocchi a mano); qui la codifica è in tempo reale sulla voce che entra. L'altoparlante del giocattolo non è
  emulato: l'uscita è quella elettrica del chip.
- Tabelle e loop di sintesi vengono dal core TMS5110 di MAME (licenza BSD-3, vedi `LICENSE-MAME-BSD3.txt`).
- Le demo in `demo/` sono fatte da una voce sintetica (espeak), perché nel container non avevo una voce registrata.
