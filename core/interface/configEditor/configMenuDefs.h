#ifndef INTERFACE_CONFIGEDITOR_CONFIGMENUDEFS_H_
#define INTERFACE_CONFIGEDITOR_CONFIGMENUDEFS_H_

#include "mtStructs.h"
#include "scales.h"
#include <stdint.h>

typedef enum enMenuType
{
    menuTypeEmpty,
    menuTypeGroup,
    menuTypeItem,

} menu_t;

typedef enum enMenuItemType
{
    menuItemTypeEmpty,
    menuItemTypeValueU8,
    menuTypeItemListValues,
    menuTypeItemListText,
    menuTypeItemListTextWithAction,
    menuTypeItemLabel,
    menuTypeItemLabelPtr,
    menuTypeItemActionButton,

} menu_item_t;

struct strItemTypeValue8
{
    uint8_t* value;
    uint8_t min;
    uint8_t max;
    uint8_t interval; // narazie nie uzywane
    uint8_t dev;
};

struct strItemTypeListValues
{
    uint8_t* value;
    uint8_t min;
    uint8_t max;
    uint8_t interval; // narazie nie uzywane
    uint8_t dev;
};

struct strItemTypeListText
{
    uint8_t* value;
    uint8_t count;
    const char* const* ptrText;
};

struct strItemTypeListTextWithAction
{
    uint8_t* value;
    uint8_t count;
    const char* const* ptrText;
    void (*funct1)(void) = nullptr;
};

struct strItemTypeLabel
{
    const char* text;
};

struct strItemTypeLabelPtr
{
    const char** text;
};

struct strItemTypeActionButton
{
    void (*funct1)(void) = nullptr;
    void (*funct2)(void) = nullptr;
};

const char emptyName[5] = "";
const char* const ptrEmptyName = emptyName;

//===========================================================
//===========================================================
//===========================================================
// templates

const char* const onOffStateTexts[2] = {
    "Off",
    "On",
};

// general

const char* const brightness[3] = {
    "Low",
    "Medium",
    "High",
};

const char* const lineInOutType[3] = {
    "Stereo",
    "Mono Left",
    "Mono Right",
};

const char* const themeChoices[3] = {
    "Original",
    "Monochrome",
    "Anniversary",
};

const char* const ptrFont[2] = {
    "Original",
    "New",
};

const char* const radioRegion[4] = {
    "Europe",
    "US",
    "Australia",
    "Japan",
};

const char* const recOptionsTexts[4] = {
    "Only notes",
    "Microtiming",
    "Velocity",
    "Microtiming + Velocity",
};

const char* const recThresholdTexts[16] = {
    "0",
    "-4",
    "-8",
    "-12",
    "-16",
    "-20",
    "-24",
    "-28",
    "-32",
    "-36",
    "-40",
    "-44",
    "-48",
    "-52",
    "-56",
    "-60",
};

const char* const performanceSourceTexts[2] = {
    "Global",
    "Per Project",
};

const char* const padsLayoutTexts[12] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12",
};

const char* const limiterModeTexts[2] = {
    "Subtle",
    "Extreme",
};

const char* const sendsModeTexts[2] = { "Pre-fader", "Post-fader" };

const char* const numberingModeTexts[3] = {
    "Decimal, Steps from 0",
    "Decimal, Steps from 1",
    "Hexadecimal",
};

const char* const padPreviewInPatternEditTexts[3] = {
    "Off",
    "Track",
    "Pattern",
};

const char* const patternArrangementTexts[3] = {
    "Vertical Revolver",
    "Vertical Original",
    "Horizontal",
};

const char* const patternInfoTexts[3] = {
    "Additional info",
    "Track names",
    "Off",
};

// metronome

const char* const metroTimeSig[12] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12",
};

//===========================================================
//===========================================================
//===========================================================
// midi

const char* const clockIn[3] = {
    "Internal",
    "USB",
    "MIDI In jack",
};

const char* const midiOut[4] = {
    "Off",
    "USB",
    "MIDI Out jack",
    "USB + MIDI Out jack",
};

const char* const midiIn[4] = {
    "Off",
    "USB",
    "MIDI In jack",
    "USB + MIDI In jack",
};

const char* const middleC[4] = {
    "C-3",
    "C-4",
    "C-5",
    "C-6",
};

const char* const notesChannel[17] = {
    "ALL", "CH1",  "CH2",  "CH3",  "CH4",  "CH5",  "CH6",  "CH7",  "CH8",
    "CH9", "CH10", "CH11", "CH12", "CH13", "CH14", "CH15", "CH16",
};

