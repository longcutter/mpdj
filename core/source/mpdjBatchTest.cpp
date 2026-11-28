// MPDJ (2026-11-16): MPDJ_BATCH_TEST=1 runs every stand-alone self-test (programs,
// pads, slices) and checks the logic behind the features built on 2026-11-16 that
// can run without the screen or audio: Chance conditions, Euclidean rotation,
// per-track swing's delay, Capture's row / micromove, the Turing Machine. Prints one
// line per check that fails and a summary; exits. MIT, see NOTICE.md (MPDJ additions).
#include "mpdjBatchTest.h"

#include "mpdjPads.h"
#include "mpdjPrograms.h"
#include "mpdjSlices.h"
#include "mtSequencer.h"
#include "mtStructs.h"
#include "turing/turing.h"
#include "mpdjGenPreview.h"
#include "turing/drumGrid.h"
#include "mpdjSkipBack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef PLATFORM_MPC
namespace
{
int s_fail = 0, s_pass = 0;
const char* s_section = "";

void check(bool ok, const char* what)
{
    if (ok)
        s_pass++;
    else
    {
        s_fail++;
        printf("batch test: FAIL [%s] %s\n", s_section, what);
    }
}

// run one of the older self-tests the way its env variable would
int runOld(const char* env, int (*fn)())
{
    setenv(env, "1", 1);
    int rc = fn();
    unsetenv(env);
    return rc;
}

void chance()
{
    s_section = "chance";
    auto& f = sequencer.fx;
    check(sequencer.mpdjTestChance(0, f.CHANCE_FIRST, 0, false), "1ST plays on the first pass");
    check(!sequencer.mpdjTestChance(0, f.CHANCE_FIRST, 1, false), "1ST silent on the second");
    check(!sequencer.mpdjTestChance(0, f.CHANCE_NOT_FIRST, 0, false), "!1S silent on the first");
    check(sequencer.mpdjTestChance(0, f.CHANCE_NOT_FIRST, 3, false), "!1S plays later");
    check(sequencer.mpdjTestChance(0, f.CHANCE_FILL, 2, true), "FIL plays with Fill");
    check(!sequencer.mpdjTestChance(0, f.CHANCE_FILL, 2, false), "FIL silent without");
    check(!sequencer.mpdjTestChance(0, f.CHANCE_NOT_FILL, 2, true), "!FL silent with Fill");
    check(sequencer.mpdjTestChance(0, f.CHANCE_NOT_FILL, 2, false), "!FL plays without");
    check(sequencer.mpdjTestChance(0, 100, 5, false), "100 % always plays");
    check(!sequencer.mpdjTestChance(0, 0, 5, false), "0 % never plays");
    check(f.CHANCE_MAX < 256, "Chance values fit a byte");
}

void euclid()
{
    s_section = "euclid";
    auto saved = sequencer.selection;
    sequencer.selection.firstStep = 0;
    sequencer.selection.lastStep = 15;
    auto hits = [](int rot) {
        sequencer.mpdjEuclidRotate = (int16_t)rot;
        uint32_t m = 0;
        for (int s = 0; s < 16; s++)
            if (sequencer.isEuclideanStep((uint8_t)s, 4))
                m |= 1u << s;
        sequencer.mpdjEuclidRotate = 0;
        return m;
    };
    check(hits(0) == 0x1111, "4 in 16: steps 1, 5, 9, 13");
    check(hits(2) == 0x4444, "rotate 2: steps 3, 7, 11, 15");
    check(hits(16) == hits(0), "rotate by the length = none");
    check(hits(17) == hits(1), "rotation wraps");
    sequencer.selection = saved;
}

void swing()
{
    s_section = "swing";
    check(Sequencer::mpdjSwingDelay(50) == 0, "50 % = no delay");
    check(Sequencer::mpdjSwingDelay(66) == 15, "66 % = 15 / 48 of a row");
    check(Sequencer::mpdjSwingDelay(75) == 24, "75 % = half a row");
    check(Sequencer::mpdjGrooveDelay(1, 66, 0) == 15 && Sequencer::mpdjGrooveDelay(2, 66, 0) == 0,
          "16ths: odd rows only");
    check(Sequencer::mpdjGrooveDelay(2, 75, 1) == 48 && Sequencer::mpdjGrooveDelay(1, 75, 1) == 0 &&
            Sequencer::mpdjGrooveDelay(6, 75, 1) == 48,
          "8ths: the second 8th of each beat");
    check(Sequencer::mpdjGrooveDelay(1, 50, 0) == 0, "50 % = straight");
}

void capture()
{
    s_section = "capture";
    int row;
    int8_t mm;
    mpdjCaptureRow(10 * 48 + 30, 32, true, &row, &mm);
    check(row == 11 && mm == -1, "TC on: a late hit goes to the next row");
    mpdjCaptureRow(10 * 48 + 10, 32, true, &row, &mm);
    check(row == 10 && mm == -1, "TC on: an early hit stays");
    mpdjCaptureRow(10 * 48 + 30, 32, false, &row, &mm);
    check(row == 10 && mm > 50, "TC off: its row + micromove");
    mpdjCaptureRow(31 * 48 + 40, 32, true, &row, &mm);
    check(row == 0, "TC on: the last row's late hit wraps to row 1");
    mpdjCaptureRow((int64_t)5 * 32 * 48 + 7 * 48, 32, true, &row, &mm);
    check(row == 7, "later passes fold onto the pattern");
}

void turingGen()
{
    s_section = "turing";
    uint8_t keepScale = mtProject.values.padBoardScale, keepRoot = mtProject.values.padBoardRootNote;
    mtProject.values.padBoardScale = 0; // chromatic
    int16_t a[64], b[64];
    cTuring::generate(0xA5C3, 8, 0, 100, 48, 2, 1234, 64, a);
    bool loops = true, inRange = true;
    for (int r = 0; r < 64; r++)
    {
        if (r >= 8 && a[r] != a[r - 8])
            loops = false;
        if (a[r] < 48 || a[r] >= 72)
            inRange = false;
    }
    check(loops, "Change 0 (locked): an 8-step loop repeats");
    check(inRange, "Density 100: every row a note inside Low + Range");
    cTuring::generate(0xA5C3, 8, 0, 0, 48, 2, 1234, 64, b);
    bool none = true;
    for (int r = 0; r < 64; r++)
        none = none && b[r] < 0;
    check(none, "Density 0: no hits");
    cTuring::generate(0xA5C3, 8, 40, 50, 48, 2, 99, 64, a);
    cTuring::generate(0xA5C3, 8, 40, 50, 48, 2, 99, 64, b);
    check(memcmp(a, b, sizeof a) == 0, "same seed + settings = same rows");
    mtProject.values.padBoardScale = 2; // Major
    mtProject.values.padBoardRootNote = 0;
    cTuring::generate(0x1234, 16, 30, 100, 48, 3, 7, 64, a);
    static const bool kMajor[12] = { 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1 };
    bool inScale = true;
    for (int r = 0; r < 64; r++)
        if (a[r] >= 0 && !kMajor[a[r] % 12])
            inScale = false;
    check(inScale, "C major: only scale notes");
    int8_t vel[64];
    cTuring::generate(0xFFFF, 16, 50, 100, 48, 2, 3, 64, a, vel);
    bool velOk = true;
    for (int r = 0; r < 64; r++)
        velOk = velOk && vel[r] >= 20 && vel[r] <= 80;
    check(velOk, "velocity 20-80");
    cTuring::generate(0xFFFF, 16, 50, 100, 48, 2, 3, 64, a, vel, 30, 40);
    int lo = 127, hi = -1;
    for (int r = 0; r < 64; r++)
    {
        lo = vel[r] < lo ? vel[r] : lo;
        hi = vel[r] > hi ? vel[r] : hi;
    }
    check(lo >= 30 && hi <= 40 && hi > lo, "Vol min / max 30-40");
    cTuring::generate(0xFFFF, 16, 50, 100, 48, 2, 3, 64, a, vel, 45, 45);
    velOk = true;
    for (int r = 0; r < 64; r++)
        velOk = velOk && vel[r] == 45;
    check(velOk, "Vol min = max: one level");
    // the settings travel with the project (MPDJ block version 11)
    auto keep = mtProject.mpdjTuring;
    mtProject.mpdjTuring = { 1, 3, 9, 12, 40, 70, 36, 3, 2, 1, 0xBEEF, 0x12345678 };
    static strMpdjProjectData file;
    programsWriteToFile(file);
    mtProject.mpdjTuring = {};
    programsReadFromFile(file);
    check(mtProject.mpdjTuring.valid == 1 && mtProject.mpdjTuring.reg == 0xBEEF &&
            mtProject.mpdjTuring.seed == 0x12345678 && mtProject.mpdjTuring.mode == 2,
          "settings round trip");
    file.version = 10;
    programsReadFromFile(file);
    check(!mtProject.mpdjTuring.valid, "a version 10 block: none");
    mtProject.mpdjTuring = keep;
    mtProject.values.padBoardScale = keepScale;
    mtProject.values.padBoardRootNote = keepRoot;
}
void drumGridGen()
{
    s_section = "drum grid";
    static int8_t a[cDrumGrid::kParts][128], b[cDrumGrid::kParts][128];
    const int half[cDrumGrid::kParts] = { 50, 50, 50, 0 };
    cDrumGrid::generate(0, 0, half, 0, 1, 16, a);
    auto steps = [](const int8_t* part) {
        uint32_t m = 0;
        for (int s = 0; s < 16; s++)
            if (part[s] >= 0)
                m |= 1u << s;
        return m;
    };
    check(steps(a[0]) == 0x1111, "four on the floor: kick on 1, 5, 9, 13");
    check(steps(a[1]) == 0x1010, "snare on 5 and 13");
    check(steps(a[2]) == 0x4444, "hat on the off-beat 8ths");
    check(a[0][0] == 100 && a[2][2] >= 50 && a[2][2] <= 100, "levels 50-100 % of the program's volume");
    const int withOpen[cDrumGrid::kParts] = { 50, 50, 50, 50 };
    cDrumGrid::generate(0, 0, withOpen, 0, 1, 16, a);
    check(steps(a[3]) == 0x4000 && steps(a[2]) == 0x0444, "open hat on the last off-beat, in the closed hat's place");
    const int none[cDrumGrid::kParts] = { 0, 0, 0, 0 };
    cDrumGrid::generate(128, 200, none, 50, 9, 64, a);
    bool silent = true;
    for (int p = 0; p < cDrumGrid::kParts; p++)
        for (int r = 0; r < 64; r++)
            silent = silent && a[p][r] < 0;
    check(silent, "density 0: nothing");
    const int full[cDrumGrid::kParts] = { 100, 70, 90, 40 };
    cDrumGrid::generate(200, 90, full, 60, 77, 64, a);
    cDrumGrid::generate(200, 90, full, 60, 77, 64, b);
    check(memcmp(a, b, sizeof a) == 0, "same settings and seed = same rows");
}
void padChanceCheck()
{
    s_section = "pad chance";
    auto keep = mtProject.pads;
    check(padChance(5) == 100, "default: always");
    setPadChance(5, 55);
    check(padChance(5) == 55, "set 55 %");
    setPadChance(5, 0);
    check(padChance(5) == 5, "at least 5 %");
    setPadChance(5, 40);
    static strMpdjProjectData file;
    programsWriteToFile(file);
    setPadChance(5, 100);
    programsReadFromFile(file);
    check(padChance(5) == 40, "round trip");
    file.version = 12;
    programsReadFromFile(file);
    check(padChance(5) == 100, "a version 12 block: always");
    mtProject.pads = keep;
}

void skipBack()
{
    s_section = "skip-back";
    static int16_t l[44100], r[44100];
    memset(l, 0, sizeof l);
    memset(r, 0, sizeof r);
    uint32_t from, to;
    check(!mpdjSkipBackTrim(l, r, 44100, &from, &to), "silence: nothing to save");
    for (int i = 10000; i < 20000; i++)
        r[i] = (int16_t)((i & 1) ? 3000 : -3000);
    check(mpdjSkipBackTrim(l, r, 44100, &from, &to) && from == 10000 - 2205 && to == 20000 + 8820,
          "trimmed to the sound, 50 ms before, 200 ms after");
    for (int i = 40000; i < 44100; i++)
        l[i] = (int16_t)((i & 1) ? 2000 : -2000);
    check(mpdjSkipBackTrim(l, r, 44100, &from, &to) && to == 44100, "a sound at the end keeps the end");
    // Skip 001 (2026-11-27): a lone click at -42 dBFS, near silence, the music much later
    static int16_t ll[44100 * 6], rr[44100 * 6];
    memset(ll, 0, sizeof ll);
    memset(rr, 0, sizeof rr);
    for (int i = 0; i < 44100 * 6; i++)
        ll[i] = rr[i] = (int16_t)((i % 7) - 3); // -70 dBFS hiss
    ll[2205] = rr[2205] = 260;                  // the click
    for (int i = 44100 * 4; i < 44100 * 5; i++)
        ll[i] = rr[i] = (int16_t)((i & 1) ? 1640 : -1640); // music at -26 dBFS
    ll[44100 * 5 + 30000] = 300;                          // a click after the music
    check(mpdjSkipBackTrim(ll, rr, 44100 * 6, &from, &to) && from == 44100 * 4 - 2205 &&
            to == 44100 * 5 + 8820,
          "a lone click before or after the music doesn't count");
    memset(ll, 0, sizeof ll);
    memset(rr, 0, sizeof rr);
    ll[100] = 3000; // only a click: kept (it is the loudest thing there)
    check(mpdjSkipBackTrim(ll, rr, 44100 * 6, &from, &to) && from == 0 && to == 101 + 8820,
          "only a click: kept");
}
void genPreview()
{
    s_section = "preview";
    static MpdjStep rows[Sequencer::MAXSTEP + 1];
    memset(rows, 0, sizeof rows);
    rows[5].note = 64;
    rows[5].instrument = 7;
    MpdjStep out;
    mpdjPreviewOff();
    check(!mpdjPreviewStep(2, 5, out), "off: the pattern plays");
    mpdjPreviewSet(2, rows);
    check(mpdjPreviewStep(2, 5, out) && out.note == 64 && out.instrument == 7, "on: the generator's row plays");
    check(!mpdjPreviewStep(3, 5, out), "other tracks: the pattern plays");
    rows[5].note = 65;
    mpdjPreviewSet(2, rows);
    check(mpdjPreviewStep(2, 5, out) && out.note == 65, "a change shows at once");
    // several tracks at once (the Drum Grid's pads 1-4)
    mpdjPreviewRows(4)[0].note = 40;
    mpdjPreviewRows(9)[0].note = 41;
    mpdjPreviewPublish((1u << 4) | (1u << 9));
    check(mpdjPreviewStep(4, 0, out) && out.note == 40 && mpdjPreviewStep(9, 0, out) && out.note == 41 &&
            !mpdjPreviewStep(2, 5, out),
          "two tracks: both play the grid, others the pattern");
    mpdjPreviewOff();
    check(!mpdjPreviewStep(2, 5, out), "off again");
}
} // namespace

int batchSelfTest()
{
    const char* v = getenv("MPDJ_BATCH_TEST");
    if (!v || !*v || *v == '0')
        return -1;
    printf("batch test: the older self-tests first\n");
    int older = 0;
    older += runOld("MPDJ_PROGRAMS_TEST", programsSelfTest) != 0;
    older += runOld("MPDJ_PADS_TEST", padsSelfTest) != 0;
    older += runOld("MPDJ_SLICES_TEST", slicesSelfTest) != 0;
    chance();
    euclid();
    swing();
    capture();
    turingGen();
    drumGridGen();
    skipBack();
    padChanceCheck();
    genPreview();
    printf("batch test: programs / pads / slices %s; %d checks passed, %d failed\n",
           older ? "FAILED (see above)" : "passed", s_pass, s_fail);
    printf("batch test: %s\n", (older || s_fail) ? "FAILED" : "passed");
    return (older || s_fail) ? 1 : 0;
}
#else
int batchSelfTest() { return -1; }
#endif
