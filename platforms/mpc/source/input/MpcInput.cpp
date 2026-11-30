#include "mtMidi.h"
#include "mpdjLoopSync.h"
#include "MpcInput.h"

#include "PlatformImpl.h"
#include "sideload/Sideload.h"
#include "DisplayDriverImpl.h"
#include "eve/FbOutput.h"
#include "core/interfaceDefs.h"
#include "core/interface.h"
#include "display.h"
#include "list.h"
#include "paramValueList.h"
#include "songPlayerControl.h"
#include "turing/turing.h"
#include "mpdjSkipBack.h"
#include "mpdjTake.h"
#include "mpdjFeatures.h"
#include "mtConfig.h"
#include "mtAudioEngine.h"
#include "core/interfacePopups.h"
#include "SystemMenu.h"
#include "fileManager.h"
#include "mtSequencer.h"
#include "mtStructs.h"
#include "scales.h"
#include "configEditor/configMenuActions.h"
#include "mpdjPads.h"
#include "patternEditor/patternEditor.h"
#include "padAssign/padAssign.h"
#include "trackMute/trackMute.h"
#include "mpdjTracks.h"
#include "projectEditor/projectEditor.h"
#include "sampleImporter/sampleImporter.h"
#include "configEditor/configEditor.h"
#include "sampleEditor/sampleEditor.h"
#include "instrumentEditor/instrumentEditor.h"
#include "masterParams/masterParams.h"
#include "Recorder.h"
#include "samplePlayback/samplePlayback.h"
#include "songEditor/songEditor.h"

#include <algorithm>
#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sound/asound.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "mpdjQuick.h"

static_assert(sizeof(input_event) == 16, "armhf input_event should be 16 bytes");

namespace
{
const char* envStr(const char* name, const char* def)
{
    const char* v = getenv(name);
    return v && *v ? v : def;
}

bool envFlag(const char* name)
{
    const char* v = getenv(name);
    return v && *v && *v != '0';
}

// ---------------------------------------------------------------- control map
// MPC button note (channel 1) -> what it does. The agreed map lives in the
// project doc claude/mpdj-control-map.tsv; keep the two in step.
enum class Act : uint8_t
{
    Forward,     // press/release the Tracker+ button as-is
    Main,        // Pattern <-> Song
    SampleEdit,  // Sample Playback <-> Sample Editor
    Browse,      // Sample Loader; SHIFT = File
    NextSeq,     // next pattern (queued while playing); SHIFT = Performance (XYFX)
    Play,        // play from the playhead (Pattern screen: from the cursor row)
    PlayStart,   // play from the pattern start (restarts if playing)
    Stop,        // stop
    Minus,       // remove step (Tracker Backspace = Shift+Delete)
    Copy,        // copy; SHIFT+COPY (DELETE label) = remove the selected steps
    Undo,        // undo; SHIFT = redo (Pattern screen)
    TapTempo,    // tap tempo; SHIFT = lock / unlock the tempo
    EncoderPush, // Pattern screen: paste (Tracker Shift+Copy); elsewhere Enter (Mini middle)
    QLinkMode,   // Q-LINK: Q-Link modes 1 (navigate) > 2 (screen buttons 1-4) > 3 (5-8)
    PadGrid,     // 16 LEVELS: Pattern screen pads = pad map / the Tracker's 4x12 grid
    NoteRepeat,  // NOTE REPEAT: held = held pads retrigger; SHIFT = latch on / off (5b-7a)
    Tc,          // TC: timing correct on / off (quantized live REC vs micromoves)
    TrackMute,   // TRACK MUTE: the Track Mute screen (5e-1)
    FullLevel,   // FULL LEVEL: pads at the full-hit level, per project (5f-1)
    Overdub,     // OVER DUB: latch; live REC replaces and clears ahead (5f-2)
    StepSeq,     // STEP SEQ: x0x step sequencer on the Pattern screen (5f-4)
};

struct ButtonMap
{
    uint8_t mpcNote;
    Act act;
    int8_t trackerButton; // for Forward / Copy
    const char* name;
};

const ButtonMap kButtonMap[] = {
    { 49, Act::Forward, interfaceButtonShift, "SHIFT" },
    { 73, Act::Forward, interfaceButtonRec, "REC" },
    { 9, Act::Forward, interfaceButtonDelete, "ERASE" },
    { 54, Act::Forward, interfaceButtonInsert, "+" },
    { 55, Act::Minus, -1, "-" },
    { 122, Act::Copy, interfaceButtonCopy, "COPY" },
    { 123, Act::Forward, interfaceButtonConfig, "MENU" },
    { 2, Act::Forward, interfaceButtonParams, "PROGRAM EDIT" },  // again = Automation
    { 116, Act::Forward, interfaceButtonMaster, "TRACK MIX" },   // again = next page
    { 125, Act::Forward, interfaceButtonSampleRec, "SAMPLER" },
    { 52, Act::Main, -1, "MAIN" },
    { 6, Act::SampleEdit, -1, "SAMPLE EDIT" },
    { 50, Act::Browse, -1, "BROWSE" },
    { 42, Act::NextSeq, -1, "NEXT SEQ" },
    { 82, Act::Play, -1, "PLAY" },
    { 83, Act::PlayStart, -1, "PLAY START" },
    { 81, Act::Stop, -1, "STOP" },
    { 67, Act::Undo, -1, "UNDO" },
    { 53, Act::TapTempo, -1, "TAP TEMPO" },
    { 111, Act::EncoderPush, -1, "ENCODER PUSH" },
    { 0, Act::QLinkMode, -1, "Q-LINK" },
    { 40, Act::PadGrid, -1, "16 LEVELS" }, // for now (5b-3); later the chromatic mode
    { 11, Act::NoteRepeat, -1, "NOTE REPEAT" },
    { 12, Act::Tc, -1, "TC" },
    { 43, Act::TrackMute, -1, "TRACK MUTE" },
    { 39, Act::FullLevel, -1, "FULL LEVEL" },
    { 80, Act::Overdub, -1, "OVER DUB" },
    { 41, Act::StepSeq, -1, "STEP SEQ" },
    // Not mapped yet:
    //, STEP SEQ, TC, OVER DUB (pad work, milestone 5)
};

constexpr uint8_t kNoteBankA = 35, kNoteBankD = 38;
constexpr uint8_t kNoteShift = 49;
constexpr uint8_t kNoteNoteRepeat = 11;
constexpr uint8_t kNote16Levels = 40;
constexpr uint8_t kNoteProgramEdit = 2;
constexpr uint8_t kNoteCopy = 122;
constexpr uint8_t kNoteMain = 52;
constexpr uint8_t kNoteErase = 9;
constexpr uint8_t kNoteMenu = 123;
constexpr uint8_t kNoteSampler = 125;
constexpr uint8_t kNotePlayStart = 83;
constexpr uint8_t kNoteRec = 73, kNotePlay = 82;
MpcInput* s_input = nullptr; // for Config's Show visuals now

// MPC pad note (bank A layout) -> pad number 1..16 (1 = bottom left).
int padNumber(uint8_t note)
{
    static const uint8_t kPadNotes[16] = { 37, 36, 42, 82, 40, 38, 46, 44,
                                           48, 47, 45, 43, 49, 55, 51, 53 };
    for (int i = 0; i < 16; i++)
        if (kPadNotes[i] == note)
            return i + 1;
    return 0;
}

// Relative encoder value: 0x01-0x3F forward, 0x41-0x7F backward (two's complement).
int relSteps(uint8_t v)
{
    return v < 0x40 ? v : (int)v - 0x80;
}

constexpr uint8_t kCcMainEncoder = 100;
constexpr int kListJump = 5; // file lists: rows per Q-Link 2 step (Q-Link 4 = one row)
constexpr uint8_t kCcQLink1 = 16; // Q-Links 1-4 = CC 16-19, top to bottom

// Tracker+ screen buttons sit under 8 label boxes, y 423-478 of 480.
constexpr float kScreenButtonTop = 400.0f;
} // namespace

// ---------------------------------------------------------------- setup
void MpcInput::open(SwitchGroupImpl* b, SwitchGroupImpl* p, EncoderImpl* e, DisplayDriverImpl* d)
{
    if (const char* v = getenv("MPDJ_POINT_FINE_MS"))
        pointFineMs = (uint32_t)atoi(v);
    if (const char* v = getenv("MPDJ_POINT_FAST_MS"))
        pointFastMs = (uint32_t)atoi(v);
    buttons = b;
    pads = p;
    encoder = e;
    disp = d;
    fb = d ? &d->output() : nullptr;
    s_input = this;
    mpdjShowVisualsHook = [] {
        if (s_input)
            s_input->showVisuals();
    };
    trace = envFlag("MPDJ_INPUT_TRACE");
    qlinkDivider = atoi(envStr("MPDJ_QLINK_DIV", "4"));
    if (qlinkDivider < 1)
        qlinkDivider = 1;
    memset(padHeld, -1, sizeof padHeld);
    memset(enginePadHeld, -1, sizeof enginePadHeld);
    memset(erasePadHeld, -1, sizeof erasePadHeld);
    memset(buttonHeld, -1, sizeof buttonHeld);
    openMidi();
    openPadLeds();
    openTouch();
    parseQLinkLeds();
    setQLinkLeds();
    buttonLedsEnabled = envStr("MPDJ_BUTTON_LEDS", "1")[0] != '0';
    memset(ledSent, 0xFF, sizeof ledSent);
}

void MpcInput::close()
{
    qlinkMode = 0; // all Q-Link mode LEDs off
    setQLinkLeds();
    buttonLedsOff();
    padLedsOff();
    if (padLedFd >= 0)
        ::close(padLedFd);
    padLedFd = -1;
    if (midiFd >= 0)
        ::close(midiFd);
    if (touchFd >= 0)
        ::close(touchFd);
    midiFd = touchFd = -1;
}

void MpcInput::poll()
{
    pollMidi();
    pollTouch();
    pollSave();
    pollQLinks();
    pollInputMonitor();
    pollButtonLeds();
    pollTapHold();
    pollPlusMinus(platform.getTimer()->millis());
    pollFling(platform.getTimer()->millis());
    pollPowerButton();
    SystemMenu::poll(platform.getTimer()->millis());
    mpdjPadsPoll(); // Note Repeat hits to record (5b-7c)
    trackMute.syncQueued(); // Track Mute changes applied at the bar / pattern (5e-3)
    mpdjOverdubPoll();      // OVER DUB: erased rows -> save flag; pass ends with REC (5f-2)
    loopSyncPollAll(platform.getTimer()->millis()); // Loop Sync follows tempo / Tune (5g-6)
    pollLevels();
    pollPadLights();
    pollSaver();
    if (disp && disp->visuals().active())
    {
        // the meters' levels (the Master screen reads the same analyzers; it isn't on show)
        for (int t = 0; t < 16; t++)
        {
            float v = instrumentPlayer[t].getRMSValue();
            if (v >= 0.0f)
                disp->visuals().trackLevel[t].store(v);
        }
        for (int c = 0; c < 2; c++)
        {
            float v = engine.getDryMixRMS((uint8_t)c);
            if (v >= 0.0f)
                disp->visuals().masterLevel[c].store(v);
        }
    }
    if (const char* msg = mpdjTakePoll())
    {
        mtPopups.show(0, msg);
        if (trace)
            printf("input: %s\n", msg);
    }
    if (const char* msg = mpdjSkipBackPoll())
    {
        mtPopups.show(0, msg);
        if (trace)
            printf("input: %s\n", msg);
    }
    if (sideloadComboMs && mpcShift &&
        platform.getTimer()->millis() - sideloadComboMs >= Sideload::kComboHoldMs)
    {
        sideloadComboMs = 0;
        Sideload::request();
    }
}

// The screensaver (2026-11-16): after Config's time with no control touched, the
// display shows Visuals instead of the tracker's frame (and the backlight dims);
// MPDJ_SCREENSAVER_SECONDS sets the time in seconds (testing)
bool MpcInput::wake()
{
    lastInputMs = platform.getTimer()->millis();
    if (!saverOn)
        return false;
    saverOn = false;
    visualsOnDemand = false;
    if (disp)
    {
        disp->visuals().stop();
        disp->dim(false);
        disp->requestRedraw();
    }
    if (trace)
        printf("input: screensaver off\n");
    return true;
}

// Visuals on demand (2026-11-16, Mike): SHIFT+MENU or Config > Display > Show
// visuals now. The screensaver's kind at full brightness; the pads keep playing
// under it, any button, knob or touch ends it.
void MpcInput::showVisuals(int kind)
{
    if (!disp || saverOn || !mpdjOn(MpdjFeature::Visuals))
        return;
    saverOn = true;
    visualsOnDemand = true;
    if (kind < 0)
        kind = mtConfig.general.screensaverKind;
    disp->visuals().start(kind);
    if (trace)
        printf("input: visuals on demand (%s)\n", Visuals::name(kind));
}

void MpcInput::pollSaver()
{
    if (!mpdjOn(MpdjFeature::Screensaver))
        return;
    uint32_t now = platform.getTimer()->millis();
    if (!lastInputMs)
        lastInputMs = now;
    if (saverOn || !disp || !mtConfig.general.screensaver)
        return;
    static const uint32_t kMinutes[6] = { 1, 2, 5, 10, 15, 30 };
    uint32_t ms = kMinutes[mtConfig.general.screensaverTime < 6 ? mtConfig.general.screensaverTime : 2] * 60000u;
    if (const char* s = getenv("MPDJ_SCREENSAVER_SECONDS"))
        ms = (uint32_t)atoi(s) * 1000u;
    if (now - lastInputMs < ms)
        return;
    saverOn = true;
    disp->visuals().start(mtConfig.general.screensaverKind);
    if (mtConfig.general.screensaverDim)
        disp->dim(true);
    if (trace)
        printf("input: screensaver on (%s)\n", Visuals::name(mtConfig.general.screensaverKind));
}

void MpcInput::toggleMetronome()
{
    mtConfig.metronome.state = mtConfig.metronome.state ? 0 : 1;
    engine.setMetronomeGain(); // the first click at the set level, not full
    saveConfig();
    mtPopups.show(0, mtConfig.metronome.state ? "Metronome on" : "Metronome off");
    if (trace)
        printf("input: metronome %s\n", mtConfig.metronome.state ? "on" : "off");
}

void MpcInput::suspend()
{
    releaseQLinkButton();
    closeProgramPicker();
    for (int n = 0; n < 128; n++)
    {
        if (buttonHeld[n] >= 0)
            buttons->release(buttonHeld[n]);
        if (padHeld[n] >= 0)
            pads->release(padHeld[n]);
        if (enginePadHeld[n] >= 0)
            mpdjPadRelease(enginePadHeld[n]);
    }
    memset(padHeld, -1, sizeof padHeld);
    memset(enginePadHeld, -1, sizeof enginePadHeld);
    memset(erasePadHeld, -1, sizeof erasePadHeld);
    memset(buttonHeld, -1, sizeof buttonHeld);
    if (touchedButton >= 0)
        buttons->release(touchedButton);
    touchedButton = -1;
    releaseCoreShift();
    mpcShift = false;
    sideloadComboMs = 0;
    for (bool& t : qlinkTouched)
        t = false;
    int mode = qlinkMode;
    qlinkMode = 0; // Q-Link mode LEDs off
    setQLinkLeds();
    qlinkMode = mode;
    buttonLedsOff(); // a sideload gets a dark panel; poll() relights them after resume()
    padLedsOff();
    memset(noteDown, 0, sizeof noteDown);
    if (touchFd >= 0)
        ::close(touchFd);
    touchFd = -1;
    touching = wasTouching = false;
    runningStatus = dataCount = 0;
    inSysex = false;
}

void MpcInput::resume()
{
    runningStatus = dataCount = 0;
    inSysex = false;
    mpcShift = false;
    openTouch();
    setQLinkLeds();
    memset(ledSent, 0xFF, sizeof ledSent); // resend every button LED
    memset(padLedSent, 0xFF, sizeof padLedSent);
}

// SHIFT+BROWSE = SAVE (the MPC's printed shift label), from any screen.
// A project that has never been saved needs a name: that goes through the
// File screen's Save As (keyboard). Otherwise save in place here; the File
// screen normally finishes a save (fmSaveEnd) in its update(), so pollSave()
// does that part when the save was started from another screen.
void MpcInput::saveProject()
{
    if (savePending)
        return;
    bool needsName = (mtProject.values.projectNotSavedFlag & 2) ||
                     newFileManager.getCurrentProjectName()[0] == 0 ||
                     !newFileManager.projectExist(newFileManager.getCurrentProjectPath(),
                                                  newFileManager.getCurrentProjectName());
    if (needsName || mtInterface.isFileScreenActive())
    {
        if (!mtInterface.isFileScreenActive())
            tapButton(interfaceButtonFile, 1);
        if (mtInterface.isFileScreenActive())
        {
            projectEditor.afterSaveOperation = cProjectEditor::AfterSaveOperation::noOperationAfterSave;
            projectEditor.saveProject(); // Save As browser if it needs a name
        }
        return;
    }
    if (!newFileManager.saveProject())
    {
        mtPopups.show(0, "Busy - try SAVE again");
        return;
    }
    savePending = true;
    printf("input: saving project \"%s\"\n", newFileManager.getCurrentProjectName());
}

void MpcInput::pollSave()
{
    if (!savePending)
        return;
    uint8_t s = newFileManager.getStatus();
    if (s == fmSaveEnd)
        newFileManager.clearStatus();
    else if (s >= fmError)
    {
        newFileManager.clearStatus();
        savePending = false;
        mtPopups.show(0, "Save failed");
        printf("input: save failed (status %u)\n", s);
        return;
    }
    else if (s != fmIdle)
        return; // still saving
    // fmIdle here also covers a screen that took the end status first
    savePending = false;
    static char text[64];
    snprintf(text, sizeof text, "Saved %s", newFileManager.getCurrentProjectName());
    mtPopups.show(0, text);
    printf("input: project saved\n");
}

// SAMPLE EDIT / PROGRAM EDIT screens: hold SHIFT to pick the program. This
// holds the Tracker's Instr button as well, which opens its instrument list
// popup; the main encoder, Q-Link 4 (and Q-Links 1-2, pads) pick from it, and
// letting go of SHIFT closes it on the new program. Any other MPC button
// closes the list first, so SHIFT combos still work.
bool MpcInput::onProgramScreen()
{
    return mtInterface.isSamplePlayerScreenActive() || mtInterface.isSampleEditorScreenActive() ||
           mtInterface.isInstrumentParamsScreenActive();
}

void MpcInput::closeProgramPicker()
{
    if (!programPicker)
        return;
    programPicker = false;
    buttons->release(interfaceButtonInstr);
}

// ---------------------------------------------------------------- controller MIDI
void MpcInput::openMidi()
{
    const char* dev = envStr("MPDJ_MIDI_DEV", "/dev/snd/midiC0D0");
    int subdev = atoi(envStr("MPDJ_MIDI_SUBDEV", "1"));

    // Pick the subdevice the way alsa-lib does: state a preference on the
    // card's control device (kept open while the rawmidi device opens).
    char ctlPath[64] = "/dev/snd/controlC0";
    const char* c = strstr(dev, "midiC");
    if (c)
        snprintf(ctlPath, sizeof ctlPath, "/dev/snd/controlC%d", atoi(c + 5));
    int ctl = ::open(ctlPath, O_RDWR | O_CLOEXEC);
    if (ctl >= 0 && ioctl(ctl, SNDRV_CTL_IOCTL_RAWMIDI_PREFER_SUBDEVICE, &subdev) < 0)
        printf("input: prefer subdevice %d failed: %s\n", subdev, strerror(errno));

    // read-write: LEDs are lit by messages sent back on the same port
    midiFd = ::open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (midiFd < 0)
        midiFd = ::open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (midiFd >= 0)
    {
        snd_rawmidi_info info{};
        info.stream = SNDRV_RAWMIDI_STREAM_INPUT;
        if (ioctl(midiFd, SNDRV_RAWMIDI_IOCTL_INFO, &info) == 0)
        {
            printf("input: controller MIDI %s sub %u \"%s\"\n",
                   dev,
                   info.subdevice,
                   (const char*)info.subname);
            if (info.subdevice != (unsigned)subdev)
                printf("input: WARNING wanted subdevice %d (is the MPC app still running?)\n", subdev);
        }
        else
            printf("input: controller MIDI %s\n", dev);
    }
    else
        printf("input: can't open %s: %s (is the MPC app still running?)\n", dev, strerror(errno));
    if (ctl >= 0)
        ::close(ctl);
}

