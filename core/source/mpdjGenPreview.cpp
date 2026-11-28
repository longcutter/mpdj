// MPDJ (MVP item 5): generator preview, see mpdjGenPreview.h
#include "mpdjGenPreview.h"

#include <atomic>
#include <string.h>

namespace
{
constexpr int kRows = Sequencer::MAXSTEP + 1;
// two buffers: the UI fills the one the audio thread isn't reading, then publishes it
MpdjStep s_buf[2][kRows];
std::atomic<int> s_live{ -1 };  // buffer index being played, -1 = off
std::atomic<int> s_track{ -1 };
} // namespace

void mpdjPreviewSet(int track, const MpdjStep* steps)
{
    int next = s_live.load() == 0 ? 1 : 0;
    memcpy(s_buf[next], steps, sizeof s_buf[next]);
    s_track.store(track);
    s_live.store(next);
}

void mpdjPreviewOff()
{
    s_live.store(-1);
    s_track.store(-1);
}

bool mpdjPreviewActive() { return s_live.load() >= 0; }

bool mpdjPreviewStep(int track, int pos, MpdjStep& out)
{
    int b = s_live.load();
    if (b < 0 || track != s_track.load() || pos < 0 || pos >= kRows)
        return false;
    memcpy(&out, &s_buf[b][pos], sizeof out);
    return true;
}
