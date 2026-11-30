// MPC One+ controls -> Tracker inputs. The agreed control map is the project
// doc claude/mpdj-control-map.tsv (build steps 1 and 1b are implemented here).
//
// The controller (pads, buttons, Q-Links, main encoder) speaks MIDI on the
// Private raw MIDI port hw:0,0,1; the touchscreen is /dev/input/event0.
// Everything is read non-blocking from the main loop, so callbacks into the
// tracker core run on the same thread as the UI.
//
// Environment:
//   MPDJ_INPUT_TRACE=1          print every MIDI message and touch
//   MPDJ_MIDI_DEV=/dev/snd/midiC0D0, MPDJ_MIDI_SUBDEV=1
//   MPDJ_TOUCH_DEV=/dev/input/event0
//   MPDJ_QLINK_DIV=4            Q-Link speed scale (4 = the built-in speeds,
//                               higher = slower)
//   MPDJ_QLINK_LEDS=cc:90,91,92,93 (default; note:..., off) Q-Link mode LEDs, MPDJ_QLINK_LED_ON=127
//   MPDJ_TOUCH_SWAP_XY=1, MPDJ_TOUCH_INVERT_X=1, MPDJ_TOUCH_INVERT_Y=1
//                               fix-ups if taps land in the wrong place
#pragma once

#include <stdint.h>

class DisplayDriverImpl;
class FbOutput;
class SwitchGroupImpl;
class EncoderImpl;

class MpcInput
{
  public:
    void open(SwitchGroupImpl* buttons, SwitchGroupImpl* pads, EncoderImpl* encoder,
              DisplayDriverImpl* display);
    void poll();
    void close();

    // Sideloads (sideload/Sideload.h): let go of everything held in the core,
    // switch the LEDs off and close the touchscreen; the controller MIDI port
    // stays open so MPDJ can relay it to the sideload and watch for the way back.
    void suspend();
    void resume();
    int controllerFd() const { return midiFd; }