const char* const slaveClockComp[kExternalClockCompMaxVal + 1] = {
    "-6", "-5", "-4", "-3", "-2", "-1", "0", "1", "2", "3", "4", "5", "6",
};

const char* const kUsbAudioList[4] = {
    "Off",
    "Input",
    "Output",
    "Input + Output",
};
//############################################################################################
//						OPISY PARAMETROW MENU CONFIG
//############################################################################################

const char pattDivDesc[] = {
    "Highlights each chosen step, to give you better visual feedback in the pattern. "
};

const char radioRegDesc[] = { "Adjusts radio frequencies to the chosen region." };

const char displBrightDesc[] = { "Sets display brightness. " };

const char displThemeDesc[] = { "Selects the color scheme of the user interface." };

const char displFontDesc[] = { "Selects the font of the user interface." };

#ifdef PLATFORM_MPC
const char* const buttonLightsTexts[4] = { "Off", "Dim", "Bright", "Dynamic" };
const char* const tapFlashTexts[3] = { "Off", "Dim", "Bright" };
const char buttonLightsDesc[] = { "MPC button lights. Dim / Bright: active buttons lit at that level, the rest off. Dynamic: available dim, active bright." };
const char tapFlashDesc[] = { "Flashes TAP TEMPO on each beat." };
const char* const padCurveTexts[3] = { "Soft", "Normal", "Hard" };
const char* const padTopTexts[39] = { "10%", "15%", "20%", "25%", "30%", "35%", "40%", "45%", "50%", "55%", "60%", "65%", "70%", "75%", "80%", "85%", "90%", "95%", "100%", "105%", "110%", "115%", "120%", "125%", "130%", "135%", "140%", "145%", "150%", "155%", "160%", "165%", "170%", "175%", "180%", "185%", "190%", "195%", "200%" };
const char* const padVelVolTexts[2] = { "Off", "On" };
const char padCurveDesc[] = { "How pad velocity maps to level. Soft: light hits come out louder. Hard: you have to hit harder." };
const char padTopDesc[] = { "A full pad hit's level as a percentage of the program's volume (100%: a full hit plays at the program's volume)." };
const char* const notesSourceTexts[2] = { "Last pad", "Title bar" };
const char* const tcDefaultTexts[2] = { "Off", "On" };
const char* const fullLevelTexts[2] = { "Off", "On" };
const char* const popupTimeTexts[7] = { "0.5 s", "1 s", "1.5 s", "2 s", "3 s", "4 s", "5 s" };
const char popupTimeDesc[] = { "How long popup messages stay on screen (Full Level on, Notes: Minor, View: ...). Longer notices that need reading keep their own time." };
const char* const mpdjOffOnTexts[] = { "Off", "On" };
const char* const screensaverTimeTexts[] = { "1 min", "2 min", "5 min", "10 min", "15 min", "30 min" };
const char* const screensaverKindTexts[] = { "Logo", "Starfield", "Meters" };
const char screensaverDesc[] = { "After a while with no control touched the screen shows a moving picture; any control brings the screen back (that first press does nothing else; pads still play)." };
const char screensaverTimeDesc[] = { "How long without a control touched before the screensaver starts." };
const char screensaverKindDesc[] = { "Logo: the MPDJ logo drifting, its colour cycling. Starfield: stars flying faster with the music. Meters: the 16 tracks, master and a scope (also SHIFT+TRACK MIX)." };
const char* const captureToTexts[] = { "Pad tracks", "Cursor track" };
const char* const stepVolumeTexts[] = { "Absolute", "Relative" };
const char* const performancePadsTexts[] = { "FX rows", "Pad map" };
const char performancePadsDesc[] = { "What the pads do on the Performance screen. FX rows: each pad picks an effect row of a slot (the Tracker's way). Pad map: the pads play their programs, as on every other screen." };
const char stepVolumeDesc[] = { "Relative: a step's volume is relative to its program's volume (50 = the program's level), so Program Parameters' Volume turns down every note of the program. Absolute: the step's volume replaces it (the Tracker's rule)." };
const char* const takeLengthTexts[] = { "1 loop", "2 loops", "4 loops", "Until STOP" };
const char takeLengthDesc[] = { "SAMPLER + PLAY START records a take from the inputs while the pattern plays: from the next pattern start for this long." };
const char* const takeTrackTexts[] = { "First empty track", "Cursor track" };
const char takeTrackDesc[] = { "Where a take's note goes (row 1): the first track with no notes in the pattern, or the track the cursor is on." };
const char captureToDesc[] = { "SHIFT + OVER DUB (Capture) writes the hits onto each pad's own track, or all onto the track the cursor is on." };
const char* const mpdjBrightnessTexts[] = { "10 %", "20 %", "30 %", "40 %", "50 %", "60 %", "70 %", "80 %", "90 %", "100 %" };
const char mpdjBrightnessDesc[] = { "The screen's backlight. The screensaver dims to a quarter of this." };
const char visualsNowDesc[] = { "Show the screensaver's visuals now (also SHIFT+MENU), full brightness. Pads keep playing; any button, knob or touch ends them." };
const char screensaverDimDesc[] = { "Turn the backlight down to a quarter while the screensaver runs." };
const char* const patternViewTexts[] = { "FX", "Mic / Vol", "All six", "8 tracks" };
const char* const eightColumnTexts[] = { "Note", "Volume", "Micromove", "FX1", "FX2" };
const char* const columnHeadingsTexts[] = { "Track name", "Name + headings", "Own row" };
const char columnHeadingsDesc[] = { "The track header on the Pattern screen (4- and 6-column views). Track name: the Tracker's own, each track's name over the top row. Name + headings: the track number with the column headings (FX1, FX2 or Mov, Vol...) beside it. Own row: the track name on the top row and every column's heading on the next (Not, or Sli on a Beat Slice program; Pgm, Vol, Mov, FX1, FX2); the pattern shows two rows fewer." };
const char eightColumnDesc[] = { "The 8-track Pattern view shows Program and this column for 8 tracks (headers show track numbers). Volume suits mixing step levels." };
const char patternViewDesc[] = { "The view the Pattern screen starts in: FX (Note, Program, FX1, FX2 for 4 tracks), Mic / Vol (Note, Program, Micromove, Volume) all six columns for 3 tracks, or 8 tracks of Program + one column (8-track column). SHIFT + touch Q-Link 3 cycles the four." };
const char quickControlDesc[] = { "Q-Link mode 4 (press Q-LINK until the 4th light): the effect this knob writes into the step under the Pattern cursor, or into every marked step that already has it." };
const char fullLevelDesc[] = { "FULL LEVEL in new projects. On: pads play and record at the Pad full hit level, however hard they are hit (16 Levels keeps its levels). Each project keeps its own FULL LEVEL setting." };
const char* const padLightsTexts[3] = { "Off", "Dim", "Bright" };
const char* const padColorModeTexts[3] = { "One color", "Rainbow", "Track" };
const char padColorModeDesc[] = { "The color of pads set to Auto in Pad Assign. One color: all the same (Pad default color). Rainbow: a gradient across the 16 pads, red at the bottom left to violet at the top right. Track: each pad its track's color." };
const char* const padDefaultColorTexts[18] = { "Red-orange", "Orange", "Yellow", "Lime", "Green", "Teal", "Cyan", "Sky", "Blue", "Violet", "Magenta", "Pink", "Salmon", "Mint", "Lavender", "White", "Red", "Light gray" };
const char padDefaultColorDesc[] = { "The color Auto pads show when Pad colors is One color." };
const char padLightsDesc[] = { "Pad lights on the Pattern screen: dark when a pad's program slot is empty, a dim color when it holds a program, brighter (by velocity) when it plays, from the pad or the pattern." };
const char tcDefaultDesc[] = { "Timing correct (the TC button) when MPDJ starts. On: live recording puts every hit on the nearest row, no micromove. Off: micromoves are recorded. TC switches it until the next start." };
const char notesSourceDesc[] = { "What Notes mode (SHIFT+16 LEVELS) plays. Last pad: the program of the last pad you hit, on its track. Title bar: the program in the title bar, on the cursor's track." };
const char padVelVolDesc[] = { "Recording writes each pad hit's velocity into the volume column. Off: the column stays empty and notes play at the program's volume." };
#endif
const char padsBrightDesc[] = { "Sets the brightness of the pad lights in the grid." };

