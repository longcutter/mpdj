// MPDJ (MVP item 5, Mike 2026-11-27): generator preview. While a generator's Write
// latch is off, the sequencer plays the generator's rows on its target track in
// place of the pattern's, without writing anything. MIT, see NOTICE.md (MPDJ additions).
#pragma once

#include "mtSequencer.h"

using MpdjStep = Sequencer::strPattern::strTrack::strStep;

// UI thread: the rows (Sequencer::MAXSTEP + 1 of them) to play on `track`
void mpdjPreviewSet(int track, const MpdjStep* steps);
void mpdjPreviewOff();
bool mpdjPreviewActive();
// audio thread: true = `out` holds the preview's row for this track
bool mpdjPreviewStep(int track, int pos, MpdjStep& out);