  private:
    // ---- controller MIDI
    void openMidi();
    void pollMidi();
    void onMidi(uint8_t status, uint8_t d1, uint8_t d2);
    void onButton(uint8_t note, bool down);
    void onPad(uint8_t note, bool down, uint8_t velocity);
    // MPDJ pads (step 5b-3): the pad engine plays the pad map on the Pattern
    // screen; elsewhere, in popups, while recording / editing, and in grid
    // mode (16 LEVELS) pads drive the Tracker's 4x12 grid as before
    bool padEngineHere() const;
    // v1 item 1 (Mike 2026-11-29): the pad map on every other screen without its
    // own pad job; on Program Edit / Sample Playback / Sample Editor a hit also
    // makes the pad's program the one being edited
    bool padMapElsewhere() const;
    bool selectPadProgram(int pad); // false: don't play this hit (the Sample Editor saves)
    void onRelative(uint8_t cc, uint8_t value);
    void tapButton(int trackerButton, int times);
    void tapWithShift(int trackerButton);
    bool coreShift();
    void releaseCoreShift();
    void tapTempo();
    void saveProject();
    void pollSave();
    bool savePending = false;
    bool onProgramScreen();
    int confirmPopupButton(uint8_t note, int act);
    void closeProgramPicker();
    bool programPicker = false; // SHIFT holding the Tracker's Instr button
    bool mpcShift = false; // MPC SHIFT physically held
    uint32_t sideloadComboMs = 0; // SHIFT+MAIN held since (MPDJ_SIDELOAD set)
    static constexpr int kTaps = 5;
    uint32_t tapTimes[kTaps] = {};
    int tapCount = 0;
    static constexpr uint32_t kTapHoldMs = 1000;
    uint32_t tapHoldMs = 0; // TAP TEMPO press time while it may become a hold
    void pollTapHold();
    int divideQLink(int knob, int steps, int divIdx = -1);
    bool quickControlsHere();
    // the screensaver (Config > Display): any control ends it; that press does nothing
    // else (pads still play); its release is swallowed too
    bool wake();
  public:
    void showVisuals(int kind = -1); // -1: Config's "Screensaver shows"
  private:
    bool tapListRow(float x, float y, int delta = 0, bool dry = false);
    // touch scrolling (Mike 2026-11-17): a touch that starts on a list row is a tap when it
    // ends without moving, else a drag: the list follows the finger a row per row height
    // (finger up = later rows), and a flick glides on and slows down
    bool touchToTracker(float& nx, float& ny);
    void onListDrag(float ny, uint32_t now);
    void pollFling(uint32_t now);
    void pollPowerButton(); // KEY_POWER on /dev/input/event1 (MPDJ_POWER_DEV; 0 = off)
    int powerFd = -2;      // -2: not opened yet
    bool listTouch = false, listDragging = false;
    float listStartX = 0, listStartY = 0, listStepY = 0;
    float flingRowsPerSec = 0, flingAcc = 0;
    uint32_t flingLastMs = 0;
    float dragHistY[4] = {};
    uint32_t dragHistMs[4] = {};
    int dragHistN = 0;
    void toggleMetronome();
    bool metroPress = false, metroTurned = false; // SHIFT+TAP TEMPO held (2026-11-16)
    void pollSaver();
    uint32_t lastInputMs = 0;
    bool saverOn = false;
    bool visualsOnDemand = false;
    bool swallowNote[128] = {};
    bool swallowTouch = false;
    int toBankAsked = -1; // slice layer COPY + BANK: the bank asked about (second press does it)
    uint32_t toBankAskedMs = 0;
    // + and - (notes 54 / 55; 2026-11-16): held together ~1.5 s = the System menu. A press
    // waits kPlusMinusWaitMs for the other before doing its own job (insert / remove)
    void plusMinus(uint8_t note, bool down);
    void pollPlusMinus(uint32_t now);
    uint32_t pmDownMs[2] = {}, pmComboMs = 0;
    bool pmHeld[2] = {}, pmPending[2] = {}, pmCombo = false, pmMenuDone = false;
    void quickControlTurn(int knob, int steps);
    void songJumpArea(int steps);
    void stepEditParam(int steps);
    int8_t walkMicFirst = -1; // 4-column views: QL3 walks Micromove / Volume before FX1 / FX2
    void setEditColumn(int param, bool micVol);
    void flipMicVolView();
    void padStepEntry(int pad, uint8_t velocity);
    bool onFxTypeColumn();
    void stepFxType(int steps);
    int qlinkAcc[5] = {}; // [4] = Q-Link 4 on an FX column (FX type)
    int qlinkDivider = 4; // MPDJ_QLINK_DIV

    // ---- Q-Link modes (build step 2): 1 = navigate, 2 = screen buttons 1-4,
    // 3 = screen buttons 5-8 (turn = change, touch the knob = press)
    void cycleQLinkMode(int dir = 1); // SHIFT+Q-LINK = -1
    void setQLinkMode(int mode, bool announce);
    void qlinkScreenTurn(int knob, int steps);
    void qlinkTouch(int knob, bool down);
    void holdScreenButton(int trackerButton);
    void releaseQLinkButton();
    void turnValue(int steps); // main encoder / value knob: + value popup for a held label
    void showValuePopup(int label);
    void pollQLinks();
    bool qlinkScreenMode(); // modes 2-3 and the screen has value buttons
    void updateQLinkBox();
    int boxGroup = -1;      // red box shown: 0 = labels 1-4, 1 = 5-8, 2 + n = label n alone, -1 none
    // Q-Link rethink 0b: value screens (1 values, 2 Track Mixer, 3 Global Mixer, 4 Performance)
    int valueScreen();
    bool valueScreenTurn(int knob, int steps);
    bool gridScreenTurn(int knob, int steps); // 0c: Pad Assign, Turing, Drum Grid, Track Mute
    // MVP item 2: input monitoring, Q-Link mode 4 = Input
    void applyInputMonitor();
    void pollInputMonitor();
    void inputKnobTurn(int knob, int steps);
    void inputKnobTouch(int knob, bool down);
    void inputMonitorPopup(const char* line2);
    uint8_t monitorMuteSet = 0xFF; // the lineInMute this code last set (0xFF = not yet)
    bool samplerHeld = false, samplerCombo = false; // MVP item 3: SAMPLER + PLAY START = take
    bool recHeld = false, recCombo = false; // v1: REC + PLAY START on every screen (recHere)
    int mixerChannel = 0;   // the mixer pages' channel for QL2 / QL4 (0-7)

