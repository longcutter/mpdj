<p align="center"><img src="docs/mpdj-logo.png" alt="MPDJ" width="320"></p>

<p align="center"><b>A tracker that runs natively on the Akai MPC One+</b></p>

<p align="center">
  <img src="https://img.shields.io/badge/hardware-MPC%20One%2B-4a4a4a?style=flat-square" alt="Hardware: MPC One+">
  <img src="https://img.shields.io/badge/MPC%20firmware-2.14-4a4a4a?style=flat-square" alt="MPC firmware 2.14">
  <img src="https://img.shields.io/badge/release-v0.1-4a4a4a?style=flat-square" alt="Release: v0.1">
  <img src="https://img.shields.io/badge/price-free-4a4a4a?style=flat-square" alt="Free">
</p>

<p align="center">
  <a href="#status">Status</a> ·
  <a href="#roadmap">Roadmap</a> ·
  <a href="#requirements">Requirements</a> ·
  <a href="#build">Build</a> ·
  <a href="#install-and-run">Install</a> ·
  <a href="#license">License</a>
</p>

**MPDJ** (MPDJ Tracker) runs a tracker natively on the **Akai MPC One+**, in place of the MPC app. It is a port of [Polyend Tracker Community Edition](https://github.com/polyend/tracker-ce) to the MPC's Linux system: the tracker's sequencer, sample engine and screens, driven by the MPC's pads, Q-Link knobs, buttons, touchscreen and audio interface.

> **Unofficial and free.** MPDJ is a hobby project. It is not made, endorsed or supported by Polyend, Akai Professional or inMusic. "Polyend" and "Polyend Tracker" are Polyend's trademarks; "MPC" and "Akai Professional" belong to inMusic Brands. MPDJ is free and will never be sold (see [License](#license)).

<table>
  <tr>
    <td width="50%"><img src="docs/images/pattern.png" alt="Pattern screen in the six-column view"></td>
    <td width="50%"><img src="docs/images/pad-assign.png" alt="Pad Assign screen"></td>
  </tr>
  <tr>
    <td align="center"><sub>The Pattern screen: note, program, volume, micromove and two effects per track</sub></td>
    <td align="center"><sub>Pad Assign: each pad's program, track, mode, choke group and color</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/slicing.png" alt="Slicing a drum loop on the Sample Playback screen"></td>
    <td width="50%"><img src="docs/images/track-mute.png" alt="Track Mute screen"></td>
  </tr>
  <tr>
    <td align="center"><sub>Manual slicing: a keys phrase sliced on the pads while it plays</sub></td>
    <td align="center"><sub>Track Mute: 16 tracks on the 16 pads</sub></td>
  </tr>
</table>

<sub>Screenshots from MPDJ's own renderer at the MPC's 1280x800 resolution, with the MPDJ Kit and a keys phrase.</sub>

## Status

**v0.1** is the first release: you can make a whole track inside the machine, start to finish, without a computer. It's early, and in active development. On an MPC One+ MPDJ:

- boots the tracker full screen (1280x800, the Tracker's UI scaled up), on the MPC's own sound card at 44.1 kHz with ~7 ms round trip
- plays and edits patterns and songs, loads and plays samples from the SD card (including long streamed ones), takes audio from the MPC's inputs
- has 64 program slots (sample or MIDI) and 16 equal tracks, each with its own sample voice
- plays MPC-style pads: 4 banks of 16 pads, each mapped to a program and a track, velocity-sensitive with pad lights and colors; live and step recording, OVER DUB, ERASE + pad, Note Repeat, 16 Levels, Notes mode, Full Level, timing correct, choke groups, STEP SEQ
- has its own screens for Pad Assign and Track Mute, MPC-style slicing (manual, auto, evenly, by beats) with a slice layer on the pads, Loop Sync, kits (load and save a bank's sounds and pad settings), global swing and a six-column Pattern view
- maps the MPC's controls: transport and mode buttons with LEDs, the four Q-Links (QL1 left / right, QL2 up / down, QL3 / QL4 their fine twins or the value; on waveform screens they pick, move and zoom the sample points), the main encoder and the touchscreen
- monitors its inputs (Q-Link mode 4: monitor on / off / auto, level, delay and reverb sends) and records a take while the pattern plays: hold SAMPLER and press PLAY START, the take starts on the next pattern start, lands on its own track in time, one loop by default
- renders and exports: the Song or a pattern as a stereo WAV, stems per track (after the Track Mixer fader) plus delay and reverb, Render Selection and Bounce
- has a Turing Machine and a Drum Grid that preview on their tracks before you switch Write on, skip-back (the last minute of the input saved as a sample), and pad capture
- starts at power-on in place of the MPC app if you like, with a System menu (+ and - held) to restart, switch to the MPC app or power off

What's next: see the [Roadmap](#roadmap).

MPDJ saves projects in its own format. Tracker and Tracker+ projects can be opened (a one-way import: samples go to program slots 1-48, MIDI instruments to 49-64), but projects saved by MPDJ don't open on a Tracker.

Polyend's factory synth engines are closed binaries for the Tracker's chip and are not part of MPDJ.

## Roadmap

MPDJ is built in small versions, each tested on the MPC before it's released. The first goal is simple: make a whole track on the MPC, start to finish, without a computer.

**v0.1: a whole track on the MPC** (released)
- Rendering and export that work: Song as a stereo WAV, Song stems, patterns, Bounce
- Play guitar or a synth through the MPC's inputs over the pattern, and record a take while the pattern plays (one loop by default; the take lands on its own track, in time)
- A cleaner Q-Link layout: QL1 always moves left and right, QL2 up and down, QL3 / QL4 their fine-step twins
- Delete files from the SD card on the MPC itself
- A step's volume relative to its program's volume, so Program Parameters' Volume turns down every note
- Fixes from testing (skip-back trim, PROGRAM EDIT pages, Turing and Drum Grid preview before writing, STOP as a panic button)
- The first tagged release with a ready-built binary

**v1: smoother day to day**
- Pads behave the same on every screen
- Touch that selects without jumping around; more lists and sliders by touch
- Turing Machine and Drum Grid laid out around their settings lists
- More recording tools: a recording strip, loop takes

**v2: new sequencing and sound tools**
- Step speed: play a step at ¼, ½, 1, 2 or 4 times speed, forward, reversed or either, or let the dice pick
- FX Chance (another effect applies some of the time) and an Echo step effect
- Reverb and more effects in the Sample Editor

**v3: synths**
- Open-source synth engines as a new kind of program, MIDI out and USB keyboards

**v4: chords and effects**
- Chord mode on the pads
- Insert effects and SP-404-style performance effects: tape, glitch, granular

**Later:** amp models for guitar, printing through external pedals, USB audio to a computer, sideloads (separate programs started from MPDJ), generative sequencers, visualizers and color schemes.

The order can change as testing shows what matters most. Ideas are welcome in [Discussions](../../discussions).

## Requirements

- An Akai MPC One+ on MPC firmware 2.14 with SSH access (a community SSH mod). Other MPC models are untested
- A computer to copy files over SSH (macOS or Linux; also to build MPDJ, if you don't use a release binary)
- An SD card in the MPC for samples and projects

Running MPDJ stops the MPC app while it runs and doesn't change the MPC's system partition; restarting the MPC app (or the MPC) brings everything back. Still, modifying your MPC is at your own risk and may affect its warranty.

What we've learned about the MPC One+'s hardware and system while building MPDJ (audio latency, the controller's MIDI and LED maps, display, USB and more) is written up separately for anyone hacking on MPCs: [MPC Linux notes](https://github.com/longcutter/mpc-linux-notes).

## Build

MPDJ cross-compiles for 32-bit ARM Linux with [zig](https://ziglang.org/) as the C/C++ toolchain:

```
pip3 install ziglang
make -C platforms/mpc -j4 strip
```

The binary is `platforms/mpc/build/tracker-mpc`.

## Install and run

Download `tracker-mpc` from the [latest release](../../releases/latest) (or build it, above) and check it against the sha256 on the release page: `shasum -a 256 tracker-mpc`. Then, assuming the MPC answers to `ssh mpc`:

```
ssh mpc 'mkdir -p /media/az01-internal/mpdj "/media/MPC SDC/MPDJ"'
scp tracker-mpc mpc:/media/az01-internal/mpdj/tracker-mpc
ssh mpc 'chmod +x /media/az01-internal/mpdj/tracker-mpc'
```

**Try it once:** stop the MPC app and run MPDJ from the terminal. Ctrl+C quits; `ssh mpc 'systemctl start inmusic-mpc'` brings the MPC app back.

```
ssh mpc 'systemctl stop inmusic-mpc'
ssh -t mpc 'cd /media/az01-internal/mpdj && ./tracker-mpc'
```

**Start MPDJ at power-on** (optional): copy the startup script over and install it. The MPC shows its own splash for a few seconds, then MPDJ takes over. If MPDJ fails to start three times in a row, or crashes, the MPC app starts instead.

```
scp platforms/mpc/boot/mpdj-install.sh mpc:/media/az01-internal/mpdj/
ssh mpc 'sh /media/az01-internal/mpdj/mpdj-install.sh install'
```

While MPDJ runs, hold **+** and **-** together for about a second to open the System menu: restart MPDJ, switch to the MPC app, power off, or choose what starts at power-on. `sh mpdj-install.sh uninstall` puts the MPC's own start-up back; `status` shows what's installed.

To update MPDJ later: `ssh mpc 'systemctl stop mpdj'`, copy the new `tracker-mpc` over as above, then `ssh mpc reboot`.

MPDJ's files (samples, projects, exports) live in `MPDJ` on the SD card.

## Repository

- `mpc-port` (default branch): MPDJ. The MPC platform layer is in `platforms/mpc/`; changes to the shared tracker code are kept small and marked `MPDJ` or `PLATFORM_MPC`
- `main`: Polyend's Tracker CE as forked; upstream changes are reviewed and merged into `mpc-port` by hand
- Polyend's original README and changelog: [`docs/README-tracker-ce.md`](docs/README-tracker-ce.md), [`docs/CHANGELOG-tracker-ce.md`](docs/CHANGELOG-tracker-ce.md); the Tracker CE developer docs are in `docs/`

## Feedback and contributing

Found a bug? Open an [issue](../../issues/new/choose) with the bug template. Questions, ideas and show-and-tell go to [Discussions](../../discussions). MPDJ is a one-person hobby project, so replies can take a while; see [`CONTRIBUTING.md`](CONTRIBUTING.md) before opening a pull request.

## License

MPDJ is a derivative of Polyend Tracker Community Edition and follows its [`LICENSE`](LICENSE): MIT, with a restriction on selling the complete Tracker application or a port of it. That's why MPDJ is free and will stay free. Making and selling music with it is fine.

- Individual parts (drivers, DSP, the MPC platform layer) can be reused in other projects under the MIT terms, as the license allows
- MPDJ's own additions are released under the MIT License as well
- Third-party components and credits: [`NOTICE.md`](NOTICE.md)
- Separate programs that MPDJ can start ("sideloads") keep their own licenses and are not part of MPDJ's code