const char recNotesDesc[] = {
    "Sets what information is stored when recording: quantized notes only, notes with microtiming, "
    "quantized notes with velocity, or notes with microtiming and velocity. You need to record "
    "with an external MIDI device "
    "to record velocity. "
};

const char recThresholdDesc[] = {
    "Defines in microtiming units, how soon notes should be captured by live recording. This is useful when you play too early during a preroll."
};

const char perfPresDesc[] = { "You can store your Perform presets globally (the same settings for "
                              "all projects) or locally (each project has its own presets)." };

#ifdef TRACKER_MINI
const char scaleDesc[] = {
    "The selected scale applies to the Note popup display and the notes generated "
    "by the Random Note FX. All scales are based on equal temperament tuning."
};
#else
const char scaleDesc[] = {
    "All scales use equal temperament tuning. Use the chromatic scale if you want the pad board to "
    "use all twelve semitones. "
    "This gives you four full octaves with the base note in the first column of each line. "
};
#endif

const char rootNoteDesc[] = { "Defines the note at the bottom-left of the Note popup." };

const char padLayDesc[] = {
    "For the first (leftmost) column in the Note popup, this value sets how many semitones higher "
    "should each note in the row above be compared to the row below. For example, "
    "a value of 3 will make the note above the Root the 4th note of the scale (1 + 3), "
    "the note two rows above the Root the 7th note (1 + 3 + 3), and so on. "
    "Use this setting to customise your Note popup for more convenient note selection. "
};

