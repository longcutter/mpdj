// MPDJ (MVP item 3): takes recorded while the pattern plays, see mpdjTake.h
#include "mpdjTake.h"
#include "mpdjSkipBack.h"

#include "fileManager.h"
#include "mpdjPrograms.h"
#include "mpdjTracks.h"
#include "mtConfig.h"
#include "mtSequencer.h"
#include "mtStructs.h"
#include "core/interface.h"
#include "patternEditor/patternEditor.h"

#include <atomic>
#include <optional>
#include <stdio.h>
#include <stdlib.h>

namespace
{
constexpr uint32_t kRate = 44100;
constexpr uint32_t kMaxFrames = kRate * 59; // the skip-back ring keeps 60 s
int16_t s_left[kMaxFrames], s_right[kMaxFrames];

// audio thread -> UI: pattern starts (the ring position of the block that played row 1)
std::atomic<uint32_t> s_loopCount{ 0 }, s_loopFrame{ 0 };
bool s_prevPlay = false;
uint8_t s_prevPos = 0;

enum class State : uint8_t { Idle, Armed, Recording, Waiting, Saving, Reloading };
State s_state = State::Idle;
uint32_t s_seenLoops = 0;  // s_loopCount when the last loop start was handled
uint32_t s_from = 0, s_to = 0; // ring frames of the take
int s_loopsLeft = 0;           // 0 = until STOP
int s_slot = -1, s_track = -1;
char s_name[32];
char s_msg[80];
char s_dir[] = "/Samples/Takes";

bool traceOn()
{
    static bool on = getenv("MPDJ_TAKE_TRACE") != nullptr;
    return on;
}

uint32_t latencyFrames()
{
    // the measured round trip on Mike's One+ (output -> input, 3 periods of 128 with
    // the input open); MPDJ_TAKE_LATENCY overrides (0 under QEMU's WAV output)
    static int v = [] {
        const char* e = getenv("MPDJ_TAKE_LATENCY");
        return e && *e ? atoi(e) : 297;
    }();
    return (uint32_t)(v < 0 ? 0 : v);
}

int loopsFor(uint8_t setting)
{
    static const int kLoops[] = { 1, 2, 4, 0 };
    return kLoops[setting < 4 ? setting : 0];
}

const char* lengthName(uint8_t setting)
{
    static const char* const kNames[] = { "1 loop", "2 loops", "4 loops", "until STOP" };
    return kNames[setting < 4 ? setting : 0];
}

// the first track with no notes in the pattern (-1 if none)
int firstEmptyTrack()
{
    Sequencer::strPattern* pt = sequencer.getPatternToUI();
    for (int t = 0; t < kAllTracks; t++)
    {
        bool empty = true;
        for (int r = 0; r <= pt->track[0].length && empty; r++)
            empty = pt->track[t].step[r].note == Sequencer::STEP_NOTE_EMPTY;
        if (empty)
            return t;
    }
    return -1;
}

const char* cancel(const char* why)
{
    s_state = State::Idle;
    snprintf(s_msg, sizeof s_msg, "Take cancelled (%s)", why);
    return s_msg;
}

// copy the take out of the ring and start the save
const char* startSave()
{
    uint32_t frames = s_to - s_from;
    if (frames > kMaxFrames)
        frames = kMaxFrames;
    if (!mpdjSkipBackCopy(s_from, frames, s_left, s_right))
        return cancel("the input ring moved on");
    // Config > General > Line in channel: Mono L / Mono R put that side on both
    uint8_t type = mtConfig.general.lineInOutType;
    int16_t* l = type == 2 ? s_right : s_left;
    int16_t* r = type == 1 ? s_left : s_right;

    s_slot = -1;
    for (int i = 0; i < kProgramSlots; i++)
        if (!mtProject.instrument[i].isActive && programType(i) == kProgramEmpty)
        {
            s_slot = i;
            break;
        }
    FileSystem* fs = newFileManager.getFileSystem();
    for (int n = 1; n < 1000; n++)
    {
        char path[96];
        snprintf(s_name, sizeof s_name, "Take %03d", n);
        snprintf(path, sizeof path, "%s/%s.wav", s_dir, s_name);
        if (!fs->exists(path))
            break;
    }
    std::optional<int8_t> slot;
    if (s_slot >= 0)
        slot = (int8_t)s_slot;
    if (!newFileManager.saveRecordedSound(s_dir, s_name, slot, l, r, frames))
        return nullptr; // the file manager is busy: try again on the next poll
    s_state = State::Saving;
    snprintf(s_msg, sizeof s_msg, "Take: saving %.1f s", frames / (float)kRate);
    return s_msg;
}

// the take's note on row 1 of the chosen track
const char* place()
{
    s_state = State::Idle;
    float secs = (s_to - s_from) / (float)kRate;
    if (s_slot < 0)
    {
        snprintf(s_msg, sizeof s_msg, "%s (%.1f s) saved, no empty program slot", s_name, secs);
        return s_msg;
    }
    int track = s_track >= 0 ? s_track : firstEmptyTrack();
    if (track < 0)
    {
        snprintf(s_msg, sizeof s_msg, "%s -> program %d (no empty track)", s_name, s_slot + 1);
        return s_msg;
    }
    newFileManager.storePatternUndoRevision();
    auto& step = sequencer.getPatternToUI()->track[track].step[0];
    step.note = Sequencer::STEP_NOTE_DEFAULT;
    step.instrument = (uint8_t)s_slot;
    step.volume = -1;
    step.micromove = -1;
    newFileManager.setActualPatternStructChanged();
    if (mtInterface.isPatternScreenActive())
        patternEditor.refreshPattern();
    snprintf(s_msg, sizeof s_msg, "%s (%.1f s) -> program %d, track %d", s_name, secs, s_slot + 1, track + 1);
    return s_msg;
}
} // namespace