    // ---- per-screen Q-Link maps (build step 2b): Sample Playback and the Sample
    // Editor's main screen take over mode 1: one knob per point, turned slowly =
    // fine (one point unit per message), fast = coarse (screen pixels); touching
    // a point's knob selects it and centres the view on it; the main encoder zooms
    bool pointScreenTurn(int knob, int steps);
    bool pointScreenTouch(int knob, bool down);
    bool pointScreenZoom(int steps);
    // Q-Link rethink (MVP 0a): QL1 / QL3 move the picked point, QL2 picks it, QL4 zooms
    void turnPoint(const void* pointMap, int knob, int steps, bool fineKnob);
    void pointZoom(uint32_t sampleLength, struct strZoomParams* zoom, int steps, bool direct, int zoomButton);
    static int& pointPickFor(int screen);
    void pointLabelTouched(int button);
    uint32_t pointMsgMs[4] = {};

    // ---- tap the pattern grid (build step 3): a tap moves the cursor to the
    // cell, selects its column and switches the Q-Links to mode 1; in edit mode
    // a tap on an FX cell opens the Tracker's effect list, and a tap on a list
    // row picks that effect
    void onScreenTap(float x, float y);
    void tapPatternCell(float x, float y);
    bool fxListOpen();
    void closeFxList(bool apply);
    void setEditParam(int param);
    bool fxPopupByTap = false;
    uint32_t pointFineMs = 30, pointFastMs = 8; // MPDJ_POINT_FINE_MS / _FAST_MS
    int qlinkMode = 1;
    int qlinkHeld = -1;          // Tracker screen button held for the Q-Links
    bool qlinkTouched[4] = {};   // Q-Link touch notes 84-87
    uint32_t qlinkTurnMs = 0, popupUntilMs = 0;
    int popupShown = -1;
    DisplayDriverImpl* disp = nullptr;

    // ---- LEDs (Q-Link mode LEDs; MPDJ_QLINK_LEDS until the probe maps them)
    void midiOut(uint8_t status, uint8_t d1, uint8_t d2);
    void parseQLinkLeds();
    void setQLinkLeds();
    // Button LEDs for state (pollButtonLeds)
    bool buttonLedsEnabled = true;
    bool noteDown[128] = {};     // MPC button notes held right now
    uint8_t ledSent[128];        // last value sent per LED CC, 0xFF = unknown
    // Pad lights (5c-1): SysEx on the controller's Public port
    int padLedFd = -1;
    uint8_t padLedSent[16][3];   // last RGB sent per pad, 0xFF = unknown
    uint32_t padLedPollMs = 0;
    uint32_t trackHitCount[16] = {};
    uint32_t trackHitMs[16] = {};
    uint8_t trackHitProgram[16] = {};
    uint8_t trackHitLevel[16] = {};
    uint8_t trackHitNote[16] = {};
    int8_t trackHitSlice[16] = {}; // 5g fix: the Slice FX of the last hit (-1 = none)
    void openPadLeds();
    void pollPadLights();
    void setPadLed(int pad, uint8_t r, uint8_t g, uint8_t b);
    void padLedsOff();
    int lastEngineNote = -1; // the last pad (note) the pad engine took
    bool turnHeldPadColor(int steps);
    uint32_t beatLedMs = 0;      // when TAP TEMPO last flashed
    uint32_t beatRefMs = 0;      // free-running beat clock while stopped
    int lastBeatPos = -1;        // sequencer row seen last while playing
    void pollButtonLeds();
    void buttonLedsOff();
    void setButtonLed(uint8_t cc, uint8_t value);
    uint8_t qlinkLedValue();     // Q-Link mode LED level, from the Button lights setting
    bool qlinkLedOnEnv = false;  // MPDJ_QLINK_LED_ON given
    int lightsModeSent = -1;
    int qlinkLed[4] = { -1, -1, -1, -1 };
    int ledCount = 0;
    uint8_t ledStatus = 0xB0, ledOn = 127;

