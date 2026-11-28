// MPDJ (MVP item 3, Mike 2026-11-27 / 28): record a take from the inputs while the
// pattern plays. SAMPLER held + PLAY START arms it (stopped: playback starts too);
// the take starts at the next pattern start and runs Config > General > Take length
// (1, 2 or 4 loops, or until STOP), lined up by the measured in-to-out delay. It is
// cut from the skip-back ring (mpdjSkipBack), saved as Samples/Takes/Take NNN.wav,
// loaded into the first empty program slot, and its note goes on row 1 of the first
// empty track (or the cursor's track, Config > General > Take goes to). Takes are dry.
// MIT, see NOTICE.md (MPDJ additions).
#pragma once

#include <stdint.h>

// audio thread, once per block after the engine rendered it: inputFrame = the skip-back
// ring's write position at the start of the block (its input lines up with the output)
void mpdjTakeAudioBlock(uint32_t inputFrame);
// UI: SAMPLER + PLAY START; returns the popup text
const char* mpdjTakeArm();
// UI, every poll: runs the take; returns a popup text when something happened
const char* mpdjTakePoll();
// armed or recording (input monitor Auto)
bool mpdjTakeActive();
// for the self-test: the frames a take keeps: [start + latency, end + latency)
void mpdjTakeSpan(uint32_t loopStart, uint32_t loopEnd, uint32_t latency, uint32_t* from, uint32_t* to);
