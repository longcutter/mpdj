// MPDJ (2026-11-16): skip-back sampling, see mpdjSkipBack.h
#include "mpdjSkipBack.h"
#include "mpdjFeatures.h"

#include "fileManager.h"
#include "mpdjPrograms.h"
#include "mtStructs.h"

#include <atomic>
#include <stdio.h>
#include <string.h>
#include <optional>

namespace
{
constexpr uint32_t kRate = 44100, kSeconds = 60, kFrames = kRate * kSeconds;
int16_t s_ring[kFrames * 2]; // interleaved
std::atomic<uint32_t> s_write{ 0 }; // frames written in all (wraps the ring)
// the saved copy, as the file manager wants it (separate channels, kept until it's done)
int16_t s_left[kFrames], s_right[kFrames];
bool s_saving = false;
bool s_reloading = false; // saved into a slot: the samples are being reloaded
char s_msg[64];
char s_dir[] = "/Samples/SkipBack";
char s_name[32];
int s_slot = -1;
float s_seconds = 0;

constexpr int kThreshold = 100;            // ~ -50 dBFS
constexpr uint32_t kPre = kRate / 20;      // 50 ms before the first sound
constexpr uint32_t kPost = kRate / 5;      // 200 ms after the last
// MVP item 7 (2026-11-27: a lone click at -42 dBFS 23 s before the music set the start):
// the sound is the 50 ms windows whose RMS is within 30 dB of the loudest window's
constexpr uint32_t kWindow = kRate / 20;
constexpr double kWithin = 0.001; // 30 dB as a power ratio
} // namespace

void mpdjSkipBackPush(const int16_t* in, unsigned frames)
{
    static const bool on = mpdjOn(MpdjFeature::SkipBack);
    if (!on)
        return;
    uint32_t w = s_write.load(std::memory_order_relaxed);
    for (unsigned i = 0; i < frames; i++)
    {
        uint32_t at = (w + i) % kFrames;
        s_ring[2 * at] = in[2 * i];
        s_ring[2 * at + 1] = in[2 * i + 1];
    }
    s_write.store(w + frames, std::memory_order_release);
}

uint32_t mpdjSkipBackWritten()
{
    return s_write.load(std::memory_order_acquire);
}

bool mpdjSkipBackCopy(uint32_t from, uint32_t frames, int16_t* left, int16_t* right)
{
    uint32_t w = s_write.load(std::memory_order_acquire);
    // in the ring: written already, and not older than the ring minus half a second
    if ((int32_t)(w - (from + frames)) < 0 || w - from > kFrames - kRate / 2)
        return false;
    for (uint32_t i = 0; i < frames; i++)
    {
        uint32_t at = (from + i) % kFrames;
        left[i] = s_ring[2 * at];
        right[i] = s_ring[2 * at + 1];
    }
    return true;
}

bool mpdjSkipBackTrim(const int16_t* l, const int16_t* r, uint32_t frames, uint32_t* from, uint32_t* to)
{
    auto loud = [&](uint32_t i) { return abs(l[i]) >= kThreshold || abs(r[i]) >= kThreshold; };
    auto power = [&](uint32_t w) { // mean of the louder channel's square over window w
        uint32_t e = (w + 1) * kWindow < frames ? (w + 1) * kWindow : frames;
        double sum = 0;
        for (uint32_t i = w * kWindow; i < e; i++)
        {
            double x = l[i], y = r[i];
            sum += x * x > y * y ? x * x : y * y;
        }
        return sum / kWindow; // a short last window counts as padded with silence
    };
    uint32_t windows = (frames + kWindow - 1) / kWindow;
    double top = 0;
    for (uint32_t w = 0; w < windows; w++)
    {
        double p = power(w);
        top = p > top ? p : top;
    }
    if (top < (double)kThreshold * kThreshold / 16) // nothing near -50 dBFS: silence
        return false;
    double floor = top * kWithin;
    uint32_t first = 0, last = windows - 1;
    while (first < windows && power(first) < floor)
        first++;
    while (last > first && power(last) < floor)
        last--;
    // sample-accurate inside those windows (else the window's own edge)
    uint32_t ws = first * kWindow, we = (last + 1) * kWindow < frames ? (last + 1) * kWindow : frames;
    uint32_t a = ws, b = we;
    while (a < we && !loud(a))
        a++;
    if (a == we)
        a = ws;
    while (b > a && !loud(b - 1))
        b--;
    if (b == a)
        b = we;
    *from = a > kPre ? a - kPre : 0;
    *to = b + kPost < frames ? b + kPost : frames;
    return true;
}

