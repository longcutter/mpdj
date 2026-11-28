// MPDJ (MVP item 5): generator preview, see mpdjGenPreview.h
#include "mpdjGenPreview.h"

#include "mpdjTracks.h"

#include <atomic>
#include <string.h>

namespace
{
constexpr int kRows = Sequencer::MAXSTEP + 1;
// two buffers: the UI fills the one the audio thread isn't reading, then publishes it
MpdjStep s_buf[2][kAllTracks][kRows];
std::atomic<int> s_live{ -1 }; // buffer being played, -1 = off
std::atomic<uint32_t> s_mask{ 0 };

int fillBuffer() { return s_live.load() == 0 ? 1 : 0; }
} // namespace

MpdjStep* mpdjPreviewRows(int track)
{
    if (track < 0 || track >= kAllTracks)
        return nullptr;
    return s_buf[fillBuffer()][track];
}

void mpdjPreviewPublish(uint16_t trackMask)
{
    int b = fillBuffer();
    s_live.store(-1); // never a moment with the new mask on the old buffer
    s_mask.store(trackMask);
    s_live.store(b);
}

void mpdjPreviewSet(int track, const MpdjStep* steps)
{
    MpdjStep* rows = mpdjPreviewRows(track);
    if (!rows)
        return;
    memcpy(rows, steps, sizeof(MpdjStep) * kRows);
    mpdjPreviewPublish((uint16_t)(1u << track));
}

void mpdjPreviewOff()
{
    s_live.store(-1);
    s_mask.store(0);
}

bool mpdjPreviewActive() { return s_live.load() >= 0; }

bool mpdjPreviewStep(int track, int pos, MpdjStep& out)
{
    int b = s_live.load();
    if (b < 0 || track < 0 || track >= kAllTracks || pos < 0 || pos >= kRows || !(s_mask.load() >> track & 1))
        return false;
    memcpy(&out, &s_buf[b][track][pos], sizeof out);
    return true;
}