// ---------------------------------------------------------------- pad lights (5c-1)
// The pads' RGB LEDs take SysEx on the Public port (subdevice 0):
// F0 47 7F 56 65 00 04 <pad 0-15> <R> <G> <B> F7 (pad 0 = pad 1, bottom left).
// MPDJ_PAD_LEDS_DEV = a file to write it to instead (QEMU), MPDJ_PAD_LEDS=0 = off
void MpcInput::openPadLeds()
{
    memset(padLedSent, 0xFF, sizeof padLedSent);
    if (envStr("MPDJ_PAD_LEDS", "1")[0] == '0')
        return;
    if (const char* file = getenv("MPDJ_PAD_LEDS_DEV"))
    {
        padLedFd = ::open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        return;
    }
    const char* dev = envStr("MPDJ_MIDI_DEV", "/dev/snd/midiC0D0");
    if (strncmp(dev, "/dev/snd/midiC", 14) != 0)
        return; // a test FIFO: the SysEx would come back as input
    char ctlPath[64];
    snprintf(ctlPath, sizeof ctlPath, "/dev/snd/controlC%d", atoi(dev + 14));
    int subdev = 0; // Public
    int ctl = ::open(ctlPath, O_RDWR | O_CLOEXEC);
    if (ctl >= 0)
        ioctl(ctl, SNDRV_CTL_IOCTL_RAWMIDI_PREFER_SUBDEVICE, &subdev);
    padLedFd = ::open(dev, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (ctl >= 0)
        ::close(ctl);
    if (padLedFd < 0)
    {
        printf("input: pad lights: can't open %s (Public): %s\n", dev, strerror(errno));
        return;
    }
    // At power-on the controller is in Public mode: only PLAY reaches the
    // Private port. The MPC app switches it to Private mode at launch; when
    // MPDJ starts at boot the app is stopped before it does, so MPDJ sends the
    // switch itself (harmless when it's already Private). Confirmed by Mike
    // 2026-11-17 (the Studio Black doc lists 61 for its Private mode; the
    // One+ takes 65, as the MPC Live in TheKikGen's dump). MPDJ_PRIVATE_MODE=0 skips it
    if (envStr("MPDJ_PRIVATE_MODE", "1")[0] != '0')
    {
        const uint8_t m[] = { 0xF0, 0x47, 0x7F, 0x56, 0x62, 0x00, 0x01, 0x65, 0xF7 };
        if (write(padLedFd, m, sizeof m) == (ssize_t)sizeof m)
            printf("input: controller set to Private mode\n");
        else
            printf("input: Private mode SysEx failed: %s\n", strerror(errno));
    }
}

void MpcInput::setPadLed(int pad, uint8_t r, uint8_t g, uint8_t b)
{
    if (padLedFd < 0 || pad < 0 || pad > 15)
        return;
    if (padLedSent[pad][0] == r && padLedSent[pad][1] == g && padLedSent[pad][2] == b)
        return;
    uint8_t m[] = { 0xF0, 0x47, 0x7F, 0x56, 0x65, 0x00, 0x04, (uint8_t)pad, r, g, b, 0xF7 };
    if (write(padLedFd, m, sizeof m) == (ssize_t)sizeof m)
    {
        padLedSent[pad][0] = r;
        padLedSent[pad][1] = g;
        padLedSent[pad][2] = b;
    }
}

void MpcInput::padLedsOff()
{
    for (int pad = 0; pad < 16; pad++)
        setPadLed(pad, 0, 0, 0);
}

// Hold a pad on the Pattern screen's pad map (not in edit mode / REC) and turn
// the main encoder: that pad's color, Auto (its track's) -> 16 palette
// colors -> Auto (5c-2; saved in the project; Pad Assign sets it later too)
bool MpcInput::turnHeldPadColor(int steps)
{
    if (!mtInterface.isPatternScreenActive() || mpdjNotesOn() || mpdjLevelsOn() || padGrid ||
        patternEditor.editMode || sequencer.isRec() || lastEngineNote < 0 || enginePadHeld[lastEngineNote] < 0)
        return false;
    int pad = enginePadHeld[lastEngineNote];
    int c = padColorStep(padColor(pad), steps, true); // wraps
    setPadColor(pad, (uint8_t)c);
    newFileManager.setProjectStructChanged();
    static char msg[40]; // the popup keeps the pointer
    char name[4];
    padName(pad, name);
    snprintf(msg, sizeof msg, "%s color: %s", name, kPadColorNames[c]);
    mtPopups.show(0, msg);
    return true;
}

// Empty slot = dark; a program = its color, dim; played (held, or a note of
// that program on that track from a pad or the pattern) = brighter by its
// level (volume scale, 50 = a full hit), fading over kPadFlashMs
void MpcInput::pollPadLights()
{
    if (padLedFd < 0)
        return;
    uint32_t now = platform.getTimer()->millis();
    if (now - padLedPollMs < 10)
        return;
    padLedPollMs = now;
    constexpr uint32_t kPadFlashMs = 200;
    for (uint8_t t = 0; t < 16; t++)
    {
        MpdjTrackHit hit = mpdjLightsTrackHit(t);
        if (hit.count != trackHitCount[t])
        {
            trackHitCount[t] = hit.count;
            trackHitMs[t] = now;
            trackHitProgram[t] = hit.program;
            trackHitLevel[t] = hit.velocity;
            trackHitNote[t] = hit.note;
            trackHitSlice[t] = hit.slice;
        }
    }
    uint8_t setting = mtConfig.general.padLights; // 0 Off, 1 Dim, 2 Bright
    if (mtInterface.isTrackMuteScreenActive())
    {
        // Track Mute (5e-1): pad N = track N: playing tracks in their color,
        // brighter as they play; muted tracks dim red
        float base = setting == 1 ? 0.05f : 0.10f, top = setting == 1 ? 0.40f : 1.0f;
        static const uint8_t kMutedRed[3] = { 127, 0, 0 };
        for (int t = 0; t < 16; t++)
        {
            if (setting == 0)
            {
                setPadLed(t, 0, 0, 0);
                continue;
            }
            const uint8_t* c = kPadPalette[t];
            float k;
            // 5e-3: a queued change blinks between now and then (4 Hz)
            bool muted = trackMuteRef(t);
            if ((mpdjMutePending() & (1u << t)) && (now / 125) % 2)
                muted = !muted;
            if (muted)
            {
                c = kMutedRed;
                k = base;
            }
            else
            {
                float level = 0;
                if (trackHitCount[t] && now - trackHitMs[t] < kPadFlashMs)
                    level = trackHitLevel[t] / 50.0f * (1.0f - (now - trackHitMs[t]) / (float)kPadFlashMs);
                level = level > 1 ? 1 : level;
                k = base + (top - base) * (0.35f + 0.65f * level);
            }
            setPadLed(t, (uint8_t)(c[0] * k + 0.5f), (uint8_t)(c[1] * k + 0.5f), (uint8_t)(c[2] * k + 0.5f));
        }
        return;
    }
    if (mtInterface.isSamplePlayerScreenActive() && samplePlayback.mpdjSliceUi())
    {
        // Slice page (5g): the bank's 16 slices: dim white, the selected one brighter,
        // the playing one full; in Manual the pad that would add the next slice dim red
        float base = setting == 1 ? 0.05f : 0.10f, top = setting == 1 ? 0.40f : 1.0f;
        for (int n = 0; n < 16; n++)
        {
            int l = setting == 0 ? 0 : samplePlayback.mpdjPadLight(padBank * 16 + n);
            float k = l == 1 ? base : l == 2 ? base + (top - base) * 0.4f : l == 3 ? top : l == 4 ? base * 1.5f : 0;
            uint8_t w = (uint8_t)(127 * k + 0.5f);
            if (l == 4)
                setPadLed(n, w, 0, 0);
            else
                setPadLed(n, w, w, w);
        }
        return;
    }
    if (stepSeq && mtInterface.isPatternScreenActive())
    {
        // STEP SEQ (5f-4): the 16 rows of this page: the sound's color bright
        // where it has a hit, dim where empty, white on the playhead's row,
        // dark past the pattern's end
        float base = setting == 1 ? 0.05f : 0.10f, top = setting == 1 ? 0.40f : 1.0f;
        const strPadSlot* p = padSlot(mpdjStepSeqPad());
        int len = sequencer.getPatternToUI()->track[0].length;
        int head = sequencer.isPlay() ? sequencer.getActualPos() : -1;
        static const uint8_t kHead[3] = { 110, 110, 110 };
        for (int n = 0; n < 16; n++)
        {
            int row = padBank * 16 + n;
            if (setting == 0 || !p || row > len)
            {
                setPadLed(n, 0, 0, 0);
                continue;
            }
            const uint8_t* c = row == head ? kHead : padColorRgb(mpdjStepSeqPad(), p->track);
            float k = row == head ? top * 0.6f : mpdjStepSeqHas(row) ? top * 0.8f : base;
            setPadLed(n, (uint8_t)(c[0] * k + 0.5f), (uint8_t)(c[1] * k + 0.5f), (uint8_t)(c[2] * k + 0.5f));
        }
        return;
    }
    // 5d-1: the plain pad map on Pad Assign; also on every other screen whose pads play
    // the pad map (the Song screen since 2026-11-22; v1 item 1b: all of them)
    bool onAssign = mtInterface.isPadAssignScreenActive() || padMapElsewhere();
    bool show = setting != 0 && (mtInterface.isPatternScreenActive() || onAssign);
    float base = setting == 1 ? 0.05f : 0.10f, top = setting == 1 ? 0.40f : 1.0f;
    // Pad Assign shows the plain pad map; the other pad-map screens follow Notes mode (1c)
    bool plain = mtInterface.isPadAssignScreenActive();
    bool program = onProgramScreen() && !plain;
    bool notes = mpdjNotesOn() && !plain, levels = mpdjLevelsOn() && !plain;
    bool slices = mpdjSliceLayerOn() && !plain;
    if (notes && program)
        mpdjNotesProgram(mtProject.values.lastUsedInstrument);
    int rootPc = mtProject.values.padBoardRootNote % 12;
    static const uint8_t kRootRed[3] = { 127, 0, 0 };
    static const uint8_t kNoteWhite[3] = { 110, 110, 110 };
    for (int n = 0; n < 16; n++)
    {
        int pad = padBank * 16 + n;
        strPadSlot slot;
        uint8_t vel;
        bool have = plain ? (padSlot(pad) != nullptr) : mpdjPadLightSlot(pad, &slot, &vel);
        if (plain && have)
            slot = *padSlot(pad);
        if (!show || !have || slot.program == kPadNoProgram ||
            programType(slot.program) == kProgramEmpty)
        {
            setPadLed(n, 0, 0, 0);
            continue;
        }
        float level = 0; // 0..1 above the dim base
        strPadSlot held;
        uint8_t heldVel;
        uint8_t t = slot.track;
        // a pattern / repeat note flashes the pad that plays it: the pad map's
        // (program, track); in Notes mode also the same note (5c-3)
        bool flash = trackHitCount[t] && now - trackHitMs[t] < kPadFlashMs && trackHitProgram[t] == slot.program &&
                     !levels && (!notes || trackHitNote[t] == (uint8_t)slot.note);
        // the slice layer (5g fix, Mike 2026-11-15): only the slice that played: by its
        // Slice FX (Slice mode), else by its note (Beat Slice: note 24 + slice)
        if (flash && slices)
            flash = trackHitSlice[t] >= 0 ? trackHitSlice[t] == pad : trackHitNote[t] == (uint8_t)slot.note;
        if (mpdjPadHeldSlot(pad, &held, &heldVel))
            level = heldVel / 50.0f;
        else if (flash)
            level = trackHitLevel[t] / 50.0f * (1.0f - (now - trackHitMs[t]) / (float)kPadFlashMs);
        level = level > 1 ? 1 : level;
        float k = base + (top - base) * level;
        // Notes mode: roots red, the other notes white, not the pad's color;
        // 16 Levels: the source's track color (Mike 2026-11-14)
        // the slice layer: every pad in the source pad's color (Mike's test 2026-11-17)
        int colorPad = slices && mpdjSliceLayerPad() >= 0 ? mpdjSliceLayerPad() : pad;
        const uint8_t* c = notes ? kNoteWhite : levels ? kPadPalette[t & 15] : padColorRgb(colorPad, t);
        if (notes && slot.note >= 0 && slot.note % 12 == rootPc)
            c = kRootRed;
        if (levels && level == 0)
            k = base + (top - base) * 0.4f * (n + 1) / 16.0f; // 16 Levels: a ramp, pad 1 dimmest
        setPadLed(n, (uint8_t)(c[0] * k + 0.5f), (uint8_t)(c[1] * k + 0.5f), (uint8_t)(c[2] * k + 0.5f));
    }
    mpdjNotesProgram(-1);
}

void MpcInput::pollMidi()
{
    if (midiFd < 0)
        return;
    uint8_t buf[256];
    for (;;)
    {
        ssize_t n = read(midiFd, buf, sizeof buf);
        if (n <= 0)
            break;
        for (ssize_t i = 0; i < n; i++)
        {
            uint8_t b = buf[i];
            if (b >= 0xF8)
                continue; // real-time bytes can appear anywhere
            if (b == 0xF0)
            {
                inSysex = true;
                continue;
            }
            if (b == 0xF7)
            {
                inSysex = false;
                continue;
            }
            if (b & 0x80)
            {
                inSysex = false;
                runningStatus = b < 0xF0 ? b : 0;
                dataCount = 0;
                continue;
            }
            if (inSysex || !runningStatus)
                continue;
            data[dataCount++] = b;
            uint8_t type = runningStatus & 0xF0;
            int need = (type == 0xC0 || type == 0xD0) ? 1 : 2;
            if (dataCount == need)
            {
                onMidi(runningStatus, data[0], need > 1 ? data[1] : 0);
                dataCount = 0;
            }
        }
    }
}

void MpcInput::onMidi(uint8_t status, uint8_t d1, uint8_t d2)
{
    uint8_t type = status & 0xF0, ch = status & 0x0F;
    if (trace)
        printf("midi: %02X %02X %02X\n", status, d1, d2);

    bool noteOn = type == 0x90 && d2 > 0;
    bool noteOff = type == 0x80 || (type == 0x90 && d2 == 0);

    // the screensaver: pads wake it and still play; anything else only wakes it.
    // Visuals on demand stay up while the pads play.
    if (ch == 9)
    {
        if (visualsOnDemand && saverOn)
            lastInputMs = platform.getTimer()->millis();
        else
            wake();
    }
    else if (ch == 0)
    {
        if (noteOff && swallowNote[d1])
        {
            swallowNote[d1] = false;
            return;
        }
        // controls only: Q-Links (CC 16-19) and the main encoder (CC 100), not LED echoes
        bool knob = type == 0xB0 && (d1 == 100 || (d1 >= 16 && d1 <= 19));
        if ((noteOn || knob) && wake())
        {
            if (noteOn)
                swallowNote[d1] = true;
            return;
        }
    }

    // the System menu (+ and - held, 2026-11-16): the main encoder chooses, ENCODER PUSH does
    // it, any other button closes it (and does nothing else); the knobs wait
    if (ch == 0 && SystemMenu::isOpen())
    {
        if (type == 0xB0)
        {
            if (d1 == 100 && d2)
                SystemMenu::turn(d2 < 64 ? 1 : -1);
            return;
        }
        if (noteOn)
        {
            swallowNote[d1] = true;
            if (d1 == 111)
                SystemMenu::push();
            else
                SystemMenu::close();
            return;
        }
    }
    if (ch == 0 && (noteOn || noteOff) && (d1 == 54 || d1 == 55))
    {
        plusMinus(d1, noteOn);
        return;
    }

    if (ch == 9) // pads
    {
        if (noteOn || noteOff)
            onPad(d1, noteOn, noteOn ? d2 : 0);
        // poly aftertouch (0xA9) is ignored for now
        return;
    }
    if (ch != 0)
        return;
    if (type == 0xB0)
        onRelative(d1, d2);
    else if (noteOn || noteOff)
    {
        if (d1 >= 84 && d1 <= 87)
        {
            qlinkTouch(d1 - 84, noteOn); // Q-Link touch
            return;
        }
        onButton(d1, noteOn);
    }
}

// + and - (2026-11-16): a press waits a moment for the other one; together and held
// ~1.5 s they open the System menu, and neither does its own job. Alone, + / - work as
// before (the press goes on after the wait, or at once when let go sooner).
static constexpr uint32_t kPlusMinusWaitMs = 150, kPlusMinusHoldMs = 1500;

void MpcInput::plusMinus(uint8_t note, bool down)
{
    int i = note - 54, other = 1 - i;
    uint32_t now = platform.getTimer()->millis();
    if (down)
    {
        pmHeld[i] = true;
        pmDownMs[i] = now;
        if (pmHeld[other])
        {
            // the second of the pair: neither does its own job. If the first one's wait
            // already ran out, its press went through: let it go now so it doesn't repeat
            // (at most one row inserted / removed, which UNDO takes back)
            if (!pmPending[other] && !pmCombo)
                onButton((uint8_t)(54 + other), false);
            pmPending[other] = false;
            pmCombo = true;
            pmComboMs = now;
            pmMenuDone = false;
            return;
        }
        if (pmCombo)
            return;
        pmPending[i] = true;
        return;
    }
    pmHeld[i] = false;
    if (pmCombo)
    {
        if (!pmHeld[other])
            pmCombo = false; // both let go
        return;
    }
    if (pmPending[i])
    {
        pmPending[i] = false;
        onButton(note, true); // a quick tap: its press now, then the release
    }
    onButton(note, false);
}

void MpcInput::pollPlusMinus(uint32_t now)
{
    for (int i = 0; i < 2; i++)
        if (pmPending[i] && now - pmDownMs[i] >= kPlusMinusWaitMs)
        {
            pmPending[i] = false;
            onButton((uint8_t)(54 + i), true); // alone: + / - as before
        }
    if (pmCombo && pmHeld[0] && pmHeld[1] && !pmMenuDone && now - pmComboMs >= kPlusMinusHoldMs)
    {
        pmMenuDone = true;
        wake();
        SystemMenu::open();
        if (trace)
            printf("input: System menu\n");
    }
}

bool MpcInput::coreShift()
{
    return buttons->isButtonPressed(interfaceButtonShift);
}

// The Sample Editor's and Sample Recorder's confirm popups ("This action will stop
// the pattern", "Selected sample is too long", ...) clear every binding but screen
// buttons 6 (Cancel / No) and 7 (Yes / Ok), so on the MPC only touch would answer
// them. Recognise that state (no mode button and no Play bound, 6 or 7 bound) and
// map hardware to it (Mike 2026-11-11): ENCODER PUSH, PLAY, PLAY START = Yes / Ok;
// STOP, ERASE = Cancel, or Ok when the popup has nothing else. Returns the screen
// button to press, or -1 when this isn't such a popup or the key has no part in it.
int MpcInput::confirmPopupButton(uint8_t note, int act)
{
    InputProcessor* ip = ModuleBase::ip;
    // MPDJ (MVP item 6): the Program Loader's file delete popup keeps the loader's other
    // buttons bound, so answer it here: ENCODER PUSH / PLAY = Yes, STOP / ERASE = Cancel
    if (mtInterface.isSampleLoaderScreenActive() && sampleImporter.mpdjFileDeleteOpen())
    {
        Act a = (Act)act;
        if (a == Act::EncoderPush || a == Act::Play || a == Act::PlayStart)
            return interfaceButton7;
        if (a == Act::Stop || note == kNoteErase)
            return interfaceButton6;
        return -1;
    }
    if (!ip || ip->hasButtonObj(interfaceButtonPlay))
        return -1;
    for (int b = interfaceButton8; b <= interfaceButton22; b++)
        if (ip->hasButtonObj(b))
            return -1;
    bool yes = ip->hasButtonObj(interfaceButton7), no = ip->hasButtonObj(interfaceButton6);
    if (!yes && !no)
        return -1;

    Act a = (Act)act;
    if (a == Act::EncoderPush && cPatternEditor::keyboardManager.getState())
        return -1; // naming: the push types the selected key (PLAY still saves)
    if (a == Act::EncoderPush || a == Act::Play || a == Act::PlayStart)
        return yes ? interfaceButton7 : -1;
    if (a == Act::Stop || note == kNoteErase)
        return no ? interfaceButton6 : interfaceButton7;
    return -1;
}

// Some MPC combos use SHIFT to mean something the Tracker doesn't (SHIFT+BROWSE
// = File): take Shift off the core before pressing, so screens don't see a
// Shift combo. It stays off until SHIFT is pressed again.
void MpcInput::releaseCoreShift()
{
    if (coreShift())
        buttons->release(interfaceButtonShift);
}

// Press and release a Tracker button with Shift held (Shift+Delete, Shift+Copy...).
void MpcInput::tapWithShift(int trackerButton)
{
    bool had = coreShift();
    if (!had)
        buttons->press(interfaceButtonShift);
    buttons->press(trackerButton);
    buttons->release(trackerButton);
    if (!had)
        buttons->release(interfaceButtonShift);
}

void MpcInput::onButton(uint8_t note, bool down)
{
    noteDown[note & 127] = down;
    if (down && fxListOpen())
    {
        // The effect list opened by a tap (step 3): ENCODER PUSH keeps the pick,
        // ERASE / STOP close it unchanged; any other button keeps the pick and
        // then does its own job (as letting go of FX does on the Tracker+)
        if (note == 111)
        {
            closeFxList(true);
            return;
        }
        if (note == 9 || note == 81)
        {
            closeFxList(false);
            return;
        }
        closeFxList(true);
    }
    // SAMPLER (MVP item 3, Mike 2026-11-28): held + PLAY START = a take (mpdjTake); a
    // plain press opens the Sample Recorder on the release. SHIFT+SAMPLER = skip-back
    if (note == kNoteSampler && down && !mpcShift)
    {
        samplerHeld = true;
        samplerCombo = false;
        return;
    }
    if (note == kNoteSampler && !down && samplerHeld)
    {
        samplerHeld = false;
        if (!samplerCombo)
            tapButton(interfaceButtonSampleRec, 1);
        return;
    }
    // v1 (Mike 2026-11-29: transport the same on every screen): off the Pattern screen
    // (its editor does REC + PLAY itself) and the Sample Recorder (REC records there) REC
    // is MPDJ's. Held + PLAY START / PLAY = live REC, as on the Pattern screen; REC while
    // recording = recording off, playback goes on (the Pattern screen's rule); a plain REC
    // tap does the screen's own REC job on the release (Song edit mode, Track Mixer names)
    if (note == kNoteRec && down && recHere())
    {
        recHeld = true;
        recCombo = false;
        if (sequencer.isRec())
        {
            recCombo = true;
            sequencer.recEnable(false);
            patternEditor.editMode = 0;
        }
        return;
    }
    if (note == kNoteRec && !down && recHeld)
    {
        recHeld = false;
        if (!recCombo)
            tapButton(interfaceButtonRec, 1);
        return;
    }
    if (down && recHeld && (note == kNotePlayStart || note == kNotePlay))
    {
        recCombo = true;
        liveRecHere();
        return;
    }
    // v1 item 2 (Mike 2026-11-30): Pattern screen in edit mode: ERASE waits for its release
    // (a tap = the Tracker's Delete, with SHIFT its backspace) unless a pad was hit meanwhile
    // (ERASE + pad, SHIFT+ERASE + pad). Not while a confirm popup, a step popup or the
    // naming keyboard takes ERASE. Holding ERASE no longer repeats the delete
    if (note == kNoteErase && down && mtInterface.isPatternScreenActive() && patternEditor.editMode == 1 &&
        !(!mpcShift && confirmPopupButton(note, (int)Act::Forward) >= 0) &&
        mtPopups.getStepPopupState() == stepPopupNone && !cPatternEditor::keyboardManager.getState())
    {
        eraseHeldBack = true;
        eraseUsed = false;
        eraseShift = mpcShift;
        if (trace)
            printf("input: button note %u%s ERASE (held back)\n", note, mpcShift ? " +SHIFT" : "");
        return;
    }
    if (note == kNoteErase && !down && eraseHeldBack)
    {
        eraseHeldBack = false;
        mpdjEraseEnd();
        if (!eraseUsed && mtInterface.isPatternScreenActive())
        {
            bool shiftOn = eraseShift && !buttons->isButtonPressed(interfaceButtonShift);
            if (shiftOn)
                buttons->press(interfaceButtonShift); // SHIFT let go before ERASE: still a backspace
            tapButton(interfaceButtonDelete, 1);
            if (shiftOn)
                buttons->release(interfaceButtonShift);
        }
        return;
    }
    if (down && note == kNotePlayStart && samplerHeld)
    {
        samplerCombo = true;
        const char* msg = mpdjTakeArm();
        mtPopups.show(0, msg);
        if (trace)
            printf("input: %s\n", msg);
        return;
    }
    if (down && note == kNoteErase && mpcShift && mtInterface.isSamplePlayerScreenActive() &&
        samplePlayback.mpdjSliceUi())
    {
        closeProgramPicker(); // SHIFT held opened the program list; this is a SHIFT combo
        releaseCoreShift();
        samplePlayback.mpdjAskClear(); // 5g-3: SHIFT+ERASE = clear the slices (confirm popup)
        return;
    }
    if (down && note >= kNoteBankA && note <= kNoteBankD && noteDown[kNoteCopy] && mpdjSliceLayerOn() &&
        mtInterface.isPatternScreenActive())
    {
        // COPY + BANK in the slice layer (2026-11-16): the shown 16 slices onto that bank
        // as pads with the source pad's settings; the layer ends on that bank. Pads there
        // with other programs: the first press asks, a second one within 4 s does it (Mike
        // 2026-11-17: no warning before)
        int bank = note - kNoteBankA;
        uint32_t now = platform.getTimer()->millis();
        int conflicts = mpdjSliceLayerToBankConflicts(padBank, bank);
        if (conflicts && !(toBankAsked == bank && now - toBankAskedMs < 4000))
        {
            static char ask[64];
            snprintf(ask, sizeof ask, "%d pad%s on bank %c have programs", conflicts, conflicts == 1 ? "" : "s",
                     'A' + bank);
            mtPopups.show(0, ask, "COPY + BANK again to replace them", 4);
            toBankAsked = bank;
            toBankAskedMs = now;
            return;
        }
        toBankAsked = -1;
        strPadMap before = mtProject.pads;
        if (const char* msg = mpdjSliceLayerToBank(padBank, note - kNoteBankA))
        {
            if (memcmp(&before, &mtProject.pads, sizeof before) != 0)
                cPadAssign::recordStep(before, msg); // undo on Pad Assign
            mtPopups.show(0, msg);
            endSliceLayer();
            padBank = note - kNoteBankA;
            if (trace)
                printf("input: %s\n", msg);
        }
        return;
    }
    if (down && note >= kNoteBankA && note <= kNoteBankD)
    {
        padBank = note - kNoteBankA;
        if (trace)
            printf("input: pad bank %c\n", 'A' + padBank);
        if (mtInterface.isPadAssignScreenActive())
            padAssign.showBank(padBank); // 5d-1
        if (stepSeq && mtInterface.isPatternScreenActive())
            showStepSeqPopup(); // 5f-4: the bank is the page of 16 rows
        return;
    }

    if (!down)
    {
        if (note == kNoteErase)
            mpdjEraseEnd(); // ERASE + pad (5f-3): the hold ends
        if (note == 82)
            sequencer.mpdjFill = false; // PLAY let go: Fill ends
        if (note == 53 && metroPress) // SHIFT+TAP TEMPO let go
        {
            metroPress = false;
            if (metroTurned)
                saveConfig(); // the volume, once
            else
                toggleMetronome();
        }
        if (note == kNoteMain || note == kNoteShift)
            sideloadComboMs = 0;
        if (note == kNoteShift)
        {
            mpcShift = false;
            closeProgramPicker();
        }
        if (note == kNote16Levels && levelsHeld)
        {
            levelsHeld = false;
            // on the generator screens 16 LEVELS is only the key gesture's modifier
            // 16 Levels is the Pattern screen's (v1 item 1c: elsewhere 16 LEVELS alone does nothing)
            if (!levelsTurned && mtInterface.isPatternScreenActive())
                toggleLevels();
        }
        if (note == kNoteNoteRepeat && repeatHeld)
        {
            repeatHeld = false;
            if (repeatUnlatchOnRelease)
            {
                repeatUnlatchOnRelease = false;
                repeatLatched = false;
                mtPopups.show(0, "Note Repeat off");
            }
            updateNoteRepeat();
        }
        if (buttonHeld[note] >= 0)
        {
            buttons->release(buttonHeld[note]);
            buttonHeld[note] = -1;
        }
        return;
    }

    if (note == 116 && mpcShift)
    {
        closeProgramPicker(); // a SHIFT combo (review: SHIFT held may have opened the list)
        releaseCoreShift();
        showVisuals(Visuals::kMeters); // SHIFT+TRACK MIX: the level meters (2026-11-16)
        return;
    }

    if (note == kNoteSampler && mpcShift)
    {
        // SHIFT+SAMPLER (2026-11-16): skip-back, the last minute of the input as a sample
        closeProgramPicker();
        releaseCoreShift();
        mtPopups.show(0, mpdjOn(MpdjFeature::SkipBack) ? mpdjSkipBackSave() : "Skip-back is off (MPDJ_OFF)");
        return;
    }

    if (note == kNoteMenu && mpcShift)
    {
        closeProgramPicker();
        releaseCoreShift();
        showVisuals(); // visuals on demand (2026-11-16)
        return;
    }

    if (note == kNoteMain && mpcShift && Sideload::enabled())
    {
        // SHIFT+MAIN held 2 s hands the MPC to the sideload (MPDJ_SIDELOAD).
        sideloadComboMs = platform.getTimer()->millis();
        if (!sideloadComboMs)
            sideloadComboMs = 1;
        if (trace)
            printf("input: SHIFT+MAIN: hold for the sideload\n");
        return;
    }

    const ButtonMap* m = nullptr;
    for (const ButtonMap& e : kButtonMap)
        if (e.mpcNote == note)
        {
            m = &e;
            break;
        }
    if (trace)
        printf("input: button note %u%s %s\n", note, mpcShift ? " +SHIFT" : "", m ? m->name : "(unmapped)");
    if (!m)
        return;
    if (note != kNoteShift)
        closeProgramPicker();
    if (m->act != Act::QLinkMode && note != kNoteShift)
        releaseQLinkButton();

    int hold = -1; // Tracker button to press now and release with the MPC button
    bool playing = sequencer.isPlay();
    bool onPattern = mtInterface.isPatternScreenActive();

    int popupAnswer = mpcShift ? -1 : confirmPopupButton(note, (int)m->act);
    if (popupAnswer >= 0)
    {
        if (trace)
            printf("input: confirm popup -> screen button %d\n", popupAnswer - interfaceButton0);
        hold = popupAnswer;
    }
    else switch (m->act)
    {
        case Act::Forward:
            if (note == kNoteShift)
                mpcShift = true;
            if (note == kNoteProgramEdit)
            {
                // PROGRAM EDIT (Mike 2026-11-22: Pad Assign first, it's used most; cycle
                // fixed 2026-11-28, MVP item 4): from any other screen Pad Assign; again =
                // Program Parameters 1/2; again = Program Effects; again = Program
                // Automation 2/2 (the Tracker's own second press); again = Pad Assign.
                // A MIDI program has no effects page. SHIFT+PROGRAM EDIT = straight to
                // Program Edit, as the plain button did before (5d-1 had Pad Assign on SHIFT)
                bool onEditor = mtInterface.isInstrumentParamsScreenActive();
                if (mpcShift)
                {
                    releaseCoreShift();
                    hold = onEditor ? -1 : m->trackerButton;
                    break;
                }
                if (mtInterface.isPadAssignScreenActive())
                {
                    // v1 (Mike 2026-11-29, option A): open the program of the pad selected
                    // here. It used to open the last program picked anywhere (often the Program
                    // Loader's cursor slot); an empty one sent the editor on to the Program
                    // Loader, whose PROGRAM EDIT came back here: a loop. A pad with no program,
                    // or an empty slot, stays here with a popup
                    int pad = padAssign.selectedPad();
                    const strPadSlot* p = padSlot(pad);
                    if (!p || p->program == kPadNoProgram || programType(p->program) == kProgramEmpty)
                    {
                        static char msg[48]; // the popup keeps the pointer
                        char name[4];
                        padName(pad, name);
                        snprintf(msg, sizeof msg, "%s has no sample: BROWSE to load one", name);
                        mtPopups.show(0, msg);
                        break;
                    }
                    mtProject.values.lastUsedInstrument = p->program;
                    // The editor reopens on its last mode (it used to come back on the
                    // envelopes after one round): always start on Parameters
                    instrumentEditor.mode = isMidiInstrument(mtProject.values.lastUsedInstrument) ? mtInstEditModeMidi
                                                                                                  : mtInstEditModeParams;
                    hold = m->trackerButton;
                    break;
                }
                if (onEditor && instrumentEditor.mode == mtInstEditModeParams && !instrumentEditor.isEffectsWindow &&
                    isSampleInstrument(mtProject.values.lastUsedInstrument))
                {
                    instrumentEditor.switchToEffectScreen(); // Parameters -> Effects
                    break;
                }
                if (onEditor && instrumentEditor.mode == mtInstEditModeParams)
                {
                    hold = m->trackerButton; // Effects -> Automation (the Tracker's second press)
                    break;
                }
                mtInterface.mpdjTogglePadAssign();
                if (mtInterface.isPadAssignScreenActive())
                    padAssign.showBank(padBank);
                break;
            }
            hold = m->trackerButton;
            break;

        case Act::Main: hold = onPattern ? interfaceButtonSong : interfaceButtonPattern; break;

        case Act::SampleEdit:
            hold = mtInterface.isSamplePlayerScreenActive() ? interfaceButtonSampleEdit
                                                         : interfaceButtonSamplePlay;
            break;

        case Act::Browse:
            if (mpcShift)
            {
                releaseCoreShift();
                saveProject(); // SAVE
            }
            else // Sample Loader <-> File
                hold = mtInterface.isSampleLoaderScreenActive() ? interfaceButtonFile
                                                                : interfaceButtonSampleLoad;
            break;

        case Act::NextSeq:
            if (mpcShift)
            {
                releaseCoreShift();
                hold = interfaceButtonPerformance;
            }
            else if (playing)
            {
                // queue it and arm the switch for the end of this pattern, as the
                // Tracker does when its Pattern button is released
                sequencer.sequencialSwitch_changeNextPattern(1);
                sequencer.sequencialSwitch_SetReady();
            }
            else if (onPattern)
                patternEditor.changeActualPattern(1);
            break;

        case Act::Play:
            if (playing)
            {
                // held while playing = Fill (2026-11-16): steps with the FIL chance
                // condition play, !FL ones don't, until it's let go
                if (!mpdjOn(MpdjFeature::Fill))
                    break;
                sequencer.mpdjFill = true;
                mtPopups.show(0, "Fill");
                break;
            }
            if (onPattern)
                tapWithShift(interfaceButtonPlay); // Tracker Shift+Play = from the cursor
            else
                tapButton(interfaceButtonPlay, 1);
            break;

        case Act::PlayStart:
            releaseCoreShift(); // Shift+Play would start from the cursor
            if (playing)
                tapButton(interfaceButtonPlay, 1); // stop, then start again
            tapButton(interfaceButtonPlay, 1);
            break;

        case Act::Stop:
            if (playing)
                tapButton(interfaceButtonPlay, 1); // the Tracker's Play toggles
            else
                stopPanic(); // MVP item 10
            break;

        case Act::Minus: tapWithShift(interfaceButtonDelete); break;

        case Act::Copy:
            if (mtInterface.isPadAssignScreenActive())
                break; // held for COPY + pad (5d-4)
            if (mpcShift)
                tapWithShift(interfaceButtonDelete); // DELETE label: remove selected steps
            else if (mtInterface.isSongScreenActive())
            {
                // v1 (Mike 2026-11-29): the Song screen's copy, with a popup
                if (const char* msg = songEditor.mpdjCopy())
                    mtPopups.show(0, msg);
            }
            else
                hold = m->trackerButton;
            break;

        case Act::Undo:
            if (mtInterface.isPadAssignScreenActive())
            {
                // 5d-6: Pad Assign's own undo (copies, settings)
                mtPopups.show(0, mpcShift ? padAssign.redo() : padAssign.undo());
                break;
            }
            if (mtInterface.isSamplePlayerScreenActive() && samplePlayback.mpdjSliceUi())
            {
                // 5g-5: the slice page's own undo
                if (const char* msg = samplePlayback.mpdjSliceUndo(mpcShift))
                    mtPopups.show(0, msg);
                break;
            }
            if (mtInterface.isSongScreenActive())
            {
                songEditor.mpdjUndo(); // the Song screen's undo (its label is Swing now)
                break;
            }
            if (mtInterface.isSampleEditorScreenActive())
            {
                // v1 (Mike 2026-11-29): the Sample Editor's own Undo (screen button 4, main
                // screen only); SHIFT+UNDO does nothing here (the editor has one undo step)
                if (!mpcShift && sampleEditor.screenType == cSampleEditor::enScreenType::mainScreen)
                    tapButton(interfaceButton3, 1);
                break;
            }
            // v1 item 2: a pad cleared on the Pattern screen comes back with the next UNDO there
            // (SHIFT+UNDO clears it again) while nothing else changed since
            if (onPattern && padClearState == (mpcShift ? 2 : 1) && padClearPatternSame() &&
                (mpcShift ? cPadAssign::canRedoStep(padClearSerial) : cPadAssign::canUndoStep(padClearSerial)))
            {
                const char* msg = mpcShift ? padAssign.redo() : padAssign.undo();
                mtPopups.show(0, msg);
                if (trace)
                    printf("input: %s\n", msg);
                padClearState = mpcShift ? 1 : 2;
                break;
            }
            padClearState = 0;
            // the pattern's undo / redo, on the Pattern screen and (v1, Mike 2026-11-29: a hit
            // recorded from another screen) every screen without an undo of its own
            {
                // off the Pattern screen a popup says it happened (the pattern isn't in view);
                // "No undo / redo data." comes from the file manager as before
                static Sequencer::strPattern before;
                before = *sequencer.getActualPattern();
                if (mpcShift)
                    newFileManager.redoPattern();
                else
                    newFileManager.undoPattern();
                if (!onPattern && memcmp(&before, sequencer.getActualPattern(), sizeof before) != 0)
                    mtPopups.show(0, mpcShift ? "Pattern: redo" : "Pattern: undo");
            }
            if (onPattern)
            {
                patternEditor.refreshPattern();
                patternEditor.showPattern();
                patternEditor.showLength();
            }
            break;

        case Act::TapTempo:
            if (mpcShift)
            {
                // SHIFT+TAP TEMPO: metronome on / off on the release (Config > Metronome
                // > State); held + main encoder = its volume instead (2026-11-16)
                metroPress = true;
                metroTurned = false;
            }
            else
            {
                tapTempo();
                tapHoldMs = platform.getTimer()->millis(); // held ~1 s = tempo lock (pollTapHold)
            }
            break;

        case Act::EncoderPush:
            if (cPatternEditor::keyboardManager.getState())
                cPatternEditor::keyboardManager.confirmKey(); // the keyboard: type the selected key
            else if (onPattern)
                tapWithShift(interfaceButtonCopy); // paste
            else if (mtInterface.isSongScreenActive())
            {
                // v1 (Mike 2026-11-29): paste on the Song screen too (ENCODER PUSH did nothing there)
                if (const char* msg = songEditor.mpdjPaste())
                    mtPopups.show(0, msg);
            }
            else
                hold = interfaceButtonMiniMiddle; // the Tracker Mini's Enter: open, load, select, confirm
            break;
        case Act::QLinkMode:
            if (mpcShift)
            {
                releaseCoreShift();
                cycleQLinkMode(-1); // SHIFT+Q-LINK: backwards (Mike 2026-11-28, as the MPC does)
            }
            else
                cycleQLinkMode(1);
            break;
        case Act::PadGrid:
            if (mpcShift)
            {
                // SHIFT+16 LEVELS: Notes mode on / off (5b-8a); any pad-map screen (v1 1c)
                closeProgramPicker(); // SHIFT held on a program screen opened the list
                releaseCoreShift();
                endSliceLayer(); // 5g-4: the slice layer gives way
                mpdjNotesSet(!mpdjNotesOn());
                mpdjLevelsSet(false);
                stepSeq = false;
                // Notes mode starts on bank B (the sample's own pitch; Mike
                // 2026-11-14); leaving it returns to the bank used before
                if (mpdjNotesOn())
                {
                    bankBeforeNotes = padBank;
                    padBank = 1;
                }
                else if (bankBeforeNotes >= 0)
                {
                    padBank = bankBeforeNotes;
                    bankBeforeNotes = -1;
                }
                padGrid = false;
                showNotesPopup();
                break;
            }
            // 16 LEVELS alone: acts on release (togglePadGrid), unless the main
            // encoder picked a scale / root meanwhile (Notes mode, 5b-8b)
            levelsHeld = true;
            levelsTurned = false;
            break;
        case Act::StepSeq:
            if (mpcShift && (onPattern || mtInterface.isGeneratorScreenActive()) &&
                !mpdjOn(MpdjFeature::Generators))
            {
                mtPopups.show(0, "Generators are off (MPDJ_OFF)");
                break;
            }
            if (mpcShift && (onPattern || mtInterface.isGeneratorScreenActive()))
            {
                // SHIFT+STEP SEQ (2026-11-16): the last generator (Turing Machine / Drum
                // Grid); again = back to the Pattern screen
                releaseCoreShift();
                stepSeq = false;
                endSliceLayer();
                mtInterface.mpdjToggleGenerator();
                break;
            }
            if (mtInterface.isGeneratorScreenActive())
            {
                mtInterface.mpdjSwitchGenerator(); // STEP SEQ: the other generator
                break;
            }
            if (!onPattern)
                break;
            stepSeq = !stepSeq;
            if (stepSeq)
            {
                endSliceLayer(); // 5g-4
                // Notes mode / 16 Levels give way (their pads mean something else)
                if (mpdjLevelsOn())
                    mpdjLevelsSet(false);
                if (mpdjNotesOn())
                {
                    mpdjNotesSet(false);
                    if (bankBeforeNotes >= 0)
                    {
                        padBank = bankBeforeNotes;
                        bankBeforeNotes = -1;
                    }
                }
                padBank = 0; // rows 1-16
                showStepSeqPopup();
            }
            else
                mtPopups.show(0, "Step Seq off");
            break;

        case Act::Overdub:
            if (mpcShift)
            {
                // SHIFT + OVER DUB = Capture (2026-11-16): the last pattern-length of
                // unrecorded pad playing into the pattern
                releaseCoreShift();
                mpdjSetCursorTrack(patternEditor.trackerPattern.actualTrack); // Config "Capture to"
                const char* msg = mpdjOn(MpdjFeature::Capture) ? mpdjCapture() : "Capture is off (MPDJ_OFF)";
                mtPopups.show(0, msg);
                if (trace)
                    printf("input: %s\n", msg);
                break;
            }
            mpdjOverdubSet(!mpdjOverdubOn());
            mtPopups.show(0, mpdjOverdubOn() ? "Over Dub on: replace" : "Over Dub off: add");
            break;

        case Act::FullLevel:
            mtProject.mpdjFullLevel = !mtProject.mpdjFullLevel;
            newFileManager.setProjectStructChanged();
            mtPopups.show(0, mtProject.mpdjFullLevel ? "Full Level on" : "Full Level off");
            break;

        case Act::TrackMute:
            releaseCoreShift();
            mtInterface.mpdjToggleTrackMute();
            break;

        case Act::Tc:
        {
            // TC off records micromoves, so the Pattern screen shows them
            // (the Mic/Vol view); TC on goes back to the FX view
            bool on = !mpdjTcOn();
            mpdjTcSet(on);
            if (mtInterface.isPatternScreenActive() && !patternEditor.fillState)
            {
                int param = patternEditor.editParam;
                setEditColumn(param, !on);
            }
            mtPopups.show(0, on ? "TC on: hits on the row" : "TC off: micromoves recorded");
            break;
        }
        case Act::NoteRepeat:
            if (mpcShift)
            {
                // SHIFT+NOTE REPEAT latches it on / off
                releaseCoreShift();
                repeatLatched = !repeatLatched;
                mtPopups.show(0, repeatLatched ? "Note Repeat latched" : "Note Repeat off");
            }
            else
            {
                // held = on; a press while latched unlatches on release, unless
                // the main encoder picks a division meanwhile (5b-7b)
                repeatHeld = true;
                repeatUnlatchOnRelease = repeatLatched;
            }
            updateNoteRepeat();
            break;
    }

    if (hold >= 0)
    {
        buttonHeld[note] = (int8_t)hold;
        buttons->press(hold);
    }
    if (note == kNoteShift && onProgramScreen())
    {
        programPicker = true;
        buttons->press(interfaceButtonInstr);
    }
}

// 16 LEVELS alone: 16 Levels on / off (5b-9; replaced the 5b-3 grid toggle).
// Notes mode goes off; 16 Levels ends on 16 LEVELS, SHIFT+16 LEVELS or
// leaving the Pattern screen (pollLevels)
void MpcInput::toggleLevels()
{
    bool on = !mpdjLevelsOn();
    endSliceLayer(); // 5g-4: the slice layer gives way
    mpdjLevelsSet(on);
    stepSeq = false;
    if (mpdjNotesOn() && bankBeforeNotes >= 0)
    {
        padBank = bankBeforeNotes; // Notes mode ends here too
        bankBeforeNotes = -1;
    }
    mpdjNotesSet(false);
    padGrid = false;
    static char msg[40]; // the popup keeps the pointer
    if (!on)
        snprintf(msg, sizeof msg, "Pads: pad map");
    else if (const char* src = mpdjLevelsSourceName())
        snprintf(msg, sizeof msg, "16 Levels: %s", src);
    else
        snprintf(msg, sizeof msg, "16 Levels: hit a pad first");
    mtPopups.show(0, msg);
}

void MpcInput::showStepSeqPopup()
{
    static char msg[48]; // the popup keeps the pointer
    int pad = mpdjStepSeqPad();
    char name[4];
    padName(pad, name);
    const strPadSlot* p = padSlot(pad);
    snprintf(msg, sizeof msg, "Step Seq: %s on track %d, rows %d-%d", name, p ? p->track + 1 : 0,
             padBank * 16 + 1, padBank * 16 + 16);
    mtPopups.show(0, msg);
}

void MpcInput::pollLevels()
{
    if (stepSeq && !mtInterface.isPatternScreenActive())
        stepSeq = false; // leaving the Pattern screen ends STEP SEQ (as 16 Levels)
    if (mpdjLevelsOn() && !mtInterface.isPatternScreenActive())
        mpdjLevelsSet(false); // BROWSE, MAIN, any other screen
    if (mpdjSliceLayerOn() && !mtInterface.isPatternScreenActive() && !mtInterface.isPadAssignScreenActive())
        endSliceLayer(); // 5g-4: leaving the Pattern screen ends the slice layer
}

bool MpcInput::recHere() const
{
    return !mtInterface.isPatternScreenActive() && !mtInterface.isSampleRecorderScreenActive();
}

// v1: live REC from any screen, as REC + PLAY on the Pattern screen (fPatternEdit's
// functPlayAction): stopped = recStart (Config's pre-roll count-in and its popup, then the
// pattern plays); playing = recording on. The Song screen plays the song (PLAY START's job
// there) with recording on, no count-in
void MpcInput::liveRecHere()
{
    bool song = mtInterface.isSongScreenActive();
    if (sequencer.isPlay())
        sequencer.recEnable(true);
    else if (song)
    {
        releaseCoreShift();
        tapButton(interfaceButtonPlay, 1);
        sequencer.recEnable(true);
    }
    else
    {
        sequencer.recStart();
        if (!sequencer.isSetInternalClock())
            mtPopups.show(0, "Live rec on external clock ready");
    }
    patternEditor.editMode = 0;
    if (trace)
        printf("input: live REC from another screen (%s)\n", song ? "song" : "pattern");
}

// MVP item 10 (Mike 2026-11-27): STOP while stopped = panic. Second press (the first
// one stopped playback, or nothing played): every sample voice fades out in 5 ms.
// Another press within 2 s: also the delay and reverb tails, and MIDI All Sound Off +
// All Notes Off (CC 120 / 123) on all 16 channels.
void MpcInput::stopPanic()
{
    uint32_t now = platform.getTimer()->millis();
    bool again = lastPanicMs && now - lastPanicMs < 2000;
    lastPanicMs = now;
    for (int t = 0; t < audioEngine::kVoices; t++)
        engine.chokeTrack((uint8_t)t);
    if (!again)
    {
        mtPopups.show(0, "All sounds cut (STOP again: tails + MIDI)");
        return;
    }
    engine.mpdjClearTails();
    for (uint8_t ch = 1; ch <= 16; ch++)
    {
        sendCC(120, 0, ch, false);
        sendCC(123, 0, ch, false);
    }
    lastPanicMs = 0;
    mtPopups.show(0, "Tails cleared, MIDI all notes off");
    printf("input: STOP panic: voices, tails, MIDI notes off\n");
}

void MpcInput::endSliceLayer()
{
    if (!mpdjSliceLayerOn())
        return;
    mpdjSliceLayerSet(false);
    if (mtInterface.isPatternScreenActive())
        patternEditor.showTitleBarPattern();
    if (bankBeforeSlices >= 0)
    {
        padBank = bankBeforeSlices;
        bankBeforeSlices = -1;
    }
}

// Notes mode (5b-8b): 16 LEVELS held + main encoder = the project scale (the
// Tracker's list), + SHIFT = the root; both live in the project and also set
// the Tracker's pad board (setPadBoardValues)
void MpcInput::turnNotesScale(int steps)
{
    levelsTurned = true;
    int dir = steps > 0 ? 1 : -1;
    static char msg[40]; // the popup keeps the pointer
    if (mpcShift)
    {
        uint8_t& root = mtProject.values.padBoardRootNote; // 0..36 = C1..C4 in Config's list
        int pc = (root % 12 + dir + 12) % 12;
        root = (uint8_t)(root - root % 12 + pc);
        if (root > 36)
            root -= 12;
    }
    else
    {
        uint8_t& scale = mtProject.values.padBoardScale;
        int s = scale + dir;
        scale = (uint8_t)(s < 0 ? 0 : (s > MAX_SCALE ? MAX_SCALE : s));
    }
    // "Key: D Minor" (the note name without its octave)
    static const char* const kPitch[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    snprintf(msg, sizeof msg, "Key: %s %s", kPitch[mtProject.values.padBoardRootNote % 12],
             scaleNames[mtProject.values.padBoardScale]);
    setPadBoardValues();
    mtPopups.show(0, msg);
}

// Notes mode (5b-8a): say what the pads play now
void MpcInput::showNotesPopup()
{
    if (!mpdjNotesOn())
    {
        mtPopups.show(0, "Pads: pad map");
        return;
    }
    mpdjSetCursorTrack(patternEditor.trackerPattern.actualTrack);
    strPadSlot slot;
    static char msg[48]; // the popup keeps the pointer
    if (onProgramScreen())
        mpdjNotesProgram(mtProject.values.lastUsedInstrument); // v1 1c: the open program
    bool have = mpdjNotesSource(&slot);
    mpdjNotesProgram(-1);
    if (!have)
        snprintf(msg, sizeof msg, "Notes: no program");
    else
        snprintf(msg, sizeof msg, "Notes: %02d on track %d, root %s", slot.program + 1, slot.track + 1,
                 mtNotes[mpdjNotesNote(16)]); // bank B pad 1
    mtPopups.show(0, msg);
}

// Note Repeat (5b-7a): on while NOTE REPEAT is held or latched
void MpcInput::updateNoteRepeat()
{
    mpdjRepeatSet(repeatHeld || repeatLatched);
    if (trace)
        printf("input: note repeat %s\n", mpdjRepeatOn() ? (repeatLatched ? "latched" : "on") : "off");
}

// Note Repeat divisions (5b-7b), coarse to fine; nanoSteps (576 = one row = 1/16)
struct RepeatDivision
{
    uint16_t period;
    const char* name;
};
constexpr RepeatDivision kRepeatDivisions[] = {
    { 2304, "1/4" }, { 1536, "1/4T" }, { 1152, "1/8" },  { 768, "1/8T" },
    { 576, "1/16" }, { 384, "1/16T" }, { 288, "1/32" }, { 192, "1/32T" },
};
constexpr int kRepeatDivisionCount = sizeof(kRepeatDivisions) / sizeof(kRepeatDivisions[0]);

// NOTE REPEAT held + main encoder: clockwise = finer. Not saved (session only)
void MpcInput::turnRepeatDivision(int steps)
{
    repeatUnlatchOnRelease = false;
    int d = repeatDivision + (steps > 0 ? 1 : -1);
    d = d < 0 ? 0 : (d >= kRepeatDivisionCount ? kRepeatDivisionCount - 1 : d);
    repeatDivision = d;
    mpdjRepeatSetPeriod(kRepeatDivisions[d].period);
    static char msg[32]; // the popup keeps the pointer
    snprintf(msg, sizeof msg, "Note Repeat %s", kRepeatDivisions[d].name);
    mtPopups.show(0, msg);
    if (trace)
        printf("input: note repeat division %s (%u)\n", kRepeatDivisions[d].name, kRepeatDivisions[d].period);
}

// Holding TAP TEMPO for kTapHoldMs locks / unlocks the tempo; the press's tap
// is dropped so the hold doesn't count towards a tempo
void MpcInput::pollTapHold()
{
    if (!tapHoldMs)
        return;
    if (!noteDown[53])
    {
        tapHoldMs = 0;
        return;
    }
    if (platform.getTimer()->millis() - tapHoldMs < kTapHoldMs)
        return;
    tapHoldMs = 0;
    tapCount = 0;
    songEditor.tempoLocked = !songEditor.tempoLocked;
    mtPopups.show(0, songEditor.tempoLocked ? "Tempo locked" : "Tempo unlocked");
}

// Average the last few taps; a pause of 2 s starts over. Internal clock only.
void MpcInput::tapTempo()
{
    uint32_t now = platform.getTimer()->millis();
    if (tapCount > 0 && now - tapTimes[tapCount - 1] > 2000)
        tapCount = 0;
    if (tapCount == kTaps)
    {
        memmove(tapTimes, tapTimes + 1, sizeof(tapTimes[0]) * (kTaps - 1));
        tapCount--;
    }
    tapTimes[tapCount++] = now;
    if (tapCount < 2 || !sequencer.isSetInternalClock())
        return;
    if (songEditor.tempoLocked)
    {
        mtPopups.show(0, "Tempo locked (hold TAP TEMPO)");
        return;
    }

    float ms = (float)(tapTimes[tapCount - 1] - tapTimes[0]) / (tapCount - 1);
    if (ms <= 0)
        return;
    float bpm = roundf(600000.0f / ms) / 10.0f;
    if (bpm < Sequencer::MIN_TEMPO)
        bpm = Sequencer::MIN_TEMPO;
    if (bpm > Sequencer::MAX_TEMPO)
        bpm = Sequencer::MAX_TEMPO;
    mtProject.values.globalTempo = bpm;
    newFileManager.setProjectStructChanged();
    if (mtInterface.isSongScreenActive())
        songEditor.showTempoValue();

    static char text[32];
    snprintf(text, sizeof text, "Tempo %.1f", bpm);
    mtPopups.show(0, text);
    if (trace)
        printf("input: tap tempo %.1f BPM (%d taps)\n", bpm, tapCount);
}

bool MpcInput::padEngineHere() const
{
    return !padGrid && mtInterface.isPatternScreenActive() &&
           mtPopups.getStepPopupState() == stepPopupNone && !mtPopups.isNoteKeyboardPopupActive() &&
           // edit mode: the pad map on every column (Mike 2026-11-15: a pad writes
           // its program on its own track wherever the cursor is; until then the
           // FX, volume and micromove columns picked values from the 4x12 grid).
           // The naming keyboard no longer takes the pads (v1 item 1, Mike: the pad
           // map there too; they play, they don't type or write)
           !patternEditor.fillState;
}

// v1 item 1: every screen but the Pattern screen (padEngineHere) and the screens with
// their own pad job: Pad Assign, Track Mute, Turing, the slice page, Performance (FX
// rows unless Config > General > Performance pads = Pad map), step popups and the note
// keyboard. The Song screen's pad map (2026-11-22) is now this branch
bool MpcInput::padMapElsewhere() const
{
    if (mtInterface.isPatternScreenActive() || mtInterface.isPadAssignScreenActive() ||
        mtInterface.isTrackMuteScreenActive() || mtInterface.isTuringScreenActive())
        return false;
    if (mtInterface.isSamplePlayerScreenActive() && samplePlayback.mpdjSliceUi())
        return false;
    if (mtInterface.isPerformanceModeScreenActive() && !mtConfig.general.performancePads)
        return false;
    return mtPopups.getStepPopupState() == stepPopupNone && !mtPopups.isNoteKeyboardPopupActive();
}

// v1 item 1 (Mike 2026-11-29: as Pad Assign): on Program Edit (Parameters, Effects,
// Automation), Sample Playback and the Sample Editor a pad hit opens the pad's program
// there, through the same path as the SHIFT program list (the Tracker's Instrument
// button held, the program set, released). Not in Notes mode (the pads are notes of the
// open program). On the Sample Editor an applied edit is written into the old program
// first ("Saving", the Tracker's own program-list path: cancelGlobalPopups ->
// importSampleFromSampleEditor -> reloadOnEndSaving), as when leaving the screen.
// Returns false when the hit shouldn't play: it started that save, or one is running
// (the samples are being reloaded)
bool MpcInput::selectPadProgram(int pad)
{
    bool editor = mtInterface.isSampleEditorScreenActive();
    if (editor && sampleEditor.reloadOnEndSaving)
        return false;
    if (!onProgramScreen() || mpdjNotesOn())
        return true;
    const strPadSlot* p = padSlot(pad);
    if (!p || p->program == kPadNoProgram || p->program == mtProject.values.lastUsedInstrument)
        return true;
    bool saving = editor && sampleEditor.confirmedDataIsChanged;
    buttons->press(interfaceButtonInstr);
    mtProject.values.lastUsedInstrument = p->program;
    buttons->release(interfaceButtonInstr);
    return !saving;
}

// Edit mode (REC + stopped, or REC alone while playing; 5b-4c): the pad's hit
// goes on its own track at the cursor row, the cursor stays on its column and
// steps down by the edit step. If the pad's track is off screen the view
// scrolls just enough to show it (the cursor follows again on a left / right
// move, as the Tracker's focusOnActual does).
void MpcInput::padStepEntry(int pad, uint8_t velocity)
{
    cPatternEditor& pe = patternEditor;
    int track = mpdjPadStepWrite(pad, pe.trackerPattern.actualStep, velocity);
    if (track < 0)
        return;
    int columns = pe.patternViewMode > 0 ? 8 : 4;
    int first = pe.trackerPattern.firstVisibleTrack;
    if (track < first)
        first = track;
    else if (track >= first + columns)
        first = track - (columns - 1);
    if (first > kAllTracks - columns)
        first = kAllTracks - columns;
    pe.trackerPattern.firstVisibleTrack = (int8_t)(first < 0 ? 0 : first);
    pe.moveCursorByStep();
    pe.refreshPattern();
}

void MpcInput::onPad(uint8_t note, bool down, uint8_t velocity)
{
    if (!down)
        if (int n = padNumber(note))
            trackMute.padUp(n - 1); // ends a momentary mute (does nothing otherwise)
    if (!down && erasePadHeld[note & 127] >= 0)
    {
        mpdjErasePadUp(erasePadHeld[note & 127]);
        erasePadHeld[note & 127] = -1;
        return;
    }
    if (mtInterface.isSamplePlayerScreenActive() && samplePlayback.mpdjSliceUi())
    {
        // 5g-1: on a Slice / Beat Slice program pads select and play slices:
        // bank A pad 1 = slice 1 (bottom left), B = 17-32, C = 33-48
        int n = padNumber(note);
        int slice = padBank * 16 + n - 1;
        if (n && slice < MAX_SLICE_NUMBER)
        {
            if (down && noteDown[kNoteErase])
                samplePlayback.mpdjSliceRemove(slice); // 5g-3: ERASE + pad removes that slice
            else
                samplePlayback.mpdjSlicePad(slice, down, velocity);
        }
        return;
    }
    if (stepSeq && mtInterface.isPatternScreenActive())
    {
        // STEP SEQ (5f-4): pad N = row (bank * 16 + N) of the sound's track;
        // SHIFT + pad = that pad-map pad becomes the sound
        if (!down)
            return;
        int n = padNumber(note);
        if (!n)
            return;
        if (mpcShift)
        {
            mpdjStepSeqSetPad(padIndex(padBank, n));
            showStepSeqPopup();
            return;
        }
        int row = padBank * 16 + n - 1;
        if (mpdjStepSeqToggle(row, velocity) >= 0)
        {
            cPatternEditor& pe = patternEditor;
            const strPadSlot* p = padSlot(mpdjStepSeqPad());
            int columns = pe.patternViewMode > 0 ? 8 : 4;
            int first = pe.trackerPattern.firstVisibleTrack, track = p ? p->track : 0;
            if (track < first)
                first = track;
            else if (track >= first + columns)
                first = track - (columns - 1);
            if (first > kAllTracks - columns)
                first = kAllTracks - columns;
            pe.trackerPattern.firstVisibleTrack = (int8_t)(first < 0 ? 0 : first);
            pe.refreshPattern();
        }
        return;
    }
    if (down && noteDown[kNoteErase] && mtInterface.isPatternScreenActive())
    {
        // ERASE + pad (5f-3): remove the pad's hits (playing: as the playhead
        // passes, while held; stopped: all of them); the pad doesn't play
        if (int n = padNumber(note))
        {
            int pad = padIndex(padBank, n);
            erasePadHeld[note & 127] = (int8_t)pad;
            eraseUsed = true; // an edit-mode ERASE held back does no delete on its release
            if (mpcShift)
            {
                // v1 item 2 (Mike 2026-11-27): SHIFT+ERASE + pad = all of the pad's hits in
                // the current pattern at once, playing or stopped; one UNDO
                if (const char* msg = mpdjErasePadDown(pad, true))
                {
                    patternEditor.refreshPattern(); // the hits go at once: show it
                    mtPopups.show(0, msg);
                    if (trace)
                        printf("input: %s\n", msg);
                }
            }
            else if (mpdjEraseClears())
            {
                // v1 item 2 (Mike 2026-11-27): stopped = clear the pad's assignment; the pad
                // goes dark, its program and hits stay. UNDO: Pad Assign's, and the Pattern
                // screen's next UNDO (Mike 2026-11-30: both)
                strPadMap before = mtProject.pads;
                const char* line2 = nullptr;
                const char* msg = mpdjPadClear(pad, &line2);
                if (memcmp(&before, &mtProject.pads, sizeof before) != 0)
                {
                    char what[24];
                    padName(pad, what);
                    strcat(what, " cleared");
                    padClearSerial = cPadAssign::recordStep(before, what);
                    padClearState = 1;
                    padClearRemember();
                }
                if (msg && line2)
                    mtPopups.show(0, msg, line2);
                else if (msg)
                    mtPopups.show(0, msg);
                if (trace && msg)
                    printf("input: %s%s%s\n", msg, line2 ? " / " : "", line2 ? line2 : "");
            }
            else if (const char* msg = mpdjErasePadDown(pad))
            {
                if (!sequencer.isPlay())
                    patternEditor.refreshPattern(); // Notes mode / slice layer, stopped: at once
                mtPopups.show(0, msg);
            }
        }
        return;
    }
    if (!down && enginePadHeld[note] >= 0)
    {
        mpdjPadRelease(enginePadHeld[note]);
        enginePadHeld[note] = -1;
        return;
    }
    if (down && mtInterface.isTuringScreenActive())
    {
        // Turing Machine (2026-11-16): pad N flips bit N of the register
        if (int n = padNumber(note))
            turing.toggleBit(n - 1);
        return;
    }
    if (down && mtInterface.isTrackMuteScreenActive())
    {
        // Track Mute (5e-1): pad N mutes / unmutes track N, whatever the bank
        if (int n = padNumber(note))
            trackMute.padDown(n - 1); // 5e-2: Latch / Momentary
        return;
    }
    if (down && !mpcShift && padMapElsewhere())
    {
        // v1 item 1 (Mike 2026-11-29; the Song screen since 2026-11-22): the selected
        // bank's pads play as on the Pattern screen's pad map, so you can play along; live
        // REC writes as there. Notes mode too (1c); on a program screen it plays the open
        // program. 16 Levels and the slice layer are the Pattern screen's only.
        // Was: the Tracker's 4x12 grid (the open program at the grid's pitches)
        int n = padNumber(note);
        if (!n)
            return;
        int pad = padIndex(padBank, n);
        if (!selectPadProgram(pad))
            return; // the Sample Editor is saving an applied edit
        enginePadHeld[note] = (int8_t)pad;
        lastEngineNote = note;
        bool levels = mpdjLevelsOn(), slices = mpdjSliceLayerOn();
        mpdjLevelsSet(false);
        mpdjSliceLayerSet(false);
        mpdjNotesProgram(onProgramScreen() ? mtProject.values.lastUsedInstrument : -1);
        const char* msg = mpdjPadPress(pad, velocity);
        mpdjNotesProgram(-1);
        mpdjLevelsSet(levels);
        mpdjSliceLayerSet(slices);
        if (msg)
            mtPopups.show(0, msg);
        return;
    }
    if (down && mtInterface.isPadAssignScreenActive())
    {
        // Pad Assign (5d-1): a hit selects the pad and plays it
        int n = padNumber(note);
        if (!n)
            return;
        int pad = padIndex(padBank, n);
        if (noteDown[kNoteCopy])
        {
            // 5d-4: COPY held = copy the selected pad here, with a copy of its
            // program; SHIFT+COPY = same program
            if (const char* msg = padAssign.copyPad(pad, mpcShift))
                mtPopups.show(0, msg);
            return;
        }
        padAssign.selectPad(pad);
        enginePadHeld[note] = (int8_t)pad;
        lastEngineNote = note;
        bool notes = mpdjNotesOn(), levels = mpdjLevelsOn(), slices = mpdjSliceLayerOn();
        mpdjNotesSet(false); // the pad map's own pad, whatever the Pattern screen's mode
        mpdjLevelsSet(false);
        mpdjSliceLayerSet(false);
        mpdjPadPress(pad, velocity);
        mpdjNotesSet(notes);
        mpdjLevelsSet(levels);
        mpdjSliceLayerSet(slices);
        return;
    }
    if (down && mpcShift && padEngineHere())
    {
        // SHIFT + pad (5g-4): the pads become that pad's slices (the pad-map pad of
        // the bank used before the layer); the same pad again ends it
        int n = padNumber(note);
        if (!n)
            return;
        releaseCoreShift();
        int bank = mpdjSliceLayerOn() && bankBeforeSlices >= 0 ? bankBeforeSlices : padBank;
        int pad = padIndex(bank, n);
        bool was = mpdjSliceLayerOn();
        const char* msg = mpdjSliceLayerToggle(pad);
        if (mpdjSliceLayerOn())
        {
            if (!was)
            {
                if (mpdjNotesOn() && bankBeforeNotes >= 0)
                {
                    bank = bankBeforeNotes;
                    bankBeforeNotes = -1;
                }
                mpdjNotesSet(false);
                mpdjLevelsSet(false);
                bankBeforeSlices = bank;
            }
            padBank = 0; // slices 1-16
        }
        else if (was && bankBeforeSlices >= 0)
        {
            padBank = bankBeforeSlices;
            bankBeforeSlices = -1;
        }
        if (msg)
            mtPopups.show(0, msg);
        patternEditor.showTitleBarPattern(); // the title says how to leave (MVP item 8)
        return;
    }
    if (down && padEngineHere())
    {
        int n = padNumber(note);
        if (!n)
            return;
        int pad = padIndex(padBank, n);
        if (trace)
        {
            const strPadSlot* p = padSlot(pad);
            char name[4];
            padName(pad, name);
            printf("input: pad %s vel %u -> program %02d, track %d, %s\n", name, velocity,
                   p->program == kPadNoProgram ? 0 : p->program + 1, p->track + 1,
                   padIsGate(pad) ? "gate" : "one shot");
        }
        enginePadHeld[note] = (int8_t)pad;
        lastEngineNote = note; // hold a pad + main encoder = its color (5c-2)
        mpdjSetCursorTrack(patternEditor.trackerPattern.actualTrack); // Notes mode's title-bar source
        if (const char* msg = mpdjPadPress(pad, velocity))
            mtPopups.show(0, msg);
        else if (sequencer.isRec())
            patternEditor.refreshPattern(); // show the hit just written
        else if (patternEditor.editMode && !cPatternEditor::keyboardManager.getState())
            padStepEntry(pad, velocity);
        return;
    }
    if (!down)
    {
        if (padHeld[note] >= 0)
        {
            pads->release(padHeld[note]);
            padHeld[note] = -1;
        }
        return;
    }
    int n = padNumber(note);
    if (!n)
        return;
    // MPC pads: 4x4, pad 1 bottom left. Tracker+ pads: 4 rows x 12, index 0 top left.
    int rowFromTop = 3 - (n - 1) / 4;
    int col = (padBank > 2 ? 2 : padBank) * 4 + (n - 1) % 4; // the grid has 3 banks: D = C
    int idx = rowFromTop * 12 + col;
    if (trace)
        printf("input: pad %d (bank %c) -> tracker pad %d\n", n, 'A' + padBank, idx);
    padHeld[note] = (int8_t)idx;
    pads->press(idx);
}

// v1 item 2: the pattern as it was when a pad was cleared (UNDO only takes the clear back
// while the pattern is unchanged: otherwise UNDO is the pattern's, as before)
namespace
{
Sequencer::strPattern padClearPattern;
}

void MpcInput::padClearRemember() { padClearPattern = *sequencer.getActualPattern(); }

bool MpcInput::padClearPatternSame()
{
    return memcmp(&padClearPattern, sequencer.getActualPattern(), sizeof padClearPattern) == 0;
}

void MpcInput::tapButton(int trackerButton, int times)
{
    if (times > 4)
        times = 4;
    for (int i = 0; i < times; i++)
    {
        buttons->press(trackerButton);
        buttons->release(trackerButton);
    }
}

// Q-Links are smooth high-resolution encoders that send several messages per
// small twist: count them up and step once per N messages (kQLinkDiv, scaled
// by MPDJ_QLINK_DIV / 4). The count resets when the direction changes, so
// reversing responds at once.
namespace
{
// Q-Link 1 tracks, 2 rows, 3 cell within the track, 4 value (Mike, step 1b);
// [4] = Q-Link 4 picking an FX type, half the value speed (Mike, step 1d)
constexpr int kQLinkDiv[5] = { 11, 8, 11, 6, 12 };
} // namespace

int MpcInput::divideQLink(int knob, int steps, int divIdx)
{
    int div = (kQLinkDiv[divIdx < 0 ? knob : divIdx] * qlinkDivider + 2) / 4;
    if (div < 1)
        div = 1;
    int& acc = qlinkAcc[knob];
    if ((acc > 0 && steps < 0) || (acc < 0 && steps > 0))
        acc = 0;
    acc += steps;
    int out = acc / div;
    acc -= out * div;
    return out;
}

// Pattern screen: Q-Link 3 steps through the current track's columns as one
// line: Note > Instrument > FX1 > FX2 > the Mic/Vol view's two columns
// (5b-4a2, Mike 2026-11-13). The view follows: the FX columns show the FX view,
// the last two the Mic/Vol view (the Tracker's own, where the FX columns'
// places hold the step's micromove and volume); on Note / Instrument the view
// stays as it is. Same state changes as the Tracker's Note/Instr/FX buttons,
// without their side effects (view-mode changes, popups while held).
void MpcInput::stepEditParam(int steps)
{
    cPatternEditor& pe = patternEditor;
    if (pe.patternViewMode > 0)
    {
        // 8-track view: two columns, Program and the chosen one, in the order drawn
        int shown[2], n = 0;
        for (int p = 0; p < 4 && n < 2; p++)
            if (pe.patternViewMode & (1 << p))
                shown[n++] = p;
        int pos = (n == 2 && pe.editParam == shown[1]) ? 1 : 0;
        int p = pos + (steps > 0 ? 1 : -1);
        if (n == 2 && p >= 0 && p < 2 && p != pos)
            setEditColumn(shown[p], pe.isMicVolView);
        return;
    }
    if (pe.mpdjSixView)
    {
        // six-column view: walk the columns as drawn, Note, Program, Volume,
        // Micromove, FX1, FX2 (Volume = the Mic/Vol view's second column)
        using PE = cPatternEditor;
        static const int kParam[6] = { PE::EditNote, PE::EditInstr, PE::EditFx2, PE::EditFx1, PE::EditFx1, PE::EditFx2 };
        static const bool kMicVol[6] = { false, false, true, true, false, false };
        int pos = pe.editParam < PE::EditFx1 ? pe.editParam
                  : pe.isMicVolView          ? (pe.editParam == PE::EditFx2 ? 2 : 3)
                                             : (pe.editParam == PE::EditFx1 ? 4 : 5);
        int p = pos + steps;
        p = p < 0 ? 0 : p > 5 ? 5 : p;
        if (p != pos)
            setEditColumn(kParam[p], p < 2 ? pe.isMicVolView : kMicVol[p]);
        return;
    }
    // 4-column views (Mike 2026-11-22): the view's own two columns come first, the other
    // view's after them: FX view Note > Program > FX1 > FX2 > Micromove > Volume, Mic/Vol
    // view Note > Program > Micromove > Volume > FX1 > FX2. The view switches as the walk
    // crosses over, so the order is the one of the view last shown on Note / Program
    // (or picked with SHIFT + touch QL3 / Config: walkMicFirst)
    using PE = cPatternEditor;
    if (pe.editParam < PE::EditFx1 || walkMicFirst < 0)
        walkMicFirst = pe.isMicVolView ? 1 : 0;
    bool micFirst = walkMicFirst == 1;
    int pos = pe.editParam < PE::EditFx1 ? (int)pe.editParam
              : (pe.isMicVolView == micFirst ? 2 : 4) + (pe.editParam == PE::EditFx2 ? 1 : 0);
    int p = pos + steps;
    p = p < 0 ? 0 : p > 5 ? 5 : p;
    if (p == pos)
        return;
    if (p < 2)
        setEditColumn(p, pe.isMicVolView);
    else
        setEditColumn((p & 1) ? PE::EditFx2 : PE::EditFx1, p < 4 ? micFirst : !micFirst);
}

void MpcInput::setEditColumn(int param, bool micVol)
{
    cPatternEditor& pe = patternEditor;
    bool viewChanged = micVol != pe.isMicVolView;
    pe.isMicVolView = micVol;
    pe.toggledMicVolOnPress = false;
    if (param != (int)pe.editParam)
        pe.previousEditParam = pe.editParam;
    pe.editParam = (uint8_t)param;
    pe.trackerPattern.selectedParam = (uint8_t)param;
    pe.trackerPattern.mpdjMicVol = micVol;
    if (viewChanged)
        pe.refreshPattern();
    display.refreshControl(pe.patternControl);
    pe.showActualParamOnBar();
    pe.focusOnPattern();
}

// SHIFT + touch Q-Link 3 on the Pattern screen: FX view > Mic/Vol view > all six
// columns (3 tracks; 2026-11-15) > FX view. FX <-> Mic/Vol: the cursor stays in
// the same place (an FX column becomes the Mic/Vol column there); into and out
// of the six-column view it stays on the same cell.
void MpcInput::flipMicVolView()
{
    cPatternEditor& pe = patternEditor;
    releaseCoreShift(); // not a Tracker Shift combo (Shift alone shows the mute buttons)
    uint8_t view = (uint8_t)((pe.mpdjView() + 1) % cPatternEditor::kViewCount);
    pe.mpdjSetView(view);
    walkMicFirst = view == cPatternEditor::kViewMicVol ? 1 : 0; // QL3's order (stepEditParam)
    static const char* const kColumn[5] = { "Note", "Volume", "Micromove", "FX1", "FX2" };
    static char text[48];
    switch (view)
    {
    case cPatternEditor::kViewFx: snprintf(text, sizeof text, "View: FX"); break;
    case cPatternEditor::kViewMicVol: snprintf(text, sizeof text, "View: Micromove / Volume"); break;
    case cPatternEditor::kViewSix: snprintf(text, sizeof text, "View: all six columns"); break;
    default:
        snprintf(text, sizeof text, "View: 8 tracks, Program + %s",
                 kColumn[mtConfig.general.eightViewColumn > 4 ? 0 : mtConfig.general.eightViewColumn]);
    }
    mtPopups.show(0, text);
}

void sendSelection(); // fPatternEdit.cpp: hands the cursor/selection to the sequencer

// Pattern screen, FX column, edit mode: change the effect type (the Tracker's
// "hold FX + turn the jog"), so the main encoder is left for the value.
// Returns false when that doesn't apply (the caller turns the encoder instead).
bool MpcInput::onFxTypeColumn()
{
    cPatternEditor& pe = patternEditor;
    return mtInterface.isPatternScreenActive() && !pe.fillState && pe.selectedPlace < 0 &&
           pe.editMode && !pe.isMicVolView &&
           (pe.editParam == cPatternEditor::EditFx1 || pe.editParam == cPatternEditor::EditFx2);
}

void MpcInput::stepFxType(int steps)
{
    cPatternEditor& pe = patternEditor;
    if (pe.patternViewMode > 0 && !(pe.patternViewMode & (1 << pe.editParam)))
        return; // column hidden in this view: do nothing, as the encoder would
    sendSelection();
    uint8_t fxIndex = pe.editParam == cPatternEditor::EditFx1 ? 1 : 0; // as the core maps it
    const auto& step = sequencer.getPatternToUI()
                         ->track[pe.trackerPattern.actualTrack]
                         .step[pe.trackerPattern.actualStep];
    if (step.fx[fxIndex].type == 0)
    {
        // empty: insert the last used effect first, as the Tracker's FX popup does
        uint8_t name = pe.getPreviousUsedFx();
        sequencer.setSelectionFxType(fxIndex, interfaceGlobals.fxIDs[name > 1 ? name : 2]); // else Volume
    }
    else
    {
        // Stop at the ends instead of wrapping (Mike, step 1d): the list runs
        // Off (name 1) .. last effect. The core steps one name at a time and
        // would go past Off to "none" (empty cell, which the branch above
        // refills) or past the end to "none" as well.
        int name = interfaceGlobals.fxIdToName(step.fx[fxIndex].type);
        int count = interfaceGlobals.fxNameCount(); // 0 = the list has no zero padding
        int last = (count ? count : FX_COUNT) - 1;
        int dir = steps > 0 ? 1 : -1;
        for (int n = abs(steps); n > 0 && name + dir >= 1 && name + dir <= last; n--, name += dir)
            sequencer.changeSelectionFxType(fxIndex, dir);
    }
    pe.showActualParamOnBar();
    pe.showFxInfo();
    pe.refreshPattern();
}

// Q-Link mode 1 (navigate). Q-Links 1-2 move around the sheet, 3-4 work on
// the selected cell:
//   1 = tracks left/right (the Tracker's Left/Right move a whole track)
//   2 = rows up/down (clockwise = down the pattern)
//   3 = Note > Instrument > FX1 > FX2 within the track (Pattern screen);
//       elsewhere left/right like Q-Link 1
//   4 = the selected cell's value (same as the main encoder); on an FX column
//       in edit mode, the effect TYPE (the main encoder changes its value)
//   Song screen (Mike's labels, 2026-11-12): 3 = jump between the song grid,
//       the pattern list and the tempo; 4 = the selected slot's pattern number
//       on the list (edit mode), the value elsewhere
//   Sample Loader / File screen: 2 = jump kListJump rows, 4 = one row
// Song screen, Q-Link 3: one area per step (song grid > pattern list > tempo).
// Left / Right already move between the areas except from the grid, where Right
// walks the tracks first, so that step jumps straight to the list. Outside edit
// mode the grid can't be entered (the Tracker's own rule).
void MpcInput::songJumpArea(int steps)
{
    for (int i = 0; i < abs(steps); i++)
    {
        if (steps > 0 && songEditor.selectedPlace == 0)
        {
            songEditor.selectedPlace = 1;
            songEditor.activateLabelsBorder();
        }
        else
            tapButton(steps > 0 ? interfaceButtonRight : interfaceButtonLeft, 1);
    }
}

void MpcInput::onRelative(uint8_t cc, uint8_t value)
{
    int steps = relSteps(value);
    if (!steps)
        return;
    if (cc == kCcMainEncoder)
    {
        if (repeatHeld)
        {
            turnRepeatDivision(steps); // NOTE REPEAT held: the division (5b-7b)
            return;
        }
        if (noteDown[53] && metroPress)
        {
            // SHIFT + TAP TEMPO held + main encoder: metronome volume (Config >
            // Metronome > Volume, 0-100), any screen; the release then doesn't toggle it
            metroTurned = true;
            int v = mtConfig.metronome.volume + steps * 2;
            mtConfig.metronome.volume = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            engine.setMetronomeGain();
            static char msg[32];
            snprintf(msg, sizeof msg, "Metronome volume %u", mtConfig.metronome.volume);
            mtPopups.show(0, msg);
            if (trace)
                printf("input: %s\n", msg);
            return;
        }
        if (noteDown[53] && !mpcShift)
        {
            // TAP TEMPO held + main encoder: project swing, any screen. The turn
            // cancels the press's tempo lock and starts the taps over
            tapHoldMs = 0;
            tapCount = 0;
            songEditor.mpdjChangeSwing(steps);
            if (mtInterface.isSongScreenActive())
                songEditor.mpdjShowSwing();
            static char msg[24];
            if (mtProject.mpdjSwing <= kSwingMin)
                snprintf(msg, sizeof msg, "Swing off");
            else
                snprintf(msg, sizeof msg, "Swing %u%%", mtProject.mpdjSwing);
            mtPopups.show(0, msg);
            return;
        }
        if (turnHeldPadColor(steps))
            return; // a pad held on the pad map: its color (5c-2)
        if (levelsHeld && (mtInterface.isPatternScreenActive() || mtInterface.isTuringScreenActive()))
        {
            // 16 LEVELS held on the Pattern screen (any pad mode): the project
            // scale; + SHIFT: the root, i.e. the key (5b-8b, Mike 2026-11-14).
            // Also on the Turing screen (Mike 2026-11-22), which writes its notes
            // in the project's key: the track is rewritten in the new key
            turnNotesScale(steps);
            if (mtInterface.isTuringScreenActive())
                turing.keyChanged();
            return;
        }
        if (!pointScreenZoom(steps))
            turnValue(steps);
        return;
    }
    if (cc < kCcQLink1 || cc >= kCcQLink1 + 4)
        return;
    int knob = cc - kCcQLink1;
    if (qlinkMode == 4 && !MPDJ_QLINK_MODE4)
    {
        inputKnobTurn(knob, steps); // MVP item 2: mode 4 = Input on every screen
        return;
    }
    if (cPatternEditor::keyboardManager.getState() && knob <= 1 && (qlinkMode == 1 || qlinkMode == 4))
    {
        // the on-screen keyboard (naming): QL1 = left / right, QL2 = up / down, one
        // key per step on every screen (Mike 2026-11-15); up from the top row goes
        // into the name, where left / right move the text cursor
        steps = divideQLink(knob, steps, knob == 0 ? 0 : 1);
        for (int i = 0; i < abs(steps); i++)
            cPatternEditor::keyboardManager.makeMove(knob == 0 ? (steps > 0 ? 'd' : 'a') : (steps > 0 ? 's' : 'w'));
        return;
    }
    if (fxListOpen())
    {
        // the effect list scrolls on Q-Link 2 and 4 (and the main encoder)
        if (knob == 1 || knob == 3)
        {
            steps = divideQLink(knob, steps, knob == 1 ? 1 : 4);
            if (steps)
                encoder->turn(steps);
        }
        return;
    }
    if (MPDJ_QLINK_MODE4 && qlinkMode == 4 && quickControlsHere())
    {
        quickControlTurn(knob, steps);
        return;
    }
    if ((qlinkMode == 1 || qlinkMode == 4) && pointScreenTurn(knob, steps))
        return; // mode 4 away from the Pattern grid navigates as mode 1
    if (qlinkScreenMode())
    {
        qlinkScreenTurn(knob, steps);
        return;
    }
    if (knob == 3 && onFxTypeColumn())
    {
        steps = divideQLink(4, steps);
        if (steps)
            stepFxType(steps);
        return;
    }
    if (valueScreenTurn(knob, steps))
        return; // Q-Link rethink 0b: value, mixer and Performance screens
    if (gridScreenTurn(knob, steps))
        return; // Q-Link rethink 0c: Pad Assign, generators, Track Mute
    steps = divideQLink(knob, steps);
    if (!steps)
        return;
    bool song = mtInterface.isSongScreenActive();
    switch (knob)
    {
        case 0: tapButton(steps > 0 ? interfaceButtonRight : interfaceButtonLeft, abs(steps)); break;
        case 1:
        {
            bool list = mtInterface.isSampleLoaderScreenActive() || mtInterface.isFileScreenActive();
            tapButton(steps > 0 ? interfaceButtonDown : interfaceButtonUp, abs(steps) * (list ? kListJump : 1));
            break;
        }
        case 2:
            if (mtInterface.isPatternScreenActive() && patternEditor.fillState == 0 &&
                patternEditor.selectedPlace < 0)
                stepEditParam(steps);
            else if (song)
                songJumpArea(steps);
            else
                tapButton(steps > 0 ? interfaceButtonRight : interfaceButtonLeft, abs(steps));
            break;
        case 3:
            if (song && songEditor.selectedPlace == 1 && songEditor.editMode)
                songEditor.changeSelectedPlayListPattern(steps);
            else
                turnValue(steps);
            break;
    }
}

// ---------------------------------------------------------------- value screens (Q-Link rethink, MVP 0b)
// Mike, 2026-11-27: QL1 = horizontal, QL2 = vertical, QL3 = horizontal fine,
// QL4 = vertical fine. On screens of parameters (the Master pages, Program
// Parameters / Effects / Envelopes / Automation, the Sample Recorder) QL1 picks
// the parameter (the screen's Left / Right) and QL2 turns its value, as a bar
// moves up and down; QL4 turns it in fine steps; QL3 = QL1 (Mike 2026-11-28). The Tracker
// screens don't say which values are short lists, so "coarse" is by speed: a
// slow QL2 turn moves one step per screen-button value step, a fast one five;
// QL4 always one, at half that speed.
// The mixer pages (Track Mixer 1-8 / 9-16, Global Mixer) have no Left / Right:
// a channel is edited while its screen button is held. QL1 picks the channel
// (a red box around its label), QL2 / QL4 hold that button and turn its level;
// the turn sets the screen's "ignore the release" flag, so the release doesn't
// mute it. Performance: QL1 track, QL2 FX row, QL4 value as before; QL3 = QL1.
int MpcInput::valueScreen()
{
    if (mtInterface.isMasterScreenActive())
    {
        if (masterParams.keyboardManager.getState())
            return 0; // naming a track: as before
        if (masterParams.displayType == cMasterParams::displayMode::mixer)
            return 2;
        if (masterParams.displayType == cMasterParams::displayMode::mixerDelayReverb)
            return 3;
        return 1;
    }
    if (mtInterface.isInstrumentParamsScreenActive() || mtInterface.isSampleRecorderScreenActive())
        return 1;
    if (mtInterface.isPerformanceModeScreenActive())
        return 4;
    return 0;
}

bool MpcInput::valueScreenTurn(int knob, int steps)
{
    int kind = valueScreen();
    if (kind == 0)
        return false;
    if (knob == 2)
        knob = 0; // QL3 mirrors QL1 (Mike 2026-11-28)
    if (kind == 4)
    {
        if (knob != 0)
            return false; // Performance: QL2 / QL4 as before
        steps = divideQLink(knob, steps);
        if (steps)
            tapButton(steps > 0 ? interfaceButtonRight : interfaceButtonLeft, abs(steps)); // the track
        return true;
    }
    uint32_t now = platform.getTimer()->millis();
    if (kind == 2 || kind == 3)
    {
        int count = kind == 2 ? 8 : 4; // Global Mixer: Delay, Reverb, Dry mix, Line in
        if (mixerChannel >= count)
            mixerChannel = count - 1;
        if (knob == 0)
        {
            steps = divideQLink(knob, steps);
            if (!steps)
                return true;
            mixerChannel += steps;
            if (mixerChannel < 0)
                mixerChannel = 0;
            if (mixerChannel >= count)
                mixerChannel = count - 1;
            if (qlinkHeld >= 0)
                releaseQLinkButton();
            updateQLinkBox();
            if (trace)
                printf("input: mixer channel %d\n", mixerChannel + 1);
            return true;
        }
    }
    else if (knob == 0)
    {
        steps = divideQLink(knob, steps);
        if (steps)
            tapButton(steps > 0 ? interfaceButtonRight : interfaceButtonLeft, abs(steps)); // the screen's Left / Right picks the parameter
        return true;
    }
    int div = knob == 1 ? 3 : 4; // QL2 at the value speed, QL4 at half of it
    uint32_t dt = now - pointMsgMs[knob];
    pointMsgMs[knob] = now;
    steps = divideQLink(knob, steps, div);
    if (!steps)
        return true;
    if (knob == 1 && dt < pointFastMs * 2)
        steps *= 5; // a fast QL2 turn: coarse
    if (kind == 2 || kind == 3)
        holdScreenButton(interfaceButton0 + mixerChannel);
    qlinkTurnMs = now;
    turnValue(steps);
    if (trace)
        printf("input: value knob %d %+d (%u ms)\n", knob + 1, steps, (unsigned)dt);
    return true;
}

// ---------------------------------------------------------------- grid screens (Q-Link rethink, MVP 0c)
// Mike, 2026-11-27. Pad Assign: QL1 = previous / next pad in the bank (selected,
// not played: pads and touch still pick a pad directly), QL2 = the setting list
// on the right (down = the next setting), QL4 = its value, QL3 = QL1 (Mike
// 2026-11-28). Turing Machine and Drum Grid (Mike 2026-11-28): QL2 / QL4 move
// through the setting list, QL1 / QL3 change the value; the main encoder is unchanged.
// Track Mute: pads and touch only, all four knobs off.
bool MpcInput::gridScreenTurn(int knob, int steps)
{
    bool assign = mtInterface.isPadAssignScreenActive();
    bool generator = mtInterface.isTuringScreenActive() || mtInterface.isDrumGridScreenActive();
    if (mtInterface.isTrackMuteScreenActive())
        return true;
    if (!assign && !generator)
        return false;
    if (generator)
    {
        // Mike 2026-11-28: QL2 / QL4 move through the setting list, QL1 / QL3 change the value
        if (knob == 1 || knob == 3)
        {
            steps = divideQLink(knob, steps, 1);
            if (steps)
                tapButton(steps > 0 ? interfaceButtonRight : interfaceButtonLeft, abs(steps)); // the next setting
        }
        else
        {
            steps = divideQLink(knob, steps, 3);
            if (steps)
                turnValue(steps); // changeValue
        }
        return true;
    }
    if (knob == 2)
        knob = 0; // Pad Assign: QL3 mirrors QL1 (Mike 2026-11-28)
    if (knob == 3)
    {
        steps = divideQLink(knob, steps);
        if (steps)
            turnValue(steps); // the screen's value (5d-2)
        return true;
    }
    steps = divideQLink(knob, steps);
    if (!steps)
        return true;
    if (knob == 0)
    {
        int sel = padAssign.selectedPad(), bank = sel / 16, n = sel % 16 + steps;
        padAssign.selectPad(bank * 16 + (n < 0 ? 0 : n > 15 ? 15 : n));
        if (trace)
        {
            char name[8];
            padName(padAssign.selectedPad(), name);
            printf("input: pad assign pad %s\n", name);
        }
    }
    else
        padAssign.moveParam(steps);
    return true;
}

// ---------------------------------------------------------------- input monitoring (MVP item 2)
// Mike, 2026-11-28: the Global Mixer's Line In channel is the Input. Q-Link
// mode 4 controls it from any screen: QL1 = Monitor Off / On / Auto (touch =
// Off <-> On), QL2 = its level, QL3 = delay send, QL4 = reverb send; a popup on
// every turn. Auto = on only while recording (the Sample Recorder recording,
// or live REC while playing). The mode is global (Config), Off by default; the
// level and sends are the project's (Line In volume / sends, as before). The
// input never goes into exports (the exporter mutes it: disableLineInImpact).
// A tap on the Global Mixer's Input mute sets the mode to On / Off.
namespace
{
const char* const kMonitorNames[] = { "Off", "On", "Auto" };

bool inputRecording()
{
    return recorder.isRecordingActive() || mpdjTakeActive() || (sequencer.isRec() && sequencer.isPlay());
}
} // namespace

void MpcInput::applyInputMonitor()
{
    if (AudioStream::renderMode)
        return; // exporting: the exporter keeps the input out
    uint8_t mode = mtConfig.general.inputMonitor;
    uint8_t mute = (mode == 1 || (mode == 2 && inputRecording())) ? 0 : 1;
    if (mtProject.values.lineInMute != mute)
    {
        mtProject.values.lineInMute = mute;
        engine.refreshLineInStreamVolume();
        engine.refreshLineInStreamDelaySend();
        engine.refreshLineInStreamReverbSend();
        if (mtInterface.isMasterScreenActive() &&
            masterParams.displayType == cMasterParams::displayMode::mixerDelayReverb)
            masterParams.showMixerDelayReverbScreen();
    }
    monitorMuteSet = mute;
}

void MpcInput::pollInputMonitor()
{
    if (monitorMuteSet <= 1 && mtProject.values.lineInMute != monitorMuteSet && !AudioStream::renderMode &&
        mtInterface.isMasterScreenActive())
    {
        // a tap on the Global Mixer's Input mute: that sets the mode (On / Off)
        mtConfig.general.inputMonitor = mtProject.values.lineInMute ? 0 : 1;
        saveConfig();
        monitorMuteSet = mtProject.values.lineInMute;
    }
    applyInputMonitor();
}

void MpcInput::inputMonitorPopup(const char* line2)
{
    mtPopups.show(0, "Input", line2);
    if (trace)
        printf("input: Input %s\n", line2);
}

void MpcInput::inputKnobTurn(int knob, int steps)
{
    if (knob == 0)
        steps = divideQLink(knob, steps, 1); // the mode: one per 8 messages
    else
    {
        // level and sends (0-100): one per message, three when turned fast
        uint32_t now = platform.getTimer()->millis();
        if (now - pointMsgMs[knob] < pointFastMs * 2)
            steps *= 3;
        pointMsgMs[knob] = now;
    }
    if (!steps)
        return;
    static char text[32];
    if (knob == 0)
    {
        int m = mtConfig.general.inputMonitor + (steps > 0 ? 1 : -1);
        mtConfig.general.inputMonitor = (uint8_t)(m < 0 ? 0 : m > 2 ? 2 : m);
        saveConfig();
        applyInputMonitor();
        snprintf(text, sizeof text, "Monitor %s", kMonitorNames[mtConfig.general.inputMonitor]);
    }
    else if (knob == 1)
    {
        int v = mtProject.values.lineInVolume + steps;
        mtProject.values.lineInVolume =
          (uint8_t)(v < LINE_IN_VOLUME_MIN ? LINE_IN_VOLUME_MIN : v > LINE_IN_VOLUME_MAX ? LINE_IN_VOLUME_MAX : v);
        snprintf(text, sizeof text, "Level %.1f dB", masterParams.calcLevelDecybelValue(mtProject.values.lineInVolume));
    }
    else
    {
        uint8_t& send = knob == 2 ? mtProject.values.lineInDelaySend : mtProject.values.lineInReverbSend;
        int v = send + steps;
        send = (uint8_t)(v < 0 ? 0 : v > LINE_IN_SEND_MAX ? LINE_IN_SEND_MAX : v);
        // a send above 0 is on, at 0 off (its own mute was SHIFT + its label only)
        (knob == 2 ? mtProject.values.lineInDelaySendMute : mtProject.values.lineInReverbSendMute) = send == 0;
        snprintf(text, sizeof text, "%s send %d", knob == 2 ? "Delay" : "Reverb", send);
    }
    if (knob > 0)
    {
        newFileManager.setProjectStructChanged();
        engine.refreshLineInStreamVolume();
        engine.refreshLineInStreamDelaySend();
        engine.refreshLineInStreamReverbSend();
        if (mtInterface.isMasterScreenActive() &&
            masterParams.displayType == cMasterParams::displayMode::mixerDelayReverb)
            masterParams.showLineInVolumeBar();
    }
    inputMonitorPopup(text);
}

void MpcInput::inputKnobTouch(int knob, bool down)
{
    qlinkTouched[knob] = false;
    if (!down || knob != 0)
        return;
    mtConfig.general.inputMonitor = mtConfig.general.inputMonitor == 1 ? 0 : 1;
    saveConfig();
    applyInputMonitor();
    static char text[24];
    snprintf(text, sizeof text, "Monitor %s", kMonitorNames[mtConfig.general.inputMonitor]);
    inputMonitorPopup(text);
}

// ---------------------------------------------------------------- Q-Link modes
// Q-LINK cycles 1 > 2 > 3 > 4; mode 4 = quick controls (see quickControlTurn). In modes 2 and 3 the four knobs stand for the screen buttons
// under the red box (1-4 or 5-8): touching a knob holds that screen button,
// turning it holds the button and turns the jog, which is how the Tracker+
// changes the parameter above a button. When a finger on the label holds the
// button instead, a popup in the middle of the screen repeats the label while
// its value changes, since the finger covers it.
namespace
{
constexpr uint32_t kQLinkReleaseMs = 600; // untouched knob: let go of its button after this
constexpr uint32_t kValuePopupMs = 1500;
constexpr int kQLinkModes = 4; // mode 4 = Input (MVP item 2); MPDJ_QLINK_MODE4 = the old quick controls
} // namespace

void MpcInput::cycleQLinkMode(int dir)
{
    setQLinkMode((qlinkMode - 1 + kQLinkModes + dir) % kQLinkModes + 1, true);
}

// Modes 2-3 act on the screen buttons, except on screens whose buttons are
// all one-press actions with no value to turn: there the knobs navigate as in
// mode 1 and the red box goes away (Mike, step 2 test: the Pattern screen's
// second page, Render / Invert / Duplicate / Expand / Shrink / Copy / Paste).
bool MpcInput::qlinkScreenMode()
{
    if (qlinkMode == 1 || qlinkMode == 4)
        return false;
    if (mtInterface.isPatternScreenActive() && patternEditor.actualActionButtonsPage != 0)
        return false;
    return true;
}

void MpcInput::updateQLinkBox()
{
    int group = qlinkScreenMode() ? qlinkMode - 2 : -1;
    if (group < 0 && (qlinkMode == 1 || (qlinkMode == 4 && MPDJ_QLINK_MODE4)))
    {
        int kind = valueScreen();
        if (kind == 2 || kind == 3)
        {
            int count = kind == 2 ? 8 : 4;
            if (mixerChannel >= count)
                mixerChannel = count - 1;
            group = 2 + mixerChannel; // 0b: one label, the channel QL2 / QL4 turn
        }
    }
    if (group == boxGroup || !disp)
        return;
    boxGroup = group;
    disp->overlay().setBoxGroup(group);
    disp->requestRedraw();
}

void MpcInput::setQLinkMode(int mode, bool announce)
{
    releaseQLinkButton();
    memset(qlinkTouched, 0, sizeof qlinkTouched);
    memset(qlinkAcc, 0, sizeof qlinkAcc);
    qlinkMode = mode;
    updateQLinkBox();
    setQLinkLeds();
    if (announce)
    {
        static const char* const kNames[] = { "", "Q-Links: navigate", "Q-Links: buttons 1-4",
                                              "Q-Links: buttons 5-8",
                                              MPDJ_QLINK_MODE4 ? "Q-Links: quick controls" : "Q-Links: Input" };
        mtPopups.show(0, kNames[mode]);
    }
    if (trace)
        printf("input: Q-Link mode %d\n", mode);
}

void MpcInput::holdScreenButton(int trackerButton)
{
    if (qlinkHeld == trackerButton)
        return;
    releaseQLinkButton();
    qlinkHeld = trackerButton;
    buttons->press(trackerButton);
}

void MpcInput::releaseQLinkButton()
{
    if (qlinkHeld < 0)
        return;
    buttons->release(qlinkHeld);
    qlinkHeld = -1;
}

void MpcInput::qlinkTouch(int knob, bool down)
{
    if (knob == 2 && down && mpcShift && mtInterface.isPatternScreenActive() &&
        !patternEditor.fillState && patternEditor.selectedPlace < 0 &&
        !mtPopups.isNoteKeyboardPopupActive() && mtPopups.getStepPopupState() == stepPopupNone)
    {
        flipMicVolView(); // 5b-4a2, every Q-Link mode
        qlinkTouched[knob] = false;
        return;
    }
    if (qlinkMode == 4 && !MPDJ_QLINK_MODE4)
    {
        inputKnobTouch(knob, down);
        return;
    }
    if ((qlinkMode == 1 || qlinkMode == 4) && pointScreenTouch(knob, down))
        return;
    if (!qlinkScreenMode())
    {
        qlinkTouched[knob] = false;
        return; // mode 1: touch does nothing (yet)
    }
    int target = interfaceButton0 + (qlinkMode - 2) * 4 + knob;
    qlinkTouched[knob] = down;
    if (down)
        holdScreenButton(target);
    else if (qlinkHeld == target)
        releaseQLinkButton();
}

void MpcInput::qlinkScreenTurn(int knob, int steps)
{
    steps = divideQLink(knob, steps, 3); // value speed for all four
    if (!steps)
        return;
    holdScreenButton(interfaceButton0 + (qlinkMode - 2) * 4 + knob);
    qlinkTurnMs = platform.getTimer()->millis();
    turnValue(steps);
}

// Q-Link mode 4, quick controls (Mike 2026-11-15; mpdjQuick.h): on the Pattern
// grid each knob writes its effect (Config > Q-Links) into the step under the
// cursor, or into the marked steps; a popup shows the effect and the value (for
// Config's Popup time). Elsewhere (other screens, Fill, a selected label,
// popups) mode 4 navigates as mode 1.
bool MpcInput::quickControlsHere()
{
    return mtInterface.isPatternScreenActive() && patternEditor.fillState == 0 &&
           patternEditor.selectedPlace < 0 && !mtPopups.isNoteKeyboardPopupActive() &&
           mtPopups.getStepPopupState() == stepPopupNone && !cPatternEditor::keyboardManager.getState();
}

void MpcInput::quickControlTurn(int knob, int steps)
{
    steps = divideQLink(knob, steps, 3); // the value speed of modes 2-3
    if (!steps)
        return;
    const char *line1, *line2;
    patternEditor.mpdjQuickControl((uint8_t)knob, steps, &line1, &line2);
    mtPopups.show(0, line1, line2);
    if (trace)
        printf("input: quick control %d %+d: %s / %s\n", knob + 1, steps, line1, line2);
}

// Turn the jog; when a finger on a label holds its screen button, show that
// label big, since the finger covers it. A Q-Link turn alone shows no popup:
// the label stays in view (Mike, step 2 test).
void MpcInput::turnValue(int steps)
{
    encoder->turn(steps);
    if (touchedButton >= interfaceButton0 && touchedButton <= interfaceButton7)
        showValuePopup(touchedButton - interfaceButton0);
}

void MpcInput::showValuePopup(int label)
{
    popupUntilMs = platform.getTimer()->millis() + kValuePopupMs;
    if (popupShown == label || !disp)
        return;
    popupShown = label;
    disp->overlay().setPopupLabel(label);
    disp->requestRedraw();
}

void MpcInput::pollQLinks()
{
    updateQLinkBox(); // follows screen and page changes
    uint32_t now = platform.getTimer()->millis();
    if (qlinkHeld >= 0 && now - qlinkTurnMs > kQLinkReleaseMs)
    {
        bool touched = false;
        for (bool t : qlinkTouched)
            touched |= t;
        if (!touched)
            releaseQLinkButton();
    }
    // The copy follows the label by itself: a value change redraws the frame.
    if (popupShown >= 0 && disp && (int32_t)(now - popupUntilMs) > 0)
    {
        popupShown = -1;
        disp->overlay().setPopupLabel(-1);
        disp->requestRedraw();
    }
}

// ---------------------------------------------------------------- waveform screens (Q-Link rethink, MVP 0a)
// Mike, 2026-11-27 (planning session, Option A): on the waveform screens the
// Q-Links follow the same rule as everywhere: QL1 = horizontal coarse, QL2 =
// vertical coarse, QL3 = horizontal fine, QL4 = vertical fine. Every point on a
// waveform moves horizontally, so:
//   QL1 = move the selected point (speed-scaled: slow = 1/8 screen pixel at the
//         current zoom, normal = 1 pixel, fast = 4 pixels)
//   QL2 = pick the point (walks the screen's points left to right; its label
//         gets the frame and the view follows it when it's off screen)
//   QL3 = move the selected point at the finest step
//   QL4 = zoom (as the main encoder)
// Touching QL1 / QL3 selects the point's label and centres the view on it;
// touching QL2 / QL4 does nothing. Touching a point's label on the screen
// selects that point too. The pick is remembered per screen for the session,
// starting on the first point (Start).
// Points per screen:
//   1-shot, Sample Editor: Start, End
//   loop modes: Start, Loop start, Loop end, End; with Loop Sync on Loop end
//     becomes the Loop Sync length (Loop End follows Loop Start)
//   granular: Position, Length, Shape, Loop (Shape / Loop step through lists)
//   wavetable: Position, Window size
//   slice page (5g): slice 1 .. slice N, then End (samplePlayback.mpdjSlicePick)
// Modes 2-3 keep working on these screens as before.
namespace
{
// How a point turns:
//   Scaled = by turn speed (fine / coarse / fast, see turnPoint)
//   Fine   = always the finest step, one per message
//   Plain  = one step per message (short lists: wavetable window size)
//   Slow   = a short list at the screen-button value speed (granular Shape, Loop)
//   Slower = half that speed
//   Sync   = the Loop Sync length (samplePlayback.mpdjLoopSyncTurn), value speed
//   SyncSlow = the same at half speed
enum class Knob : uint8_t { Scaled, Fine, Plain, Slow, Slower, Sync, SyncSlow };

enum PointScreen : uint8_t { kPsOneShot, kPsLoop, kPsGranular, kPsWavetable, kPsEditor, kPsSlices, kPsCount };

struct Point
{
    int button = -1;          // the Tracker screen button (label) of the point
    uint16_t* value = nullptr; // the point itself (nullptr: a list value, no view to follow)
    Knob coarse = Knob::Scaled, fine = Knob::Fine; // QL1, QL3
};

struct PointMap
{
    PointScreen screen = kPsOneShot;
    Point point[4];
    int count = 0;
    int zoomButton = -1;                // -1 = no Zoom label (directZoom / slices zoom without one)
    bool* fine = nullptr;               // the screen's mpdjFineStep flag (nullptr: none)
    strZoomParams* zoom = nullptr;      // nullptr: no zoom on this screen
    uint8_t* refreshSpectrum = nullptr;
    uint8_t* refreshPoints = nullptr;
    bool listSelected = false;          // play mode / effect list is the selected item
    uint32_t sampleLength = 0;          // frames, for the zoom steps
    bool slices = false;                // MPDJ (5g): Slice / Beat Slice: samplePlayback.mpdjSlice* do the work
    bool directZoom = false;            // 5g-6: zoom without a Zoom label (loop modes: label 6 = Loop Sync)

    void add(int button, uint16_t* value, Knob coarse = Knob::Scaled, Knob fine = Knob::Fine)
    {
        Point& p = point[count++];
        p.button = button;
        p.value = value;
        p.coarse = coarse;
        p.fine = fine;
    }
};

bool pointMap(PointMap& m)
{
    if (mtInterface.isSamplePlayerScreenActive())
    {
        cSamplePlayback& sp = samplePlayback;
        strInstrument* ins = sp.editorInstrument;
        if (!ins || !ins->isActive)
            return false;
        m.listSelected = sp.selectedPlace == 6;
        if (sp.loadedInstrumentType == mtSampleTypeWavetable)
        {
            m.screen = kPsWavetable;
            m.add(interfaceButton1, nullptr, Knob::Scaled, Knob::Fine);  // Position (window); fine = one window per message
            m.add(interfaceButton2, nullptr, Knob::Plain, Knob::Slower); // Window size: a few sizes
            return true;
        }
        if (sp.loadedInstrumentType != mtSampleTypeWaveFile)
            return false;
        if (ins->playMode == playModeGranular)
        {
            m.screen = kPsGranular;
            m.add(interfaceButton1, &ins->granular.currentPosition); // Position
            m.add(interfaceButton2, &ins->granular.grainLength);     // Length
            m.add(interfaceButton3, nullptr, Knob::Slow, Knob::Slower); // Shape
            m.add(interfaceButton4, nullptr, Knob::Slow, Knob::Slower); // Loop
            return true; // no zoom on this screen
        }
        bool loop = ins->playMode == playModeLoopForward || ins->playMode == playModeLoopBackward ||
                    ins->playMode == playModePingpong;
        if (sp.mpdjSliceUi())
        {
            m.screen = kPsSlices;
            m.slices = true;
            m.zoom = &sp.zoom;
            m.refreshSpectrum = &sp.refreshSpectrum;
            m.refreshPoints = &sp.refreshSlicePoints;
            m.sampleLength = ins->sample.length;
            return true;
        }
        if (!loop && ins->playMode != playModeSingleShot)
            return false;
        m.screen = loop ? kPsLoop : kPsOneShot;
        m.add(interfaceButton1, &ins->startPoint);
        if (loop)
        {
            m.add(interfaceButton2, &ins->loopPoint1);
            if (mtProject.programs.slot[mtProject.values.lastUsedInstrument].loopSync)
                m.add(interfaceButton3, &ins->loopPoint2, Knob::Sync, Knob::SyncSlow); // Loop Sync on: the length
            else
                m.add(interfaceButton3, &ins->loopPoint2);
            m.directZoom = true; // 5g-6: label 6 is Loop Sync
        }
        else
            m.zoomButton = interfaceButton5;
        m.add(interfaceButton4, &ins->endPoint);
        m.fine = &sp.mpdjFineStep;
        m.zoom = &sp.zoom;
        m.refreshSpectrum = &sp.refreshSpectrum;
        m.refreshPoints = &sp.refreshPoints;
        m.sampleLength = ins->sample.length;
        return true;
    }
    if (mtInterface.isSampleEditorScreenActive())
    {
        cSampleEditor& se = sampleEditor;
        // currentEffect is null while start() is showing a popup instead of the screen
        if (se.screenType != cSampleEditor::mainScreen || !se.currentEffect || !se.editorInstrument->isActive)
            return false;
        m.screen = kPsEditor;
        m.add(interfaceButton0, &se.selection.startPoint);
        m.add(interfaceButton1, &se.selection.endPoint);
        m.zoomButton = interfaceButton2;
        m.fine = &se.mpdjFineStep;
        m.zoom = &se.zoom;
        m.refreshSpectrum = &se.needRefreshSpectrum;
        m.refreshPoints = &se.needRefreshPoints;
        m.listSelected = se.selectedPlace[cSampleEditor::mainScreen] == cSampleEditor::effectButton;
        m.sampleLength = se.editorInstrument->sample.length;
        return true;
    }
    return false;
}

// Bring a point into view when it's outside the shown part of the waveform
void followPoint(PointMap& m, const Point& p, bool centre)
{
    if (!m.zoom || !p.value)
        return;
    int32_t v = *p.value;
    if (!centre && v >= m.zoom->zoomStart && v <= m.zoom->zoomEnd)
        return;
    m.zoom->zoomPosition = *p.value;
    m.zoom->lastChangedPoint = 0;
    *m.refreshSpectrum = 1;
    *m.refreshPoints = 1;
}
} // namespace

int& MpcInput::pointPickFor(int screen)
{
    static int pick[kPsCount] = {};
    return pick[screen < 0 || screen >= kPsCount ? 0 : screen];
}

// A finger on a point's label selects that point for QL1 / QL3 (Mike 2026-11-27)
void MpcInput::pointLabelTouched(int button)
{
    if (qlinkMode != 1 && qlinkMode != 4)
        return;
    PointMap m;
    if (!pointMap(m) || m.slices)
        return; // the slice page reads its labels itself (selectedPlace)
    for (int i = 0; i < m.count; i++)
        if (m.point[i].button == button)
        {
            pointPickFor(m.screen) = i;
            return;
        }
}

// The point QL1 / QL3 move: the remembered pick, clamped to this screen's list
static int pickedPoint(const PointMap& m, int& pick)
{
    if (pick < 0)
        pick = 0;
    if (pick >= m.count)
        pick = m.count - 1;
    return pick;
}

void MpcInput::turnPoint(const void* map, int knob, int steps, bool fineKnob)
{
    const PointMap& m = *static_cast<const PointMap*>(map);
    const Point& p = m.point[pickedPoint(m, pointPickFor(m.screen))];
    Knob kind = fineKnob ? p.fine : p.coarse;
    uint32_t now = platform.getTimer()->millis();
    uint32_t dt = now - pointMsgMs[knob];
    pointMsgMs[knob] = now;
    qlinkTurnMs = now;
    if (kind == Knob::Sync || kind == Knob::SyncSlow)
    {
        // Loop Sync on: Loop End follows Loop Start; the knob steps the length (5g-6)
        steps = divideQLink(knob, steps, kind == Knob::Sync ? 3 : 4);
        if (steps)
        {
            holdScreenButton(p.button); // the Loop End label shows where it lands
            samplePlayback.mpdjLoopSyncTurn(steps);
        }
        return;
    }
    if (kind == Knob::Slow || kind == Knob::Slower)
    {
        // screen-button value speed (kQLinkDiv[3]), or half of it (kQLinkDiv[4] = twice the messages)
        steps = divideQLink(knob, steps, kind == Knob::Slow ? 3 : 4);
        if (!steps)
            return;
    }
    holdScreenButton(p.button);
    if (kind == Knob::Plain || kind == Knob::Slow || kind == Knob::Slower)
        turnValue(steps); // a short list of values: one per message
    else if (kind == Knob::Fine || dt >= pointFineMs)
    {
        if (m.fine)
            *m.fine = true; // one point unit per message
        turnValue(steps);
        if (m.fine)
            *m.fine = false;
    }
    else if (m.fine)
        turnValue(dt < pointFastMs ? steps * 4 : steps); // screen pixels
    else
        turnValue(dt < pointFastMs ? steps * 8 : steps * 2); // screens counting in their own units
    if (trace)
        printf("input: point %d knob %d %+d (%s, %u ms) -> %u\n", pointPickFor(m.screen) + 1, knob + 1, steps,
               kind == Knob::Plain ? "plain" : kind == Knob::Slow ? "slow" : kind == Knob::Slower ? "slower" : kind == Knob::Fine ? "fine knob"
               : dt >= pointFineMs ? "fine" : dt < pointFastMs ? "fast" : "coarse",
               (unsigned)dt, p.value ? *p.value : 0u);
}

bool MpcInput::pointScreenTurn(int knob, int steps)
{
    PointMap m;
    if (!pointMap(m))
        return false;
    if (m.slices)
    {
        if (knob == 1)
        {
            steps = divideQLink(knob, steps);
            if (steps)
                samplePlayback.mpdjSlicePick(steps);
            if (trace && steps)
                printf("input: slice pick %+d -> slice %d%s\n", steps, samplePlayback.editorInstrument->selectedSlice + 1,
                       samplePlayback.selectedPlace == 2 ? " end" : "");
            return true;
        }
        if (knob == 3)
        {
            steps = divideQLink(knob, steps, 3);
            if (steps)
                pointZoom(m.sampleLength, m.zoom, steps, true, -1);
            return true;
        }
        // same speeds as the point knobs, counted in 1/8 screen pixels:
        // slow = 1/8 px (at least one point unit), normal = 1 px, fast = 4 px; QL3 always 1/8 px
        uint32_t now = platform.getTimer()->millis();
        uint32_t dt = now - pointMsgMs[knob];
        pointMsgMs[knob] = now;
        qlinkTurnMs = now;
        int32_t eighths = (knob == 2 || dt >= pointFineMs) ? steps : (dt < pointFastMs ? steps * 32 : steps * 8);
        samplePlayback.mpdjSliceTurnPicked(eighths);
        if (trace)
            printf("input: slice knob %d %+d (%u ms) -> slice %d\n", knob + 1, (int)eighths, (unsigned)dt,
                   samplePlayback.editorInstrument->selectedSlice + 1);
        return true;
    }
    if (m.count == 0)
        return true;
    switch (knob)
    {
        case 0: turnPoint(&m, knob, steps, false); break;
        case 2: turnPoint(&m, knob, steps, true); break;
        case 1:
        {
            steps = divideQLink(knob, steps);
            if (!steps)
                break;
            int& pick = pointPickFor(m.screen);
            int from = pickedPoint(m, pick);
            pick = from + steps;
            pickedPoint(m, pick);
            const Point& p = m.point[pick];
            holdScreenButton(p.button); // frames its label, as touching the label does
            qlinkTurnMs = platform.getTimer()->millis();
            followPoint(m, p, false);
            if (trace)
                printf("input: point pick %d -> %d\n", from + 1, pick + 1);
            break;
        }
        default:
            if (m.zoom)
            {
                steps = divideQLink(knob, steps, 3); // one zoom click per screen-button value step
                if (steps)
                    pointZoom(m.sampleLength, m.zoom, steps, m.directZoom, m.zoomButton);
            }
            break; // granular / wavetable: no zoom
    }
    return true;
}

bool MpcInput::pointScreenTouch(int knob, bool down)
{
    PointMap m;
    if (!pointMap(m))
        return false;
    if (knob == 1 || knob == 3)
    {
        qlinkTouched[knob] = false; // QL2 / QL4: touch does nothing
        return true;
    }
    if (m.slices)
    {
        qlinkTouched[knob] = down;
        if (down)
            samplePlayback.mpdjSliceTouchPicked(); // frames the point's label and centres the view
        return true;
    }
    if (m.count == 0)
        return true;
    const Point& p = m.point[pickedPoint(m, pointPickFor(m.screen))];
    qlinkTouched[knob] = down;
    if (!down)
    {
        if (qlinkHeld == p.button)
            releaseQLinkButton();
        return true;
    }
    holdScreenButton(p.button); // selects the point, as touching its label does
    followPoint(m, p, true);
    return true;
}

// Zoom the waveform by encoder clicks (or QL4 steps). The Tracker zooms in linear
// steps of the samples-per-pixel resolution ((max - min) / 100 per click,
// GP.spectrumChangeZoom), so the first clicks barely change the view (Mike: too
// slow). Each click is a fixed ratio instead: x1.25, full view to the deepest
// zoom in ~20.
void MpcInput::pointZoom(uint32_t sampleLength, strZoomParams* zoom, int steps, bool direct, int zoomButton)
{
    if (!direct)
        holdScreenButton(zoomButton);
    qlinkTurnMs = platform.getTimer()->millis();
    int value = steps;
    if (sampleLength >= 600)
    {
        int32_t maxRes = sampleLength / 600, minRes = sampleLength / 65535 + 1;
        int32_t step = (maxRes - minRes) / 100;
        if (step < 1)
            step = 1;
        int32_t res = zoom->zoomResolution;
        if (res < minRes || res > maxRes || zoom->zoomValue <= 1.0f)
            res = zoom->zoomResolution = maxRes; // the editor starts with it unset (0)
        int32_t target = (int32_t)lrintf(res * powf(0.8f, (float)steps)); // steps > 0 = zoom in
        value = (int)lrintf((float)(res - target) / step);
        if (value == 0)
            value = steps > 0 ? 1 : -1;
    }
    if (direct)
        samplePlayback.mpdjSliceZoom(value); // no Zoom label on the slice page (5g) or in the loop modes (5g-6)
    else
        turnValue(value);
    if (trace)
        printf("input: zoom %+d clicks -> %+d steps, %.2fx\n", steps, value, zoom->zoomValue);
}

bool MpcInput::pointScreenZoom(int steps)
{
    if ((qlinkMode != 1 && qlinkMode != 4) || touchedButton >= 0)
        return false; // a finger on a label: the encoder turns that label's value
    PointMap m;
    if (!pointMap(m) || m.listSelected || !m.zoom)
        return false;
    if (m.directZoom && samplePlayback.selectedPlace == 5)
        return false; // 5g-6: Loop Sync selected: the encoder turns it
    if (m.slices)
    {
        // slice page: the encoder zooms while nothing or Start / End is selected, and
        // turns the value when Slice, Method, Amount or Play Thru is (5g-1)
        uint8_t p = samplePlayback.selectedPlace;
        if (p == 0 || p == 3 || p == 4 || p == 7)
            return false;
    }
    pointZoom(m.sampleLength, m.zoom, steps, m.slices || m.directZoom, m.zoomButton);
    return true;
}

// ---------------------------------------------------------------- tap the pattern grid (step 3)
// Mike, 2026-11-09: tapping a pattern cell moves the cursor there, selects its
// column (Note / Instrument / FX1 / FX2, as Q-Link 3 would) and switches the
// Q-Links to mode 1; the Tracker's own cursor frame marks the cell. In edit mode
// a tap on an FX cell opens the Tracker's effect list (the one holding FX shows
// on the Tracker+): tap a row, or scroll it (main encoder, Q-Link 2 or 4) and
// press the encoder, to put that effect in the cell; ERASE / STOP or a tap
// elsewhere closes it unchanged.
//
// Geometry follows cTracker::update() (libs/NewDisplay/tracker.cpp, ROW_NUM on):
// 27 px of row numbers on each side; 4 tracks of 186 px (view 0) or 8 of 93
// (views showing 1-2 columns); 15 rows of height / 15 from y = 0 (pattern info
// shown) or 28, the cursor on row 7. Vertical arrangement only.
namespace
{
constexpr int kGridSide = 27;
constexpr int kListX = 605, kListTop = 44, kListRow = 27, kListRows = 16; // step popup list
} // namespace

bool MpcInput::fxListOpen()
{
    if (fxPopupByTap && mtPopups.getStepPopupState() != stepPopupFx)
        fxPopupByTap = false; // closed some other way
    return fxPopupByTap;
}

void MpcInput::closeFxList(bool apply)
{
    fxPopupByTap = false;
    if (mtPopups.getStepPopupState() != stepPopupFx)
        return;
    cPatternEditor& pe = patternEditor;
    uint8_t keep = pe.insertOnPopupHideDisabled;
    if (!apply)
        pe.insertOnPopupHideDisabled = 1; // cancelPopups then only closes it
    pe.cancelPopups();
    pe.insertOnPopupHideDisabled = keep;
    if (trace)
        printf("input: effect list closed (%s)\n", apply ? "kept" : "unchanged");
}

// The on-screen keyboard (mtKeyboardManager / cKeyboard: 780 x 260 at 13, 143 of
// the 800 x 480 UI, a 65 px grid): a touch on a key types it, as the Tracker+'s pad
// under that key does. Rows: 1..0 + backspace (2 wide); q..p - +; a..l @ + caps
// (2 wide); z..m + space (5 wide). Returns true when the tap was the keyboard's
static int keyboardKeyAt(float x, float y)
{
    constexpr float kX = 13, kY = 143, kCell = 65;
    if (x < kX || y < kY || x >= kX + 12 * kCell || y >= kY + 4 * kCell)
        return -1;
    int col = (int)((x - kX) / kCell), row = (int)((y - kY) / kCell);
    switch (row)
    {
        case 0: return col <= 9 ? col : 10;            // 10 = backspace (2 wide)
        case 1: return 11 + col;                       // 12 keys
        case 2: return col <= 9 ? 23 + col : 33;       // 33 = caps (2 wide)
        default: return col <= 6 ? 34 + col : 41;      // 41 = space (5 wide)
    }
}

// Touch, 2026-11-16 (Mike): a tap on a list row selects it, on the Program Loader
// (file / slot lists), the File screen (browser / recent) and Config (groups,
// items, an item's values). The screens' own selection functions do the moving.
// delta 0: select the row under (x, y). delta != 0 (a drag, 2026-11-17): the list under
// (x, y) scrolls its view by delta rows; the selection stays (mpdjListView.h). dry: only
// say whether a list row is there, change nothing.
bool MpcInput::tapListRow(float x, float y, int delta, bool dry)
{
    if (!mpdjOn(MpdjFeature::TapLists))
        return false;
    auto pick = [&](hControl h, auto* l) {
        if (!l || !l->list)
            return -1;
        int r = l->mpdjRowAt((int)x, (int)y);
        if (r < 0)
            return -1;
        if (dry)
            return -2; // there's a row
        if (delta)
        {
            l->mpdjScroll(delta); // the view only
            display.refreshControl(h);
            return -2;
        }
        return r;
    };
    auto rowIn = [&](hControl h) { return pick(h, (cList*)display.mpdjControl(h)); };
    // -2 (dry run or a drag): done, nothing to select; r >= 0: select that row
#define MPDJ_ROW(expr) ((r = (expr)) == -2 ? true : r >= 0)
    int r;
    // a program list popup (the step popup's program list, SHIFT held on program screens)
    enumStepPopups sp = mtPopups.getStepPopupState();
    if (sp == stepPopupInstr || sp == stepPopupOnlyMidiInstr || sp == stepPopupOnlySynthAndMidiInstr)
    {
        if (MPDJ_ROW(rowIn(mtPopups.mpdjStepPopupList())))
        {
            if (dry || delta)
                return true;
            mtPopups.setStepPopupValue(r);
            if (trace)
                printf("input: program list row %d\n", r);
        }
        return !dry; // taps elsewhere do nothing while it's up
    }
    cPatternEditor& pe = patternEditor;
    if (mtInterface.isPatternScreenActive() && pe.fillState)
    {
        const hControl lists[6] = { pe.param3PopupListControl, -1, pe.param2PopupListControl,
                                    pe.param1PopupListControl, pe.intstrumentsFromPopupListControl,
                                    pe.intstrumentsToPopupListControl };
        for (uint8_t place = 0; place < 6; place++)
            if (lists[place] >= 0 && MPDJ_ROW(rowIn(lists[place])))
                return dry || delta || (pe.mpdjTapFillList(place, r), true);
        return false;
    }
    if (mtInterface.isSampleLoaderScreenActive())
    {
        if (MPDJ_ROW(rowIn(sampleImporter.explorerListControl)))
            return dry || delta || (sampleImporter.mpdjTapList(0, r), true);
        if (MPDJ_ROW(rowIn(sampleImporter.instrumentListControl)))
            return dry || delta || (sampleImporter.mpdjTapList(1, r), true);
    }
    else if (mtInterface.isFileScreenActive())
    {
        if (MPDJ_ROW(rowIn(projectEditor.fileListControl)))
            return dry || delta || (projectEditor.mpdjTapList(0, r), true);
        if (MPDJ_ROW(rowIn(projectEditor.recentListControl)))
            return dry || delta || (projectEditor.mpdjTapList(1, r), true);
    }
    else if (mtInterface.isSampleEditorScreenActive())
    {
        // the effect list on the right (Mike 2026-11-22): touch selects, drag scrolls
        if (MPDJ_ROW(rowIn(sampleEditor.effectList)))
            return dry || delta || (sampleEditor.mpdjTapEffect(r), true);
    }
    else if (mtInterface.isSongScreenActive())
    {
        if (dry || delta)
            return false; // the Song screen: taps only, no drag (it keeps its own layout)
        cSongPlayer* sp = (cSongPlayer*)display.mpdjControl(songEditor.songPlayerControl);
        if (sp && (r = sp->mpdjRowAt((int)x, (int)y)) >= 0)
            return songEditor.mpdjTapListRow(r), true;
        int slot, track;
        if (sp && sp->mpdjCellAt((int)x, (int)y, &slot, &track))
            return songEditor.mpdjTapGridCell(slot, track), true;
    }
    else if (mtInterface.isConfigScreenActive())
    {
        if (MPDJ_ROW(rowIn(configEditor.configListControl)))
            return dry || delta || (configEditor.mpdjTapList(2, r), true);
        cParamValueList* sub = (cParamValueList*)display.mpdjControl(configEditor.configSubmenuListControl);
        if (MPDJ_ROW(pick(configEditor.configSubmenuListControl, sub)))
            return dry || delta || (configEditor.mpdjTapList(1, r), true);
        if (MPDJ_ROW(rowIn(configEditor.configBasemenuListControl)))
            return dry || delta || (configEditor.mpdjTapList(0, r), true);
    }
    return false;
}
#undef MPDJ_ROW

void MpcInput::onScreenTap(float x, float y)
{
    if (cPatternEditor::keyboardManager.getState())
    {
        int key = keyboardKeyAt(x, y);
        if (key >= 0)
        {
            uint8_t pad = keyPositionToPads[key];
            cPatternEditor::keyboardManager.onPadChange(pad, 1);
            cPatternEditor::keyboardManager.onPadChange(pad, 0);
            if (trace)
                printf("input: keyboard key %d (pad %u)\n", key, pad);
        }
        return; // the keyboard is up: taps elsewhere above the labels do nothing
    }
    if (tapListRow(x, y))
        return; // a row of a list (Program Loader, File, Config)
    if (fxListOpen())
    {
        cList* list = (cList*)display.mpdjControl(mtPopups.mpdjStepPopupList());
        if (list && list->list && x >= kListX && y >= kListTop && y < kListTop + kListRow * kListRows)
        {
            int idx = list->textListPos + (int)((y - kListTop) / kListRow);
            if (idx < list->list->length)
            {
                mtPopups.setStepPopupValue(idx);
                if (trace)
                    printf("input: effect list row %d picked\n", idx);
                closeFxList(true);
                return;
            }
        }
        closeFxList(false);
        return;
    }
    if (mtInterface.isPatternScreenActive())
        tapPatternCell(x, y);
    else if (mtInterface.isPadAssignScreenActive())
        padAssign.selectPad(padAssign.padAt(x, y)); // select only, no sound (Mike 2026-11-14)
    else if (mtInterface.isTrackMuteScreenActive())
        trackMute.toggle(trackMute.trackAt(x, y)); // 5e-1
    else if (mtInterface.isTuringScreenActive())
        turing.toggleBit(turing.bitAt(x, y));
    else if (mtInterface.isSamplePlayerScreenActive() && samplePlayback.mpdjSliceUi() && x < 600 && y >= 31 &&
             y < 400)
        samplePlayback.mpdjSliceTapWave((int)x); // 5g-1: select the slice under the finger
}

void MpcInput::setEditParam(int p)
{
    cPatternEditor& pe = patternEditor;
    if (p == (int)pe.editParam)
        return;
    pe.previousEditParam = pe.editParam;
    pe.editParam = (uint8_t)p;
    pe.trackerPattern.selectedParam = (uint8_t)p;
    display.refreshControl(pe.patternControl);
    pe.showActualParamOnBar();
    pe.focusOnPattern();
}

void MpcInput::tapPatternCell(float x, float y)
{
    cPatternEditor& pe = patternEditor;
    strTrackerPattern& tp = pe.trackerPattern;
    if (pe.fillState || pe.selectedPlace >= 0 || mtPopups.getStepPopupState() != stepPopupNone ||
        mtConfig.general.patternArrangement != 0)
        return;
    const bool info = mtConfig.general.patternInfo != 0;
    const int top = info ? 0 : 28, rowH = (info ? 423 : 395) / 15;
    int row = (int)((y - top) / rowH);
    if (y < top || row < 0 || row > 14 || tp.track[0].row[row].note[0] == 0)
        return; // above the grid, or past the pattern's end
    const int view = pe.patternViewMode;
    const bool six = pe.mpdjSixView && !view;
    const int cols = six ? 3 : view ? 8 : 4, trackW = (800 - 2 * kGridSide) / cols;
    int col = (int)((x - kGridSide) / trackW);
    if (x < kGridSide || col < 0 || col >= cols)
        return; // row numbers
    int track = tp.firstVisibleTrack + col;
    if (track >= strTrackerPattern::kTrackCount)
        return;
    float rel = x - kGridSide - col * trackW;
    int param;
    int sixCol = -1;
    if (six) // tracker.cpp sixParamsSelOffset: Note, Program, Volume, Micromove, FX1, FX2
    {
        sixCol = rel < 41 ? 0 : rel < 71 ? 1 : rel < 109 ? 2 : rel < 149 ? 3 : rel < 197 ? 4 : 5;
        static const int kParam[6] = { 0, 1, 3, 2, 2, 3 };
        param = kParam[sixCol];
    }
    else if (!view)
        param = rel < 43 ? 0 : rel < 77 ? 1 : rel < 131 ? 2 : 3; // fourParamsSelOffset
    else
    {
        int shown[4], n = 0;
        for (int p = 0; p < 4; p++)
            if (view & (1 << p))
                shown[n++] = p;
        param = n ? shown[std::min(n - 1, (int)(rel * n / trackW))] : 0;
    }

    for (int dt = track - tp.actualTrack; dt; dt += dt > 0 ? -1 : 1)
        dt > 0 ? pe.nextTrack() : pe.previousTrack();
    for (int dr = row - 7; dr; dr += dr > 0 ? -1 : 1)
        dr > 0 ? pe.nextStep() : pe.previousStep(); // does nothing while playing outside edit mode
    if (six)
        setEditColumn(param, sixCol < 2 ? pe.isMicVolView : sixCol < 4);
    else
        setEditParam(param);
    if (qlinkMode == 2 || qlinkMode == 3)
        setQLinkMode(1, true); // mode 4 stays: tap a cell, then turn a quick control
    if (trace)
        printf("input: tap (%.0f, %.0f) -> track %d row %+d param %d\n", x, y, track + 1, row - 7, param);

    if (param >= 2 && pe.editMode && !pe.isMicVolView)
    {
        param == 2 ? pe.showFx1Popup() : pe.showFx2Popup();
        fxPopupByTap = mtPopups.getStepPopupState() == stepPopupFx;
    }
}

// ---------------------------------------------------------------- LEDs
// Controller LEDs are lit with CC messages on channel 1 sent back on the
// Private port (mapped by Mike with MPDJ_LED_PROBE, 2026-11-10). Button LEDs
// use the button's own note number as the CC (PLAY 82, OVER DUB 80, REC 73,
// UNDO 67, TAP TEMPO 53); the four LEDs above Q-LINK are CC 90-93 and follow
// the Q-Link mode. MPDJ_QLINK_LEDS overrides them ("cc:a,b,c,d" or
// "note:a,b,c,d", "off" for none), MPDJ_QLINK_LED_ON the value (default 127).
void MpcInput::midiOut(uint8_t s, uint8_t d1, uint8_t d2)
{
    if (midiFd < 0)
        return;
    uint8_t m[3] = { s, d1, d2 };
    if (write(midiFd, m, 3) != 3 && trace)
        printf("input: LED write failed: %s\n", strerror(errno));
}

void MpcInput::parseQLinkLeds()
{
    const char* v = envStr("MPDJ_QLINK_LEDS", "cc:90,91,92,93");
    qlinkLedOnEnv = getenv("MPDJ_QLINK_LED_ON") != nullptr;
    ledOn = (uint8_t)atoi(envStr("MPDJ_QLINK_LED_ON", "127"));
    if (!strcmp(v, "off"))
        return;
    if (!strncmp(v, "note:", 5))
        ledStatus = 0x90, v += 5;
    else if (!strncmp(v, "cc:", 3))
        ledStatus = 0xB0, v += 3;
    else
    {
        printf("input: MPDJ_QLINK_LEDS should be cc:a,b,c,d or note:a,b,c,d\n");
        return;
    }
    for (int i = 0; i < 4 && *v; i++)
    {
        char* end;
        long n = strtol(v, &end, 0);
        if (end == v || n < 0 || n > 127)
            break;
        qlinkLed[i] = (int)n;
        ledCount = i + 1;
        v = *end == ',' ? end + 1 : end;
    }
    printf("input: Q-Link mode LEDs: %s %d,%d,%d,%d\n", ledStatus == 0x90 ? "note" : "cc",
           qlinkLed[0], qlinkLed[1], qlinkLed[2], qlinkLed[3]);
}

void MpcInput::setQLinkLeds()
{
    for (int i = 0; i < ledCount; i++)
        if (qlinkLed[i] >= 0)
            midiOut(ledStatus, (uint8_t)qlinkLed[i], i == qlinkMode - 1 ? qlinkLedValue() : 0);
}

// ---------------------------------------------------------------- button LEDs
// Button LEDs show state (agreed with Mike 2026-11-12). Each button is Not
// available (always dark: not built yet, or no use on this screen), Available,
// Active, or Active in red (destructive or open-editor states: ERASE held,
// Sample Editor open). Config > General > "Button lights" sets the levels:
//   Off      everything dark
//   Dim      active = dim (white or red), the rest dark
//   Bright   active = bright, the rest dark
//   Dynamic  available = dim white, active = bright (default)
// Values (hardware map): one-color LEDs 0 off, 1 dim, 2+ bright; two-color
// buttons 1 dim white, 2 dim red, 3 bright white, 4 bright red, so the same
// numbers work for both. "Tap tempo flash" (Off / Dim / Bright) flashes TAP
// TEMPO on each beat. The Q-Link mode LEDs follow the same setting. Only changes
// are sent; every LED is written once at start, which also clears what the MPC
// app left lit. MPDJ_BUTTON_LEDS=0 leaves them alone.
namespace
{
enum class Lit : uint8_t { NotAvailable, Available, Active, ActiveRed };
constexpr uint32_t kBeatFlashMs = 100;
// Every lit button on the One+ (hardware map), so all can be cleared together
constexpr uint8_t kButtonLeds[] = { 2, 6, 9, 11, 12, 35, 36, 37, 38, 39, 40, 41, 42, 43,
                                    49, 50, 52, 53, 67, 73, 80, 82, 116, 122, 123, 125 };

int buttonLightsMode()
{
    return mtConfig.general.buttonLights; // 0 Off, 1 Dim, 2 Bright, 3 Dynamic
}

uint8_t ledValue(Lit lit)
{
    int mode = buttonLightsMode();
    bool active = lit == Lit::Active || lit == Lit::ActiveRed;
    bool red = lit == Lit::ActiveRed;
    switch (mode)
    {
        case 1: return active ? (red ? 2 : 1) : 0;
        case 2: return active ? (red ? 4 : 3) : 0;
        case 3: return active ? (red ? 4 : 3) : lit == Lit::Available ? 1 : 0;
        default: return 0;
    }
}
} // namespace

uint8_t MpcInput::qlinkLedValue()
{
    if (qlinkLedOnEnv)
        return ledOn; // MPDJ_QLINK_LED_ON wins
    switch (buttonLightsMode())
    {
        case 0: return 0;
        case 1: return 1;
        default: return 127;
    }
}

void MpcInput::setButtonLed(uint8_t cc, uint8_t value)
{
    if (ledSent[cc] == value)
        return;
    ledSent[cc] = value;
    midiOut(0xB0, cc, value);
}

void MpcInput::buttonLedsOff()
{
    if (!buttonLedsEnabled)
        return;
    for (uint8_t cc : kButtonLeds)
        setButtonLed(cc, 0);
}

void MpcInput::pollButtonLeds()
{
    if (!buttonLedsEnabled || midiFd < 0)
        return;
    uint32_t now = platform.getTimer()->millis();
    if (lightsModeSent != buttonLightsMode())
    {
        lightsModeSent = buttonLightsMode();
        setQLinkLeds(); // the mode LEDs follow the setting
    }
    bool playing = sequencer.isPlay();
    bool onPattern = mtInterface.isPatternScreenActive();
    bool onSong = mtInterface.isSongScreenActive();
    auto set = [&](uint8_t cc, Lit lit) { setButtonLed(cc, ledValue(lit)); };
    auto when = [](bool active) { return active ? Lit::Active : Lit::Available; };

    // TAP TEMPO beat: on the sequencer's beat rows while playing (rows per beat =
    // the metronome's setting, as the metronome counts them), from the tempo while stopped
    if (playing)
    {
        int pos = sequencer.getActualPos();
        if (pos != lastBeatPos)
        {
            lastBeatPos = pos;
            int perBeat = sequencer.getMetronomeDenominator();
            if (perBeat < 1)
                perBeat = 4;
            if (pos % perBeat == 0)
                beatLedMs = beatRefMs = now;
        }
    }
    else
    {
        lastBeatPos = -1;
        float tempo = mtProject.values.globalTempo;
        uint32_t period = tempo > 1.0f ? (uint32_t)(60000.0f / tempo) : 500;
        if (now - beatRefMs >= period)
        {
            beatRefMs = now - beatRefMs >= 2 * period ? now : beatRefMs + period;
            beatLedMs = beatRefMs;
        }
    }
    int flash = mtConfig.general.tapTempoFlash; // 0 Off, 1 Dim, 2 Bright
    if (flash == 0 || buttonLightsMode() == 0)
        set(53, Lit::Available);
    else if (now - beatLedMs < kBeatFlashMs)
        setButtonLed(53, flash == 1 ? 1 : 3);
    else // between beats: dark, except dim in Dynamic with a bright flash
        setButtonLed(53, buttonLightsMode() == 3 && flash == 2 ? 1 : 0);

    bool rec = onSong ? songEditor.editMode : patternEditor.editMode;
    set(82, when(playing));                                                // PLAY
    set(73, when(rec || sequencer.isRec())); // REC (v1: lit while recording too)
    set(67, when(noteDown[67])); // UNDO (v1: every screen has an undo now)
    set(6, mtInterface.isSampleEditorScreenActive() ? Lit::ActiveRed       // SAMPLE EDIT
           : when(mtInterface.isSamplePlayerScreenActive()));
    set(2, when(mtInterface.isInstrumentParamsScreenActive() || mtInterface.isPadAssignScreenActive())); // PROGRAM EDIT
    set(9, noteDown[9] ? Lit::ActiveRed : Lit::Available);                 // ERASE
    // BANK A-D (5c-4): the selected bank bright; on the Pattern screen's pad
    // map a bank whose pads hold programs is dim and an empty one dark (Notes
    // mode / 16 Levels: every bank plays, so all dim)
    bool padMapHere = (onPattern && !padGrid && !mpdjNotesOn() && !mpdjLevelsOn()) ||
                      mtInterface.isPadAssignScreenActive() || (padMapElsewhere() && !mpdjNotesOn()); // v1 1b / 1c
    for (int b = 0; b < 4; b++)
    {
        Lit lit = when(padBank == b);
        if (padBank != b && padMapHere)
        {
            bool filled = false;
            for (int n = 0; n < 16 && !filled; n++)
            {
                const strPadSlot* p = padSlot(b * 16 + n);
                filled = p && p->program != kPadNoProgram && programType(p->program) != kProgramEmpty;
            }
            if (!filled)
                lit = Lit::NotAvailable;
        }
        set((uint8_t)(kNoteBankA + b), lit);
    }
    set(40, !onPattern ? Lit::NotAvailable : when(mpdjLevelsOn() || mpdjNotesOn())); // 16 LEVELS (16 Levels / Notes)
    set(11, !onPattern ? Lit::NotAvailable : when(repeatHeld || repeatLatched)); // NOTE REPEAT
    set(52, when(onPattern || onSong));                                    // MAIN
    set(50, when(mtInterface.isSampleLoaderScreenActive() || mtInterface.isFileScreenActive())); // BROWSE
    set(123, when(mtInterface.isConfigScreenActive()));                    // MENU
    set(125, when(mtInterface.isSampleRecorderScreenActive()));            // SAMPLER
    set(116, when(mtInterface.isMasterScreenActive()));                    // TRACK MIX
    set(42, when(mtInterface.isPerformanceModeScreenActive()));            // NEXT SEQ (SHIFT = Performance)
    set(122, when(noteDown[122]));                                         // COPY
    set(49, when(mpcShift));                                               // SHIFT
    set(43, when(mtInterface.isTrackMuteScreenActive()));                 // TRACK MUTE (5e-1)
    set(39, mtProject.mpdjFullLevel ? Lit::Active : Lit::Available);       // FULL LEVEL (5f-1)
    set(80, mpdjOverdubOn() ? Lit::Active : Lit::Available);               // OVER DUB (5f-2)
    // Not built yet (milestone 5): OVER DUB,
    // FULL LEVEL, STEP SEQ. Later, banks: dim when they hold samples,
    // dark when empty (Mike 2026-11-12)
    set(12, mpdjTcOn() ? Lit::Active : Lit::NotAvailable); // TC: lit while on, dark when off
    set(41, stepSeq ? Lit::Active : (mtInterface.isPatternScreenActive() ? Lit::Available : Lit::NotAvailable)); // STEP SEQ (5f-4)
}

// ---------------------------------------------------------------- power button
// The MPC's power button is gpio-keys KEY_POWER on /dev/input/event1 (MPC Linux notes).
// With MPDJ started at boot instead of the MPC app (2026-11-17) it opens the System menu
// on Power off: ENCODER PUSH or the power button again turns the MPC off.
void MpcInput::pollPowerButton()
{
    if (powerFd == -2)
    {
        const char* dev = envStr("MPDJ_POWER_DEV", "/dev/input/event1");
        powerFd = dev[0] == '0' ? -1 : ::open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (powerFd >= 0)
            printf("input: power button on %s\n", dev);
    }
    if (powerFd < 0)
        return;
    input_event ev[8];
    for (;;)
    {
        ssize_t n = read(powerFd, ev, sizeof ev);
        if (n <= 0)
            break;
        for (int i = 0; i < (int)(n / (ssize_t)sizeof(input_event)); i++)
            if (ev[i].type == EV_KEY && ev[i].code == KEY_POWER && ev[i].value == 1)
            {
                wake();
                SystemMenu::powerButton();
                if (trace)
                    printf("input: power button\n");
            }
    }
}

// ---------------------------------------------------------------- touchscreen
void MpcInput::openTouch()
{
    const char* dev = envStr("MPDJ_TOUCH_DEV", "/dev/input/event0");
    swapXY = envFlag("MPDJ_TOUCH_SWAP_XY");
    invertX = envFlag("MPDJ_TOUCH_INVERT_X");
    invertY = envFlag("MPDJ_TOUCH_INVERT_Y");

    touchFd = ::open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (touchFd < 0)
    {
        printf("input: no touchscreen (%s: %s)\n", dev, strerror(errno));
        return;
    }
    input_absinfo ax{}, ay{};
    if (ioctl(touchFd, EVIOCGABS(ABS_MT_POSITION_X), &ax) < 0 || ax.maximum <= ax.minimum)
        ioctl(touchFd, EVIOCGABS(ABS_X), &ax);
    if (ioctl(touchFd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) < 0 || ay.maximum <= ay.minimum)
        ioctl(touchFd, EVIOCGABS(ABS_Y), &ay);
    rawMinX = ax.minimum;
    rawMaxX = ax.maximum;
    rawMinY = ay.minimum;
    rawMaxY = ay.maximum;
    if (rawMaxX <= rawMinX || rawMaxY <= rawMinY)
    {
        // Not an evdev device (a FIFO of input_event structs for scripted tests):
        // assume the ILI2117's range.
        rawMinX = rawMinY = 0;
        rawMaxX = rawMaxY = 2048;
    }
    char name[64] = "?";
    ioctl(touchFd, EVIOCGNAME(sizeof name), name);
    printf("input: touch %s \"%s\" x %d..%d y %d..%d\n", dev, name, rawMinX, rawMaxX, rawMinY, rawMaxY);
}

void MpcInput::pollTouch()
{
    if (touchFd < 0)
        return;
    input_event ev[32];
    for (;;)
    {
        ssize_t n = read(touchFd, ev, sizeof ev);
        if (n <= 0)
            break;
        for (int i = 0; i < (int)(n / (ssize_t)sizeof(input_event)); i++)
        {
            const input_event& e = ev[i];
            if (e.type == EV_ABS)
            {
                switch (e.code)
                {
                    case ABS_MT_SLOT: slot = e.value; break;
                    case ABS_MT_TRACKING_ID:
                        if (slot == 0)
                            touching = e.value >= 0;
                        break;
                    case ABS_MT_POSITION_X:
                        if (slot == 0)
                            rawX = e.value;
                        break;
                    case ABS_MT_POSITION_Y:
                        if (slot == 0)
                            rawY = e.value;
                        break;
                    case ABS_X: rawX = e.value; break;
                    case ABS_Y: rawY = e.value; break;
                    default: break;
                }
            }
            else if (e.type == EV_KEY && e.code == BTN_TOUCH)
                touching = e.value != 0;
            else if (e.type == EV_SYN && e.code == SYN_REPORT)
                onTouchFrame();
        }
    }
}

void MpcInput::onTouchFrame()
{
    bool down = touching && !wasTouching;
    bool up = !touching && wasTouching;
    wasTouching = touching;
    if (up && swallowTouch) // the touch that ended the screensaver
    {
        swallowTouch = false;
        return;
    }
    if (down && wake())
    {
        swallowTouch = true;
        return;
    }
    if (down && SystemMenu::isOpen()) // a touch closes the System menu (and does nothing else)
    {
        SystemMenu::close();
        swallowTouch = true;
        return;
    }

    uint32_t now = platform.getTimer()->millis();
    if (up)
    {
        if (trace)
            printf("touch: up\n");
        if (touchedButton >= 0)
            buttons->release(touchedButton);
        touchedButton = -1;
        if (listTouch)
        {
            listTouch = false;
            if (listDragging)
            {
                // a flick glides on: rows per second from the last moves (finger up = +)
                flingRowsPerSec = 0;
                if (dragHistN >= 2)
                {
                    int a = (dragHistN - 1) % 4, b = (dragHistN >= 4 ? dragHistN - 4 : 0) % 4;
                    uint32_t dt = dragHistMs[a] - dragHistMs[b];
                    if (dt > 0 && now - dragHistMs[a] < 80)
                        flingRowsPerSec = (dragHistY[b] - dragHistY[a]) / (float)kListRow * 1000.0f / dt;
                }
                if (flingRowsPerSec > -6 && flingRowsPerSec < 6)
                    flingRowsPerSec = 0; // a slow drag just stops
                flingAcc = 0;
                flingLastMs = now;
            }
            listDragging = false;
        }
        return;
    }
    if (touching && !down && listTouch) // the finger moves on a list
    {
        float nx, ny;
        if (touchToTracker(nx, ny))
            onListDrag(ny, now);
        return;
    }
    if (!down)
        return;
    float nx, ny;
    if (!touchToTracker(nx, ny))
        return;
    flingRowsPerSec = 0; // a new touch stops a glide

    int target = -1;
    if (nx >= 0 && nx < 800 && ny >= kScreenButtonTop && ny < 480)
        target = interfaceButton0 + (int)(nx / 100.0f);

    if (trace)
        printf("touch: tracker (%.0f, %.0f) -> button %d\n", nx, ny, target);
    if (target < 0 && nx >= 0 && nx < 800 && ny >= 0 && ny < kScreenButtonTop)
    {
        // on a list row: select it now (Mike: the box on the touched row); moving the
        // finger then scrolls the list under it, the box riding along with its row
        if (!cPatternEditor::keyboardManager.getState() && tapListRow(nx, ny, 0, true))
        {
            tapListRow(nx, ny);
            listTouch = true;
            listDragging = false;
            listStartX = nx;
            listStartY = listStepY = ny;
            dragHistN = 0;
            return;
        }
        onScreenTap(nx, ny);
        return;
    }
    if (target >= 0 && fxListOpen())
        closeFxList(true); // a screen button while the effect list is open: keep the pick
    if (target >= 0)
    {
        touchedButton = target;
        pointLabelTouched(target); // waveform screens: the label's point is the one QL1 / QL3 move
        buttons->press(target);
    }
}

void MpcInput::onListDrag(float ny, uint32_t now)
{
    int i = dragHistN++ % 4;
    dragHistY[i] = ny;
    dragHistMs[i] = now;
    if (!listDragging)
    {
        if (ny - listStartY < 10 && listStartY - ny < 10)
            return; // still a tap
        listDragging = true;
        listStepY = ny;
    }
    // a row height of finger travel = one row; finger up = the list moves up (later rows
    // come into view), the selection stays on its row (2026-11-17, Mike: like a phone)
    int rows = (int)((listStepY - ny) / kListRow);
    if (rows)
    {
        listStepY -= rows * kListRow;
        tapListRow(listStartX, listStartY, rows);
        if (trace)
            printf("touch: list drag %+d\n", rows);
    }
}

void MpcInput::pollFling(uint32_t now)
{
    if (flingRowsPerSec == 0 || listTouch)
        return;
    uint32_t dt = now - flingLastMs;
    if (dt < 15)
        return;
    flingLastMs = now;
    flingAcc += flingRowsPerSec * dt / 1000.0f;
    int rows = (int)flingAcc;
    if (rows)
    {
        flingAcc -= rows;
        tapListRow(listStartX, listStartY, rows);
    }
    // slows to a stop in about a second
    flingRowsPerSec *= (float)__builtin_exp(-3.0 * dt / 1000.0);
    if (flingRowsPerSec > -1.5f && flingRowsPerSec < 1.5f)
        flingRowsPerSec = 0;
}

bool MpcInput::touchToTracker(float& nx, float& ny)
{
    if (!fb || rawMaxX <= rawMinX || rawMaxY <= rawMinY)
        return false;
    // raw -> panel pixels (portrait panel) -> landscape screen -> Tracker 800x480
    float u = (float)(rawX - rawMinX) / (float)(rawMaxX - rawMinX);
    float v = (float)(rawY - rawMinY) / (float)(rawMaxY - rawMinY);
    if (swapXY)
    {
        float t = u;
        u = v;
        v = t;
    }
    if (invertX)
        u = 1.0f - u;
    if (invertY)
        v = 1.0f - v;
    int pw = fb->panelWidth(), ph = fb->panelHeight();
    if (pw <= 0 || ph <= 0)
        return false;
    int px = (int)(u * (pw - 1) + 0.5f), py = (int)(v * (ph - 1) + 0.5f);
    int sx, sy;
    fb->panelToScreen(px, py, sx, sy);
    fb->toNative((float)sx, (float)sy, nx, ny);
    if (trace)
        printf("touch: raw (%d, %d) panel (%d, %d) screen (%d, %d)\n", rawX, rawY, px, py, sx, sy);
    return true;
}