const char* mpdjSkipBackSave()
{
    if (s_saving)
        return "Skip-back: still saving";
    uint32_t w = s_write.load(std::memory_order_acquire);
    // the last 59.5 s (the oldest half second may be overwritten while copying)
    uint32_t have = w < kFrames - kRate / 2 ? w : kFrames - kRate / 2;
    if (have == 0)
        return "Skip-back: no input yet";
    for (uint32_t i = 0; i < have; i++)
    {
        uint32_t at = (w - have + i) % kFrames;
        s_left[i] = s_ring[2 * at];
        s_right[i] = s_ring[2 * at + 1];
    }
    uint32_t from, to;
    if (!mpdjSkipBackTrim(s_left, s_right, have, &from, &to))
        return "Skip-back: nothing heard in the last minute";
    // the first empty program slot (none: only the file)
    s_slot = -1;
    for (int i = 0; i < kProgramSlots; i++)
        if (!mtProject.instrument[i].isActive && programType(i) == kProgramEmpty)
        {
            s_slot = i;
            break;
        }
    // a name not taken yet in the folder
    FileSystem* fs = newFileManager.getFileSystem();
    for (int n = 1; n < 1000; n++)
    {
        char path[96];
        snprintf(s_name, sizeof s_name, "Skip %03d", n);
        snprintf(path, sizeof path, "%s/%s.wav", s_dir, s_name);
        if (!fs->exists(path))
            break;
    }
    s_seconds = (to - from) / (float)kRate;
    std::optional<int8_t> slot;
    if (s_slot >= 0)
        slot = (int8_t)s_slot;
    if (!newFileManager.saveRecordedSound(s_dir, s_name, slot, s_left + from, s_right + from, to - from))
        return "Skip-back: busy, try again";
    s_saving = true;
    snprintf(s_msg, sizeof s_msg, "Skip-back: saving %.1f s", s_seconds);
    return s_msg;
}

bool mpdjReloadSamples()
{
    for (int i = 0; i < kSampleInstrumentsCount; i++)
        newFileManager.saveInstrumentStructToWorkspace(i); // only those marked changed
    return newFileManager.reloadSamplesFromWorkspace();
}

const char* mpdjSkipBackPoll()
{
    if (!s_saving)
        return nullptr;
    uint8_t st = newFileManager.getStatus();
    if (s_reloading)
    {
        // the slot's sound goes into sample memory (fix 2026-11-16); the screen on show
        // may take the End status, so anything but "reloading" means it's over
        if (st == fmReloadingSamples)
            return nullptr;
        if (st == fmReloadSamplesEnd || st >= fmError)
            newFileManager.clearStatus();
        s_reloading = false;
        s_saving = false;
        if (st >= fmError)
            snprintf(s_msg, sizeof s_msg, "%s saved, loading it failed", s_name);
        else
            snprintf(s_msg, sizeof s_msg, "%s (%.1f s) -> program %d", s_name, s_seconds, s_slot + 1);
        return s_msg;
    }
    if (st == fmSavingRecordedSound || st == fmSavingImportingRecordedSound)
        return nullptr; // still going
    // ended (the screen on show may have taken the End status already)
    if (st < fmError)
    {
        if (st == fmSaveRecordedSoundEnd)
            newFileManager.clearStatus();
        if (s_slot >= 0 && mpdjReloadSamples())
        {
            s_reloading = true;
            snprintf(s_msg, sizeof s_msg, "%s: loading into program %d", s_name, s_slot + 1);
            return s_msg;
        }
        s_saving = false;
        if (s_slot >= 0)
            snprintf(s_msg, sizeof s_msg, "%s (%.1f s) -> program %d", s_name, s_seconds, s_slot + 1);
        else
            snprintf(s_msg, sizeof s_msg, "%s (%.1f s) saved, no empty slot", s_name, s_seconds);
        return s_msg;
    }
    if (st >= fmError)
    {
        newFileManager.clearStatus();
        s_saving = false;
        return "Skip-back: saving failed";
    }
    return nullptr;
}
