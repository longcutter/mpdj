// MPDJ (MVP item 5, Mike 2026-11-27): generator preview. While a generator's Write
// latch is off, the sequencer plays the generator's rows on its tracks in place of
// the pattern's, without writing anything. MIT, see NOTICE.md (MPDJ additions).
#pragma once

#include "mtSequencer.h"

using MpdjStep = Sequencer::strPattern::strTrack::strStep;

// UI thread: fill mpdjPreviewRows(t) (Sequencer::MAXSTEP + 1 rows) for each track in
// the mask, then publish; the rows of the buffer being played are never touched
MpdjStep* mpdjPreviewRows(int track);
void mpdjPreviewPublish(uint16_t trackMask);
void mpdjPreviewSet(int track, const MpdjStep* steps); // one track: copy + publish
void mpdjPreviewOff();
bool mpdjPreviewActive();
// audio thread: true = `out` holds the preview's row for this track
bool mpdjPreviewStep(int track, int pos, MpdjStep& out);
