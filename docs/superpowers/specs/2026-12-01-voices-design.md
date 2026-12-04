# Deeko Box, piece 2: the voices (design)

Date: 2026-12-01. Status: approved by the user 2026-12-01.

This adds the twelve voices to the engine of piece 1
(`2026-12-01-engine-skeleton-design.md`). Everything in that document still holds unless this
one says otherwise: identity, naming rules, the engine interface, the 96 kHz simulation rate,
the sequencer, the trigger amplifiers, the noise generator and the output stage.

## Why

Piece 1 plays the original's patterns at its own timing, but in silence. This piece makes the
sound. The user judges it by ear against the two videos, the only recordings of a real unit
there are (`reference/ComputeRhythm/hits/`).

## Goals

- All twelve voices of the instrument section (block 600-700, manual page 2) are produced by
  **simulating their circuits**, as Def Box 110's voices were. The user chose this over
  behavioural models on 2026-12-01.
- Each voice is triggered by its real trigger line (block 500 through its select switch) and
  the five noise voices take the real noise line (Rt663's wiper), both from piece 1.
- Each voice drives its own mixing resistor into the output stage that piece 1 already
  simulates. So the balance between voices comes from the circuit and the row level pots.
- The ROLLING DRUM's re-strike circuit is part of that voice, and its rate follows the SPEED
  knob through the ganged Dw901/1.
- The same sound at every host rate from 44.1 to 192 kHz, block-size invariant, real-time safe
  (all unchanged from piece 1). The simulation itself stays at 96 kHz; "every rate" means the
  host's.
- The user accepts each voice by ear: alone, against its solo run from the sale video, and
  together, in the sale video's pattern.

## Non-goals

- The app and plugin (parameters, MIDI, GUI, separate outputs), the card reader.
- CPU optimisation beyond sleeping silent voices. The CPU piece comes next, before the app.
  This piece measures and reports the cost; it doesn't have to meet a budget.
- Hum, the 3.4/6.8 kHz whines in the recordings (possibly the clock leaking), supply noise,
  the headphone amplifier.
- New panel controls. The original has none for the voices: decay and pitch trimmers are
  inside the case.

## Anti-goals

- Fudge stages outside the circuit to make a voice match its recording. If a voice is off, the
  cause is a misread part, a wrong device model, a trimmer setting or a tolerance. A change
  beyond those is a by-ear departure, written down with its reason.
- Shipping or playing back the recordings, schematics or crops of them.
- "Eko", "ComputeRhythm", "Computerhythm" in anything user-visible.

## Constraints

- Plain C++ engine, no JUCE; Windows (VS 2022) and Linux (WSL) builds; no allocation, locks or
  I/O in `process()`.
- The recordings are lossy (Opus) video soundtracks, effectively mono, with a ~48 Hz hum and
  steady whines. Each row's fader position in them is unknown, so they give each voice's sound
  but not the balance between voices.
- The drawing is a 2017 redraw. It reuses some part numbers (listed under "Source material")
  and prints a few values oddly ("2,2mF", "0,0033").
- Netlist values never use a bare `m` (the parser reads it as milli; write `25e-3` for 25 mH).

## Approaches considered

1. **Circuit simulation. Chosen by the user (2026-12-01).** Each voice's circuit is typed in
   from the schematic as a netlist and run by piece 1's solver, which already has the inductor
   these voices need. How each hit starts and fades, the transistor VCAs and the coils' ringing
   come out of the circuit. Cost: CPU, and a transcription of every block.
2. **Behavioural models** fitted to the recordings (resonators, filtered noise, envelopes).
   Quicker to build and cheap to run. On Def Box 110 they matched on paper but not by ear
   ("none of it sounds good"). Not chosen.
3. **A hybrid**: simulate the six ringing voices, model the noise voices behaviourally. Not
   offered as a real option: the noise voices are the ones whose transistor VCAs and coils a
   model gets wrong, so it saves the CPU where it costs the sound.

## Source material: the twelve circuits (page 2)

Readings are the designer's from the scan, marked *(reading)* where the drawing leaves a doubt.
The builder confirms each against the scan at full resolution before typing it in
(`python -P crop.py 2 x0 y0 x1 y1 out.png`, the scratchpad helper; the top row of voices is
y 0.09-0.22, the bottom row y 0.335-0.48). All run from **+12 V** ("+12V TO INSTRUMENTS BLOCK
600-700"). The manual's notes (page 4) name **BC173C/BC183C** transistors and **D525A** diodes.

### Six ringing voices: one topology

BASS DRUM, TIMBALE (1), CLAVE, BLOCK 1, BLOCK 2 and TIMBAL 2 are one circuit with different
values: an NPN (Tr601, Tr602, Tr603, Tr615, Tr616, Tr619) with a bridged-T network from
collector to base (two caps in series from the collector, a resistor across them to the base
side, a resistor and emitter trimmer to ground), biased through 1.5 MΩ, collector load 33 k
(10 k for TIMBAL 2, 68 k for BASS DRUM). The trigger reaches it through a coupling capacitor
(47 nF), a diode and a resistor divider (*reading*: the BASS DRUM's divider resistor is
unlabelled; BLOCK 1's is R680 6K8). The output leaves the collector through a series resistor
and a shunt capacitor to the mixing resistor.

| Voice | Tr | Bridged-T caps | Bridged-T R / emitter R | Emitter trimmer | Recording |
|---|---|---|---|---|---|
| BASS DRUM | 601 | C604 47n, C603 47n, C602 47n | R607 56K / R603 6K8 | Rt605 2K2 | `bassdrum`, 77 Hz |
| TIMBALE 1 | 602 | C610 47n, C609 22n, C608 22n | R617 56K / R614 6K8 | R616 470 | `conga`, 169 Hz |
| CLAVE | 603 | C615 47n, C614 2.2n, C613 2.2n | R630 15K / R625 6K8 | R627 470 | `click_2k3`, ~2.3 kHz |
| BLOCK 1 | 615 | C643 47n, C642 6.8n, C647 6.8n | R684 33K / R689 6K8 | Rt689 2K2 | `bongo_high`, 570 Hz |
| BLOCK 2 | 616 | C650 47n, C649 4.7n, C648 3.3n | R694 33K / R697 4K7 | Rt694 470 | `woodblock`, 1.13 kHz |
| TIMBALE 2 | 619 | C666 47n, C665 10n, C664 10n | R721 47K / R718 6K8 | R720 470 | `bongo_low`, 376 Hz |

Scaling the bass drum's 77 Hz by these values predicts 164, 395, 693 and 1440 Hz for TIMBALE 1,
TIMBALE 2, BLOCK 1 and BLOCK 2: the same order as the recordings, which is how the voices were
matched to the recordings (now in the workspace `CLAUDE.md`). The higher ones come out sharp;
the simulation, not this scaling, decides how far.

### Three metals: noise through a tuned coil

CHARLESTON (the hi-hat), CYMBAL 1 and CYMBAL 2 share a shape: the trigger charges an envelope
capacitor through an emitter follower and a diode; a 1 MΩ trimmer discharges it (the decay);
the envelope biases a transistor VCA whose base also takes the noise line through a small
capacitor; the VCA's collector load is a parallel LC tank; a 1 nF capacitor takes the output to
the mixing resistor.

| Voice | Follower / VCA | Envelope C / decay trimmer | Noise in | Tank | Tank f | Recording |
|---|---|---|---|---|---|---|
| CHARLESTON | Tr604 / Tr605 | C619 100n / R637 1M | C620 3.3n | L601 25 mH ‖ C621 3.3n | 17.5 kHz | `hihat`, centroid 12.9 kHz, ~40 ms |
| CYMBAL 1 | Tr609 / Tr610 | C634 220n / Rt644 1M | C635 3.3n ("0,0033") | L603 56 mH ‖ C636 2.2n | 14.3 kHz | `cymbal_a`, centroid 10.9 kHz, long |
| CYMBAL 2 | Tr620 / Tr621 | C670 47n / R731 1M | C671 6.8n | L605 250 mH ‖ C672 2.2n | 6.8 kHz | `cymbal_b`, centroid 7.7 kHz, ~350 ms |

(The CHARLESTON also has C622 1n and R640's network after the tank; each voice's resistors
R635/R636/R368/R640, R661/R662/R663/R645, R727-R736 are as drawn.)

### Snare, triangle, rolling drum

- **SNARE** (Tr606 follower, Tr607 VCA): the metal shape (envelope C624 220n, Rt644 1M; noise
  through C625 6.8n and R645 1M; tank L602 250 mH ‖ C626, C627 1n out) **plus a ringing tone**,
  a seventh bridged-T (Tr603 on the drawing, a reused number: C631 47n, C630 15n, C632 15n,
  R653 56K, R657 6K8, Rt656 2K2), predicting ~241 Hz against the recording's 226 Hz. Its noise
  part also reaches the row pot's wiper through C628 4.7n and R651 100 k, beside R650.
  C626 is printed "2,2mF" *(reading: 2.2 nF, which tunes the tank to 6.8 kHz like CYMBAL 2's
  identical coil; 2.2 mF is absurd there)*.
- **TRIANGLE** (Tr617, Tr618): a bridged-T ringer on Tr618 (C661 47n, C660 1n, C662 2.2n,
  R711/R712 33K, R713 33K, R714 1.5M, R715 15K) feeds Tr617 through C655 5.6n; Tr617's
  collector load is the tank L604 25 mH ‖ C656 22n (6.8 kHz); its base takes an envelope (D615,
  D616, C653 47n, C654 100n, R703 330K, the 1 MΩ trimmer R702). The recording rings at ~3.4 and
  ~6.8 kHz, long *(reading: which part makes the 3.4 kHz; the builder finds out from the
  simulation)*.
- **ROLLING DRUM** (Tr622 VCA, tank L606 250 mH ‖ C676 2.2n, C677 1n out; envelope D621, R737,
  C674 100n, the 1 MΩ trimmer Rt737; noise through C675 6.8n) plus a bridged-T tone (the
  drawing's second Tr632: C678 4.7n, C679 47n, C680 15n, C681 15n, R744/R745 56K, R746 6K8,
  trimmer Tr684 2K2), which reaches the wiper through R743 100 k beside R742. Its **re-strike
  circuit** (Tr624-Tr631 and the first Tr632, below the voice): a follower charges C685 10 µF
  through D624 (how long the roll lasts, trimmer Rt766 47K); Tr631/Tr630 gate an astable
  (Tr624/Tr625 with C683/C684 47n, R752-R757, trimmer Rt768 500 k lin) that re-fires the
  envelope through R751 22K and D623; **Dw901/1 470 kΩ A** with R901 100 k sits in that loop,
  so the rate follows SPEED. The recording re-strikes about every 22 ms for 0.4-1.4 s.
  *(reading: the gate's exact wiring.)* Which way Dw901/1 turns isn't on the drawing, any more
  than the SPEED half's is: **the roll re-strikes faster as SPEED turns up**, with the tempo
  (designer's call; piece 1's `speedHalf()` is the 470 k half's track fraction and is wired to
  match). If the builder finds the drawing does fix the lug order the other way, that's
  reported to the user, not a reason to reopen piece 1 on the builder's own.

### Trimmers

The drawing gives each trimmer's value but not its setting. There are eighteen: Rt605, R616,
R627, Rt689, Rt694, R720 (the ringers' emitter trims), Rt656, Tr684 (the snare's and roll's
tones), R637, Rt644 (twice), R731, Rt737, R702 (decays), Rt766, Rt765, Rt768 (the roll), Rt663
(the noise level, piece 1). They are the first things tuned.

### Numbers the drawing reuses

Tr603 (CLAVE and the snare's tone), Tr632 (the roll's tone and its re-strike follower), R617
(TIMBALE's 1.5M and 56K), R742 and R747 (twice each in the ROLLING DRUM), R635, R645, R661,
Rt644, R723, C612, C647, C648. Part names are local to each netlist, so a reuse across voices
doesn't clash. Inside one netlist the second gets a suffix (`R617b`) with a `; reading:`
comment.

## Design

### Blocks

- **One netlist and solver per voice** (`circuits/bassdrum.cir` ... `rollingdrum.cir`, twelve
  files), each from its trigger input to its output. The ROLLING DRUM's netlist includes its
  re-strike circuit.
- **Trigger input:** the voice's netlist starts with its trigger line as a source:
  `Triggers::voiceVolts()` behind the line's own impedance, **1 k (R505 etc.) while the line is
  high, Tr502's saturation (a few ohms) while it's low**, and open (1 GΩ) while the select
  switch is released. So the voice loads its trigger line as it would. When both voices of a
  pair are selected, each sees the line alone; their loading of each other is left out
  (designer's call; the builder simulates one pair joined once and reports the difference).
- **What the trigger is:** the row line stays high for the whole active half of the clock
  period, tens of milliseconds, not a short pulse. So the coupling capacitors see a rising edge
  and, later, a falling one. Whatever the falling edge does (a second, weaker strike or
  nothing) comes from the circuit and is reported in the first round.
- **Noise input:** the five voices' input paths (their coupling capacitors into the VCA base
  networks at rest) are added to `noise.cir` as its load, so `Noise::volts()` is the loaded
  line. Each noise voice takes that voltage as an ideal source (the wiper's impedance is
  already in `noise.cir`, not counted twice). Ceiling: the load changes a little while a VCA
  conducts; that isn't fed back (designer's call).
- **The high tanks and the 96 kHz rate:** the trapezoidal rule pulls a resonance flat, to
  (fs/π)·atan(π·f0/fs): the CHARLESTON's 17.5 kHz tank lands at 15.9 kHz (-9%), CYMBAL 1's
  14.3 kHz at 13.4 kHz (-6%), the 6.8 kHz tanks 1.6% flat. That's a numerical error, not the
  circuit, so each coil is **prewarped**: its L is scaled by (f0/f0')², with
  f0' = (fs/π)·tan(π·f0/fs) and f0 its tank's drawn resonance, so the simulated tank rings at
  the drawn frequency (CHARLESTON's L × 0.79). The loader computes the factor from the L and C
  values in use, after any tuning override, so a tuned tank still rings at its analog
  frequency; it is not a tuning move and doesn't count against the coil's tolerance (revised
  during Task 1: a factor fixed at the drawn values left a tuned tank 1% off).
  (Designer's call after the builder check. Rejected: running the metals at 192 kHz, which
  doubles their CPU for the same result.)
- **Output:** each voice's netlist ends at its own side of its mixing resistor, with that
  resistor to ground standing in for the row pot's wiper (the wiper's impedance is at most
  6.25 k against 33-150 k). That voltage drives `Output::setVoice()`. The SNARE and ROLLING
  DRUM have a second output (R651, R743), so `output.cir` gets two more sources beside R650 and
  R742.
- **Device models:** the solver's Ebers-Moll NPN for the BC173C/BC183C (β in the C grade,
  **420-800**), its Shockley diode for the D525A, its inductor with a series resistance for each
  coil *(the drawing gives none; the builder picks a value typical of the size, within a range
  written next to it, e.g. 10-200 Ω for 25-250 mH)*.
- **Sleep:** a voice stops solving once its output stays under -80 dB re 1 V (the user's figure
  from Def Box 110) and wakes on its next trigger edge. The noise generator keeps running while
  any noise voice is awake. Tests that expect silence are bounded by the measured leak.

### Engine changes

- `Machine` steps the twelve voice blocks each simulation sample, between `Triggers` and
  `Output`, and hands the ROLLING DRUM the SPEED rotation (the ganged half).
- A `Voices.h/.cpp` holds the twelve blocks (one class, loaded from the twelve netlists; the
  netlists differ, the code doesn't, apart from the second outputs and the roll's pot).
- No new controls and no new parameter IDs.
- The golden hash is re-pinned once the voices are in.

### Tools

- **`voicesim`** (new, as Def Box 110): renders one voice for a given time to WAV, with part
  overrides `name=value`, the trimmers included. It's what `voicecheck.py tune` drives.
- **`render`** (piece 1): renders a pattern through the whole machine, now with sound. With
  `sale_bar1.txt` and SPEED at the 164.21 ms grid, it gives the pattern to A/B against the
  sale video.
- Renders go to `build/renders/`, A/B files to `build/ab/`.

### Tuning: trimmers first, then tolerances

- **Round 1 uses the drawn values, every trimmer at mid-track**, so the user hears what the
  circuit alone gives. A voice that's far off sends the builder back to the drawing first.
- Then, in this order, only these may move:
  1. **Trimmers**, anywhere on their track (they were set by hand at the factory).
  2. **Part values within tolerance:** resistors ±5%, film caps ±10%, ceramic caps ±20%,
     electrolytics ±20%, coils ±10%; β within 420-800; each coil's series resistance within
     its written range.
  3. The noise level (piece 1's `INZ` level and Rt663) against the noise voices.
- **Targets measured from the solo runs:** the pitch of the seven ringers (within 1%), the
  roll's re-strike period at the sale video's SPEED, and `voicecheck.py`'s loss (spectrum,
  smoothed decay, centroid, band envelopes, attack, onset-to-peak). The hum and whine bands are
  left out of the loss, **except for the TRIANGLE**, whose own partials sit at the whines'
  3.4 and 6.8 kHz: its spectrum is measured on each hit against the background just before it.
  If a simulated voice rings or leaks at those frequencies at rest (the whine may be a
  6.8 kHz tank, not the clock), that is reported as a finding, not suppressed.
- Tuned values are written back into the netlists with the drawn value in a comment, e.g.
  `C648 a b 3.47e-9 ; drawn 3.3n, +5% (tolerance 20%)`.
- If tolerances and trimmers can't reach a target, that's a finding for the user, not a
  reason to go further on the builder's own.
- **The metals (Task 7, after round 3).** They are noise, so their targets are not the pitched
  voices' band-passed decays. `voicecheck.py` measures each one's body instead: the signal
  high-passed at 1 kHz with the whines filtered out, as a 5 ms RMS; the body is that RMS's
  median over 10-30 ms. The targets are the body's -20 dB time and the first 8 ms's strike
  over the body (recordings: hi-hat 60 ms and +15 dB, CYMBAL 1 216 ms and +12 dB, CYMBAL 2
  317 ms and +22 dB). Everything is measured below 16 kHz, where the recordings' codec cuts
  off; the share of energy above 16 kHz is reported for the ear. The noise level doesn't
  shape the spectrum: the VCAs answer the noise linearly. It sets the noise body against the
  strike, so Rt663 (0.04 of its track) is set by that ratio, jointly for the three metals.
- The solver adds no junction capacitance, so each metal's transistors and the noise
  generator's carry explicit ones: Cob 5 pF and Cib 8 pF, from the BC183C sheets. Through the
  tank, the VCA's collector-base capacitance feeds back onto its base (the Miller effect),
  and that takes most of the hiss: energy above 16 kHz drops from 93 / 19 / 5 % to
  12 / 6 / 2 % (hi-hat / CYMBAL 1 / CYMBAL 2).
- CYMBAL 2's one by-ear departure: C670 drawn "0,047" (47 nF), taken as 0,47 (470 nF). The
  drawn value reaches at most 39 ms; no other single envelope part gets there.
- **The SNARE, TRIANGLE and ROLLING DRUM (Task 9, after round 7).** The SNARE is pitched with a
  noise part, so `voicecheck.py` measures both (`noise_body`): the tone's band-passed decay and
  pitch (from the first 100 ms, `peak_ms`: the whole file's window hides a 30 ms tone under the
  recording's tail) beside the metals' body measure, and `bands` prints tone against noise over
  the strike (0-8 ms) and the body (10-40 ms). Its weak attack is its noise body: the strike
  (the VCA switching on, an L dI/dt ring) matches the recording, but the body after it is 5-8 dB
  low against the hit's peak and the recording's, and the tone rang 18 dB too long behind it. The body over the strike is
  capped by the shared noise level (C625 and the diode's resistance set the noise current into
  the VCA's base, the base current sets the strike), so no in-tolerance part lifts it by more
  than about 2 dB. Tuned in tolerance: the tone's trimmer and C arm (224.8 Hz, -20 dB at 29 ms),
  the envelope trimmer (body 147 ms). The body was two options for the user: one departure (R647
  22K as 220K: the body's level, a narrower tank) or two (C625 6.8n as 12n and R649 10K as 22K:
  the strike, body and spectrum). The user picked the two (option B), applied and mirrored in
  noise.cir.
- The TRIANGLE's 3.4 kHz is Tr618, a twin-T oscillator with no trigger: once struck it runs on,
  as its drawing intends. Its DC point is an unstable equilibrium: a bare Circuit starts it
  10-20 ms after reset, while through VoiceBlock it stays put until struck. So the first hit
  after `prepare()` starts Tr618 from rest and its partials come out 0.5-0.9 dB under later
  hits', where Tr618 is already running (a real unit's runs from power-on); the tests measure
  the first hit. The recordings' steady
  3.4 / 6.8 kHz whines (3.6 kHz in the demo video's unit) may be it leaking, but the drawn path
  leaks about -120 dB re the hit against the whines' -66 dB, so the model doesn't reproduce them. The drawn tank (6.79 kHz) picks its second harmonic;
  with L604 and C656 +10% (6.17 kHz) and the coil's loss at its 200-ohm end, the fundamental
  leads by 2.3 dB (the recording's 3.0). No departure.
- The ROLLING DRUM, counted by hits (the noise burst with the tone strike; round 7, R38): in the
  recording a hit every 43.6 ms, 7-9 hits, the last at 307-351 ms, and halfway between hits a
  tone-only click. (Its events every 21.8 ms, first taken as the re-strike rate, alternate hit
  and click.) The drawn timer is lopsided (tn high about 3 ms a cycle), so it can't alternate;
  no value within tolerance gets the rate much slower than about 22 ms. By-ear departures
  (round 7): C684 drawn 47n, taken as 56n, and C683 drawn 47n, taken as 330n (option F): the
  timer runs about symmetrically, a hit at tn's rise and a tone-only click at its fall. The roll's length is set by Tr631, which SPEED's half biases near its
  threshold at the sale video's SPEED; the drawn R768 10K stops it at 88 ms (3 hits at option F's rate). By-ear
  departure: R768 drawn 10K (the number is also the rheostat Rt768's), taken as 1K; the last
  hit then lands at 354 ms. R764 150K, R764 112K and R901 1M reach the same length at that
  SPEED and differ only at others.

### Order of work and listening rounds

The twelve come in three groups, each with its own listening round, so the first sound
arrives early and a misreading of the shared shape is caught once:

1. **The six ringers** (one topology): BASS DRUM, TIMBALE 1, TIMBALE 2, BLOCK 1, BLOCK 2, CLAVE.
2. **The three metals:** CHARLESTON, CYMBAL 1, CYMBAL 2 (and the noise loading of `noise.cir`).
3. **SNARE, TRIANGLE, ROLLING DRUM.**

Each round: `voicecheck.py compare` and `bands` tables (ours vs the solo run), then
`voicecheck.py ab` WAVs, original then ours, three times, peak-matched. The user's words go
back to a cause in the circuit. The verdict of each round goes into this document.

Last, a **pattern round**: the sale video's transcribed bar through the whole machine, A/B
against the recording (`voicecheck.py abpair`). The balance between rows is unknown in the
recording, so the row levels are set by ear; if the circuit's balance within a row sounds
wrong, the user picks from A/B/C renders.

### Branch

`voices`, from `main` at 5051f61. The user says "Merge it" when all twelve are accepted. If
they'd rather land a group at a time, each group is a complete, tested state.

## Verification

`engine_tests`, all passing (delete the old exes before claiming a pass):

- **DC operating point of every voice:** each transistor's bias printed and checked plausible
  (the ringers' transistors active; the VCAs cut off at rest).
- **Each voice fires** on its trigger edge with its select switch pressed, and never with it
  released; the two voices of a pair fire together when both are pressed.
- **Ringers:** pitch within 1% of the solo run's (after tuning; reported before).
- **Tanks:** each coil's tank, prewarped, rings within 0.5% of 1/(2π√LC) at its drawn values.
- **Roll:** the re-strike period at SPEED 0.9046 within 5% of the recording's ~22 ms, and
  faster as SPEED turns up; the roll stops after its hold time.
- **Second outputs:** the SNARE's R651 path and the ROLLING DRUM's R743 path reach the bus.
- **Solver health:** no Newton iteration-cap hits and no `jump()` fallback commits (`capHits`)
  in any normal render.
- **Sleep:** a voice under -80 dB re 1 V stops solving and wakes on its next trigger; silence
  tests bounded by the measured leak.
- **Same at every rate:** each voice at 44.1, 48, 96 and 192 kHz, smoothed decay within 2%,
  1/3-octave bands within 0.5 dB up to 18 kHz.
- **Unchanged from piece 1:** block-size invariance (1, 7, 64, 512, 4096), no allocation in
  `process()`, the sequencer and trigger tests; the golden hash re-pinned.
- **CPU, reported:** all twelve voices sounding, and idle, at 48 kHz in Release, printed in
  times real time. No budget is asserted in this piece.
- **Done:** the user accepts every voice by ear, and the pattern round.

## Listening rounds

### Round 1, 2026-12-02: the six ringers, untuned

Drawn values, trimmers at mid-track (the CLAVE's R627 at 0.11, where it stops free-running).
The user: "they sound okay. the decay is what's off for most of them. the Clave is really off
in pitch and decay."

- Most decay too fast against the recordings (bass drum 45/62 ms to -20 dB, timbale 1 58/91,
  timbale 2 26/43, block 1 10/19). Cause to look at first: the emitter trimmers, which set
  each ringer's loop gain and so its decay; then tolerances.
- The CLAVE rings at 1.29 kHz against the recording's 2.3 kHz, and longer (41/12 ms). The
  netlist matches the schematic and the board; no trimmer or tolerance reaches 2.3 kHz. The
  user hears it as the clave, off, so it gets a by-ear departure: the smallest single-value
  change that a redraw slip could explain, written down with the drawn value.
- Found while building: the six ringers are twin-T oscillators (a C arm and an R arm, both
  from collector to base), not bridged-T as written above; output taken after the collector's
  coupling cap.

### Round 2, 2026-12-02: the six ringers, tuned

Each emitter trimmer was set for decay, with pitch held within 1% by in-tolerance parts. The
CLAVE's one by-ear departure: R631 drawn 56K, taken as 15K (R630's value, so its R arm is
equal like the other five), then tuned -5%. Decays are now measured band-passed around each
voice's pitch, because the recordings' hum had lengthened the broadband ones. The recordings'
pitches, re-measured: BLOCK 1 621 Hz, BLOCK 2 1158 Hz (not 570 and 1130). The user: "All
accepted." The six ringers are done.

### Round 3, 2026-12-02: the three metals, untuned

Drawn values, trimmers at mid-track, noise at the starting level (1e-8 A RMS), which
overdrives the VCAs (out peaks 8.2 / 5.6 / 3.1 V). Found while building: the noise enters at
each VCA diode's anode, not the base; R666 and R735 lie across the cymbals' tanks; CYMBAL 2's
output has a divider (R734, R733). The user: "hi-hat and cymbal1 are too hissy (high
frequencies are too loud). cymbal2 ain't even close with both high frequencies being too loud
and decay being way too short."

- Hiss, all three. Causes to look at, in order: the noise level (the VCAs are overdriven, and
  clipping spreads energy upward); the transistors' junction capacitances, which the solver
  leaves out (they would roll off the noise generator's and the VCAs' top end); then
  tolerances.
- CYMBAL 2's decay: at most 46 ms to -40 dB with its trimmer at 1M, against 288 ms recorded.
  C670 47n and R731 1M are the same on the drawing and the board, and there's no other
  discharge path. Since the user hears it as wrong, it gets a by-ear departure, like the
  CLAVE's.
- The user didn't mention CYMBAL 1's or the hi-hat's length.

### Round 4, 2026-12-02: the metals, tuned; the ringers re-rendered

After the solver's step fix, the junction capacitances, the noise level (Rt663 0.04) and
CYMBAL 2's departure (C670 taken as 0,47). Above 16 kHz: 1.4 / 2.8 / 0.5 % (hi-hat /
CYMBAL 1 / CYMBAL 2, from 93 / 19 / 6 %); centroid below 16 kHz 12.3k / 10.9k / 7.5k
against 7.3k / 7.4k / 7.0k. The user: "charleston and cymbal1 have too much high end.
cymbal2 sounds too quiet. everything else sounds good."

- The six ringers, re-rendered on the fixed solver: still accepted.
- The hi-hat and CYMBAL 1: too bright, below 16 kHz too. No in-tolerance move reaches the
  recordings, so they get by-ear departures.
- CYMBAL 2: too quiet. The A/B files are peak-matched, so the cause is in the sound's shape
  or spectrum (loudness against its own peak), not its gain; its strike over body already
  matches (+21.9 / +21.8 dB), so the cause is still to be found.

### Round 5, 2026-12-02: options for the hi-hat and CYMBAL 1

The references' centroids were pulled down by hum; above 1 kHz they are 11.1k / 9.7k. The
real gap is shape: ours piled up at the tank (12-17 kHz) and lacked 1-6 kHz. Three options
per voice, two values each: A, the tank into the midrange (dark); B, the tank above hearing
with a larger noise coupling cap (broadband, 4-5 % above 16 kHz); C, a lossy coil (between).
CYMBAL 2's body level was raised within tolerance (loudness -31.3 against -31.1 dB re
peak). The user: "none of them. B has a click that shouldn't be there, and the high frequency
content is gone when it should be there."

- The user, correcting: "it is the wrong kind actually. it's missing the high end." Read as:
  round 4 put too much into a peak at the tank (12-17 kHz), and A, B and C all take too
  much out of the region below 16 kHz; B also clicks. Next: match the recordings'
  1/3-octave shape across about 8-16 kHz with a broadened tank between round 4's and B's,
  no click.
- Re-measured over the strike and the body separately (the reference files carry 0.4 s of
  background after the hit), round 4's body was 7-12 dB low below 8 kHz (hi-hat) and 5-22 dB
  low (CYMBAL 1). B's click: with the tank at 53 kHz, the VCA switching on passes through
  the coil as one L·dI/dt pulse (0.6 ms, 0.5-4 kHz) instead of a 0.25 ms ring at the tank.
  Options D (tank about 13 / 10 kHz), E (about 11 kHz; CYMBAL 1's a six-value probe) and F
  (about 33 kHz: within 2 dB of the recordings from 1 to 16 kHz, 24 / 42 % above 16 kHz).
  The user: "F for both, but let's fix that click on both." F still clicks by ear, though
  the strike measure didn't show it.
- The click was mostly the solver's: the two backward-Euler samples at the trigger's
  falling edge damped F's 27-34 kHz tanks by about 15 dB (-12 / -8 dB re the hit). The fix:
  a step's two backward-Euler samples apply only to capacitors at a diode's nodes (where the
  doubling happens); tanks and other caps stay trapezoidal. Short sub-steps were tried and
  over-charged the envelopes. The gate's end now adds -35 / -33 dB. A smaller lean on the
  strike (5-9 dB toward 0.4-2.5 kHz) had a retune (F2). The user, between F1 (F as picked)
  and F2: "F1 for both." F plays the hi-hat and CYMBAL 1 about 21-22 dB quieter in the mix;
  the pattern round sets that. CYMBAL 1's body is 158 ms against 214; the trimmer reaches
  about 171, so 214 would take a third departure.
- CYMBAL 2: not commented on this round.

### Round 6, 2026-12-02: the metals with option F, and the ringers re-heard

The hi-hat and CYMBAL 1 as option F (two departures each, C622 held to its film
tolerance), CYMBAL 2 with its body raised in tolerance, the solver's diode-node step rule;
the six ringers re-rendered on it. The user: "All accepted." The metals and the ringers are
done. CYMBAL 1's short body (158 against 214 ms) and the metals' level in the mix stay as
they are; the pattern round sets the levels.

### Round 7, 2026-12-02: SNARE, TRIANGLE, ROLLING DRUM, untuned

Drawn values, trimmers at mid-track, junction caps on the noise/tank transistors. Found while
building: all three tones are twin-T; `out2` carries only the tone on the SNARE and ROLLING
DRUM; D623/R751 strike the roll's tone, not its envelope; Dw901/1 sits in the roll's hold
circuit (how long it lasts), not its astable (how fast), and its lug order is taken so the
roll lengthens as SPEED turns up, the only order that can reach the recording's whole-step
rolls (ruling R34; the drawing doesn't fix it). The SNARE's noise part is 30-50 dB under its
tone; the TRIANGLE's tank makes 6.9 kHz loudest, the recording's 3.4 kHz; the roll re-strikes
every 11 ms for 4 strikes, against about 22 ms over a whole step. The user:

1. "snare attack is weird and it rings when it shouldn't", then corrected: "weak", not
   "weird".
2. "triangle tuned too high and decay slightly too long."
3. "rollingdrum is not even close."

Tuned (Task 9): the SNARE's tone to 224.9 Hz and shortened; its weak attack was the noise
body, 5-8 dB low, which tolerance can't lift: the user picked option B (C625 12n, R649 22K,
two departures). The TRIANGLE's tank was sitting on the tone's second harmonic; moved within
tolerance, partials 3386 / 6764 Hz. The ROLLING DRUM re-strikes every 21.1 ms (recording
21.8) and rolls 18 strikes over about 355 ms, with one departure (R768 drawn 10K, taken as
1K; three other single values give the same roll at the recorded tempo). Then the user:
"rolling drum still don't sound good as it doesn't have enough noise. keep tuning that." The
noise between strikes rose from -45.0 to -41.7 dB in tolerance (recording -39.3); options
beyond tolerance (A: R741 22K; B: R741 22K and C675 12n) go to the user.

The user picked B, "but still sounds too fast and buzzy compared to the reference." Traced: the
recording has a second tone kick too (the timer's falling edge, 3.0 ms after a hit); the buzz
was a third event, Tr632 saturating. Option C (C683 back to its drawn 47n, C684 taken as 56n)
tamed it. The user: "apply C. still too fast. I think you're confusing the clicks between hits
as attacks." Right: measured by hits alone, the recording hits every 43.6 ms (above), ours
every 22.2 ms. Two options reach that rate, rendered and not applied: D (C684 taken as 120n: a
hit every 43.8 ms, 9 hits, nothing between) and E (R754 taken as 680K, C684 as 62n: a symmetric
timer, a hit every 43 ms with a tone-only click halfway, the recording's pattern). The user
asked to check the drawing for a misread first (2026-12-03). The scan at 600 dpi reads as the
netlist: R754 100K, C683 and C684 47nF, Rt768 in series with R753 on Tr624's side only. The
recording, event by event in three takes: an event every ~22 ms, alternating between a noise
burst (the noise up 2.5-6 dB, nothing after it) and a tone-only click with a second kick
2.5-4 ms later. A lopsided timer makes every cycle alike, so the real unit's timer runs about
symmetrically at ~44 ms: the unit differs from its drawing here. Option F was rendered: C683
taken as 330n, with C684 kept at 56n, one more value, the same alternation as E. The user
picked F (2026-12-03).

Audit (2026-12-03, the user: "let's check to make sure our code doesn't use band-aid fixes"):
seven findings, none an unmarked out-of-tolerance value. Fixed without changing the sound (the
golden hash held): the roll's test checks the recording's figures as known gaps rather than
its own output; the solver's steps are marked by the code that switches rather than guessed
from value changes; a `warp=` tank at or above half the sim rate is rejected, and L601's and
L603's notes say what is simulated (in the audible band the coil acts as k L, tied to 96 kHz);
the noise line's load parts come from the voices' netlists; the decay pins are labelled as
regression pins beside the recordings' figures; the snare and roll falling edges are held to
the metals' -25 dB; a missing netlist is an error. Left for later, since each changes the
sound: taking the warp off the hi-hat's and CYMBAL 1's above-band tanks, and oversampling.

### Round 8, 2026-12-03: SNARE (option B), TRIANGLE, ROLLING DRUM (option F)

The roll with option F applied hits every 42.1 ms (recording 43.6), 9 hits, the last at
340 ms, a tone-only click 55% of the way between hits; the suite checks the recording's rate
and hit count. The user: "All accepted". All twelve voices are accepted by ear.

### Round 9, 2026-12-03: the hi-hat's and CYMBAL 1's level

Task 10's whole-machine checks found the hi-hat about 36 dB and CYMBAL 1 about 41 dB too quiet
relative to the other voices (solo-run peaks re the SNARE; CYMBAL 1 also in the sale pattern,
where it was close to inaudible). Every listening round so far used peak-matched A/Bs, which
hide level. The cause was round 5's option F: its coils put each VCA's tank at 33-36 kHz,
above the band, where the coil is a 150-180 ohm load against 4-6 kohm drawn (-27 to -31 dB),
and its R368 / R663 departures and retune cut the VCA's drive (-8 dB). At drawn values the
level was right (within 4 dB). No variant kept F's flat body at the recording's level (19
families searched). Options, heard as level-true A/Bs (a SNARE hit then the metal, ours scaled
on its SNARE): A, every part in tolerance, no departure; B, the hi-hat with C621 at the
board's printed 2,2nF (a reading) and CYMBAL 1 with R663 drawn 1M taken as 1.195M (a by-ear
departure). The user: "B for both". Option F's departures are reverted. A test now holds each
metal's level re the SNARE to the recording's, so peak-matched listening can't hide it again.

### Round 10, 2026-12-03: the pattern round

The sale video's bars 5-6 against ours (`sale_bar1.txt`, SPEED at the video's 164.2 ms step,
every row level at 1), peak-matched over the whole bar; our onsets within 3 ms of the
recording's. Rows A, B, D and E sit within 1.5 dB of each other, as in the recording; CYMBAL 1's
8-15.5 kHz within about 1 dB (12 dB light before round 9); the CLAVE perhaps 4 dB quiet (its
band shared with the cymbal, so uncertain). The user: "Accepted". Row levels stay at the
drawing's, no per-row trim.

Found by the whole-machine checks (Task 10) and fixed at their cause: the solver's
pseudo-transient fallback stalled at the ghost of a fold (the roll's timer where its hold ends)
and stopped on a small step rather than a solved circuit, and the clock had committed an
unsettled sample about once a period below SPEED 0.9. `Machine::capHits()` now counts every
circuit; a SPEED sweep 0.3-1.0 holds it at 0.

## Calls made by the designer (open to correction)

- One netlist and solver per voice; the roll's re-strike circuit inside the ROLLING DRUM's.
- Trigger line as a source with the line's own impedance (1 k high, saturated low, open when
  released); a pair's mutual loading left out, measured once.
- The noise voices' input paths added to `noise.cir` as a fixed load.
- Each voice's mixing resistor to ground stands in for the row pot's wiper in its own netlist.
- C626 "2,2mF" read as 2.2 nF.
- Generic Ebers-Moll NPN with β 420-800 for BC173C/BC183C; coil series resistance chosen by the
  builder within a written range.
- Round 1 at drawn values with trimmers at mid-track; then trimmers, then tolerances.
- Pitch targets within 1%; hum and whine bands out of the loss, except the TRIANGLE's
  partials, measured against the background before each hit.
- Coils prewarped against the trapezoidal rule's pull at 96 kHz.
- The roll re-strikes faster as SPEED turns up.
- Three groups with a listening round each, then a pattern round.
- Sleep at -80 dB re 1 V, as on Def Box 110. No CPU budget asserted in this piece.
- The solver solves a source step's sample and the next one by backward Euler (Task 7). Under
  the trapezoidal rule, an envelope cap charged through a diode within one sample doubled on
  the next sample. The ringers' renders moved by -19 to -50 dB; their pitches didn't move, their
  band-passed decays by up to 0.3 ms. A select switch moving between open and closed is a step
  too. Since the audit (2026-12-03) the code that switches marks the step (a breakpoint), as
  SPICE does; the solver no longer guesses it from value changes.
- Transistor junction capacitances as explicit capacitors at datasheet values (Task 7).

## Left to the builder

- Transcribing each voice from the scan, including the trigger input networks, the
  CHARLESTON's output network, the TRIANGLE's envelope and the roll's re-strike gate, and
  settling every *(reading)* above.
- The coil series resistances, within a written range.
- The netlist names for reused part numbers.
- How `Voices` is laid out in code, and `voicesim`'s argument details.
- The order of tuning moves within a voice.
