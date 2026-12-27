# MIDI Moth for the M-VAVE FM-1

By Mike Ruggirello.

Turns the FM-1 into a MIDI effects box. A sequence comes in on the 3.5 mm MIDI jack, goes through the effects, and
leaves over USB. There is also a side-scrolling game, Moth Run, where how you fly plays the effects.

![Moth Run](docs/img/card.png)

## What it does

Play a sequence into the FM-1 and it changes it on the way to your synth, so one loop keeps turning into something else.

- **Chance:** notes drop out, jump octaves or vary in loudness.
- **Stutter and repeats:** notes roll, climb and fill.
- **Harmony:** extra notes that stay in the key you choose.
- **Time and speed:** swing, jitter, drag, and speeds from 1/16 to four times.
- **Grains:** bits of your last notes sprayed back, or frozen.
- **Chaos:** one knob (MASTER) to make it all less predictable.
- **8 LFOs:** slow changes over as long as 512 beats.
- **Moth Run:** a side-scroller where your flying plays the effects.

It was made for a Korg Minilogue XD sequencing a Behringer Crave. Your settings can be saved, and the sequence stored in your sequencer is never touched.

## Before you install

- **You need a computer.** The effects come out of the USB port to a computer, and a DAW passes them on to your
  synth. Plugging a synth straight into the FM-1 does not work in this version.
- **Both flash chips are accepted in the code** (P25Q80 `0x856014` and UC25HQ80 `0xB36014`), though only one unit has
  been tried.
- **The FM-1's own synth is replaced** while this is installed. Save anything you want to keep first.
- **Flashing is at your own risk.** Tested on one FM-1: installed from M-VAVE's V15 and from Felucca 1.8.6, and
  taken back to V15.

## Hook-up

    sequencer MIDI OUT -> DIN to 3.5 mm MIDI adapter -> FM-1 MIDI IN
    FM-1 USB -> computer (DAW) -> synth

In the DAW, take MIDI from "MIDI Moth FM-1", monitor it, and send it to your synth. Clock arrives on the jack too, so
the effects follow your sequencer's tempo.

## Controls

K1 to K4 set the four values of the page on screen. SELECT steps through every page.

| Button | Page or action |
|---|---|
| FX | Chance: how often notes play, velocity, octave jumps |
| SEL | Stutter |
| ENV | Harmony |
| EDIT | Time: swing, jitter, drag, strum |
| ARP | Mono: gate, slide, harmony level |
| SEQ | Dynamics: accents, ghost notes, velocity |
| PLAY | Repeats: climb, hit chance, fills |
| HOME | Pitch: transpose, scale lock, downbeat octave |
| LFO | 8 LFOs (press again for the second page) |
| GLO | Speed, 1/16 to x4 (press again to toggle) |
| OCT- | Chaos |
| OCT+ | Moth Run |
| PRESETS (turn) | Grains. Turn again: right freezes, left goes live |
| ALGORITHM (turn) | Octave |
| MASTER | Chaos strength, once turned |
| REC | Tap: bypass. Hold 3 s: reset. Hold 3 s again, before changing anything: bring the settings back |
| SAVE | Store the settings |

The key (root and scale) is on the Key page, reached with SELECT. Harmony always stays in that key; scale lock pulls
the incoming notes into it too. A setting an LFO is moving shows its live value on its own page.

## Moth Run

Play a key to fly: low keys fly low. Lanterns charge an effect that then fades (stutter, harmony, octave, pluck,
ratchet, half time, grains, chaos), and D is a shield. Pillars knock notes out for a few beats. Fly high and notes
slide, fly low and they are clipped. Your saved settings are not changed.

## Going back

Install M-VAVE's own firmware again, or another one. If the FM-1 does not start, see
[the Firmware Hub's rescue page](https://thefirmwarehub.com/).

## Build

Clone with `git clone --recurse-submodules`. Then `tools/build.py midifx` (the firmware), `--host` (simulator), `--web` (browser). See [FM1-BASE.md](FM1-BASE.md) for the
toolchain. The app is in [midifx/](midifx/).

## Credits and licence

MPL-2.0. Built on [fm1-base](https://github.com/charlesvestal/fm1-base) by Charles Vestal and felucca-bsp, from
Felucca by Leo Kuroshita. Full list in [CREDITS.md](CREDITS.md); other parts and their licences in
[LICENSING.md](LICENSING.md).