const char antialDesc[] = { "Disabling anti-aliasing gives the vintage feeling. The samples are "
                            "harsher when detuned heavily. " };

const char limiterDesc[] = { "Determines how attack and release of the limiter are treated. Subtle "
                             "limiting gives a more transparent sound but will "
                             "not be able to catch very sudden changes in amplitude. Extreme "
                             "limiting reacts much faster which colors the sound. " };

const char sendsDesc[] = { "Pre-fader sends are independent of the program volume. This allows "
                           "the wet signal to be louder than the dry signal. "
                           "Post-fader sends are proportional to the program volume. This gives "
                           "a more consistent sound when volume is modulated. " };

const char headroomDesc[] = {
    "Enables more headroom in the audio signal path by reducing the input gain of sample playback "
    "at the source to avoid clipping and improve overall dynamic range."
};

const char snapToZeroDesc[] = {
    "When setting Start/End markers in Sample Playback editor, sudden sample amplitude changes can "
    "cause pops and clicks. To avoid this, activate this mode to automatically snap the markers "
    "when they are set close to the zero amplitude points which are indicated with the green "
    "marker color."
};

const char hexModeDesc[] = { "Enable the throwback hex goodness: pattern step numbers start with "
                             "00 and use sixteen digits (A means 10, B means 11, and so "
                             "on all the way to F which means 15). This allows for easy alignment "
                             "with music: your music bars will always start with pattern "
                             "steps 00, 10, 20, 30, ... Each bar's quarternote beat steps end with "
                             "the digits ..0, ..4, ..8, and ..C. " };

const char patternArraDesc[] = { "Pattern arrangement type" };

const char patternInfo[] = { "Pattern info" };

const char lineInChannelDesc[] = {
#ifdef PLATFORM_IMX
    "Sets physical Line Input channel configuration for Global Mixer and Sample Recorder: "
    "monitoring and recording can be in Stereo or use the selected Left / Right channel."
#else
    "Sets physical Line Input channel configuration for Global Mixer and Sample Recorder: only "
    "monitoring can be Stereo but recording will sum to mono. Mono settings use the selected Left "
    "/ Right channel for both monitoring and recording."
#endif
};

const char usbAudioDesc[] = {
    "Enables audio over USB. For best results connect the device directly to your computer USB "
    "port (USB hubs are not supported) before launching your DAW and set it up as an aggregate "
    "audio device. Find more details in our user manual at polyend.com"
};

const char padsPrevDesc[] = { "On the Pattern editor screen, the grid pads can highlight the note "
                              "in the active line. Choose between highlighting only the "
                              "active track's notes, or the entire pattern's active line. " };

const char firmUpdDesc[] = {

    "Before updating save\n"
    "your current project\n"
    "to prevent any\n"
    "potential data loss.\n"
    "After update create\n"
    "a new project\n"
    "to initialize\n"
    "the Config\n"
    "settings correctly.\n\n"

    "The files listed\n"
    "here are in the\n"
    "Firmware/ dir\n"
    "on your SD card.\n\n"

    "Find new firmware\n"
    "versions on\n"
    "polyend.com."
};

const char slaveClockCompDesc[] = { "Allows compensating latency of incoming clock signal by "
                                    "number of clock pulses, where 1 pulse = 1/6 of step. "
                                    "Use this with \"Clock in\" set to MIDI IN jack or USB. " };

const char supportedCcInDesc[] = { "Supported incoming CC\nmessages:\n\nCC41 - CC48\n(performance "
                                   "mode track),\n\nCC51 - CC62\n(performance mode slot),"
                                   "\n\nCC71 - CC82\n(master mixer levels)." };

#ifdef TRACKER_MINI

const char setupFunctionKeysDesc[] = { "" };

#endif

#endif /* INTERFACE_CONFIGEDITOR_CONFIGMENUDEFS_H_ */