void mpdjTakeSpan(uint32_t loopStart, uint32_t loopEnd, uint32_t latency, uint32_t* from, uint32_t* to)
{
    *from = loopStart + latency;
    *to = loopEnd + latency;
}

void mpdjTakeAudioBlock(uint32_t inputFrame)
{
    bool play = sequencer.isPlay();
    uint8_t pos = sequencer.getActualPos();
    // a pattern start: playback starting, or the playhead jumping back (row 1, or the
    // start of a looped selection)
    if (play && (!s_prevPlay || pos < s_prevPos))
    {
        s_loopFrame.store(inputFrame, std::memory_order_relaxed);
        s_loopCount.fetch_add(1, std::memory_order_release);
    }
    s_prevPlay = play;
    s_prevPos = pos;
}

bool mpdjTakeActive()
{
    return s_state == State::Armed || s_state == State::Recording;
}

const char* mpdjTakeArm()
{
    if (s_state == State::Armed || s_state == State::Recording)
        return cancel("SAMPLER + PLAY START again");
    if (s_state != State::Idle)
        return "Take: still saving the last one";
    if (!mpdjSkipBackWritten())
        return "Take: no input (is the input on?)";
    s_loopsLeft = loopsFor(mtConfig.general.takeLength);
    s_track = mtConfig.general.takeTrack == 1 ? patternEditor.trackerPattern.actualTrack : -1;
    s_seenLoops = s_loopCount.load(std::memory_order_acquire);
    s_state = State::Armed;
    if (!sequencer.isPlay())
    {
        if (mtInterface.isSongScreenActive())
            sequencer.playSong();
        else
            sequencer.mpdjCountInThenPlay(); // Config > Metronome > Pre-roll, as live REC
        snprintf(s_msg, sizeof s_msg, "Take: %s (%s)", sequencer.mpdjCountingIn() ? "counting in" : "recording",
                 lengthName(mtConfig.general.takeLength));
    }
    else
        snprintf(s_msg, sizeof s_msg, "Take: starts at the next loop (%s)", lengthName(mtConfig.general.takeLength));
    return s_msg;
}

const char* mpdjTakePoll()
{
    uint32_t loops = s_loopCount.load(std::memory_order_acquire);
    bool newLoop = loops != s_seenLoops;
    uint32_t loopFrame = s_loopFrame.load(std::memory_order_relaxed);
    if (newLoop)
        s_seenLoops = loops;
    switch (s_state)
    {
        case State::Idle: return nullptr;
        case State::Armed:
            if (!sequencer.isPlay() && !sequencer.mpdjCountingIn())
                return cancel("stopped before it started");
            if (!newLoop)
                return nullptr;
            mpdjTakeSpan(loopFrame, loopFrame, latencyFrames(), &s_from, &s_to);
            s_state = State::Recording;
            if (traceOn())
                printf("take: start at frame %u (%s)\n", (unsigned)s_from, lengthName(mtConfig.general.takeLength));
            return "Take: recording";
        case State::Recording:
        {
            uint32_t now = mpdjSkipBackWritten();
            if (!sequencer.isPlay())
            {
                if (s_loopsLeft != 0)
                    return cancel("STOP");
                s_to = now + latencyFrames(); // until STOP
                s_state = State::Waiting;
                return nullptr;
            }
            // signed: the take starts a round trip after its pattern start, so for the
            // first few blocks "now" is still before s_from (fix 2026-11-28: unsigned, that
            // read as 4 billion frames and every take ran to the 59 s cap)
            if ((int32_t)(now - s_from) >= (int32_t)kMaxFrames)
            {
                s_to = s_from + kMaxFrames; // 59 s at most
                s_state = State::Waiting;
                return nullptr;
            }
            if (newLoop && traceOn())
                printf("take: pattern start at frame %u, %d loop(s) left\n", (unsigned)loopFrame, s_loopsLeft - 1);
            if (newLoop && s_loopsLeft > 0 && --s_loopsLeft == 0)
            {
                uint32_t from;
                mpdjTakeSpan(loopFrame, loopFrame, latencyFrames(), &from, &s_to);
                s_state = State::Waiting;
            }
            return nullptr;
        }
        case State::Waiting:
            if ((int32_t)(mpdjSkipBackWritten() - s_to) < 0)
                return nullptr; // the last of it hasn't come in yet
            return startSave();
        case State::Saving:
        {
            uint8_t st = newFileManager.getStatus();
            if (st == fmSavingRecordedSound || st == fmSavingImportingRecordedSound)
                return nullptr;
            if (st >= fmError)
            {
                newFileManager.clearStatus();
                s_state = State::Idle;
                return "Take: saving failed";
            }
            if (st == fmSaveRecordedSoundEnd)
                newFileManager.clearStatus();
            if (s_slot >= 0 && mpdjReloadSamples())
            {
                s_state = State::Reloading;
                return nullptr;
            }
            return place();
        }
        case State::Reloading:
        {
            uint8_t st = newFileManager.getStatus();
            if (st == fmReloadingSamples)
                return nullptr;
            if (st == fmReloadSamplesEnd || st >= fmError)
                newFileManager.clearStatus();
            if (st >= fmError)
            {
                s_state = State::Idle;
                snprintf(s_msg, sizeof s_msg, "%s saved, loading it failed", s_name);
                return s_msg;
            }
            return place();
        }
    }
    return nullptr;
}