    int midiFd = -1;
    uint8_t runningStatus = 0, data[2] = {}, dataCount = 0;
    bool inSysex = false;

    // ---- touchscreen
    void openTouch();
    void pollTouch();
    void onTouchFrame();

    int touchFd = -1;
    int rawMinX = 0, rawMaxX = 0, rawMinY = 0, rawMaxY = 0;
    bool swapXY = false, invertX = false, invertY = false;
    int slot = 0, rawX = 0, rawY = 0;
    bool touching = false, wasTouching = false;
    int touchedButton = -1;

    // ---- state
    SwitchGroupImpl* buttons = nullptr;
    SwitchGroupImpl* pads = nullptr;
    EncoderImpl* encoder = nullptr;
    const FbOutput* fb = nullptr;
    bool trace = false;
    int padBank = 0;            // 0..3 = banks A-D (grid: Tracker pad columns 0-3, 4-7, 8-11; D = C)
    int bankBeforeNotes = -1;   // the bank to return to when Notes mode ends (5b-8 follow-up)
    int bankBeforeSlices = -1;  // the same for the slice layer (5g-4)
    void endSliceLayer();
    void stopPanic(); // MVP item 10
    bool recHere() const;    // v1: MPDJ handles REC on this screen (not the Pattern screen / Sample Recorder)
    void liveRecHere();      // v1: REC + PLAY START / PLAY off the Pattern screen
    uint32_t lastPanicMs = 0;       // slice layer off, back to the earlier bank
    bool padGrid = false;       // 16 LEVELS: the Pattern screen's pads drive the 4x12 grid
    bool repeatHeld = false;    // NOTE REPEAT held (5b-7a)
    bool repeatLatched = false; // SHIFT+NOTE REPEAT latch (5b-7a)
    bool repeatUnlatchOnRelease = false; // a press while latched (5b-7b: a turn keeps the latch)
    int repeatDivision = 4;              // index into kRepeatDivisions (5b-7b), 4 = 1/16
    void turnRepeatDivision(int steps);
    void updateNoteRepeat();
    void showNotesPopup();
    bool levelsHeld = false;   // 16 LEVELS held (5b-8b)
    bool levelsTurned = false; // the encoder turned while it was held
    void toggleLevels();
    void pollLevels();
    void turnNotesScale(int steps);
    int8_t padHeld[128];        // MPC pad note -> Tracker pad index sent on press
    int8_t enginePadHeld[128];  // MPC pad note -> MPDJ pad (0-63) pressed in the pad engine
    bool stepSeq = false;       // STEP SEQ (5f-4): pads = 16 rows of the sound's track
    void showStepSeqPopup();
    int8_t erasePadHeld[128]; // ERASE + pad (5f-3): the pad index held, -1 none
    // v1 item 2: a pad cleared by ERASE + pad (stopped) is one Pad Assign undo step; the
    // Pattern screen's next UNDO (then SHIFT+UNDO) takes it back while the pattern and the
    // pad map are as they were. 0 none, 1 = UNDO undoes it, 2 = SHIFT+UNDO redoes it
    uint32_t padClearSerial = 0;
    // v1 item 2 (Mike 2026-11-30): in edit mode the Pattern screen's ERASE / SHIFT+ERASE
    // (the Tracker's Delete / backspace) act on the release, and only when no pad was hit
    // while ERASE was held, so ERASE + pad doesn't delete the cursor cell / a row first
    bool eraseHeldBack = false, eraseUsed = false, eraseShift = false;
    uint8_t padClearState = 0;
    bool padClearPatternSame();
    void padClearRemember();
    int8_t buttonHeld[128];     // MPC button note -> Tracker button sent on press
};
