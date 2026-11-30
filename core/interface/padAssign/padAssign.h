// MPDJ (step 5d): the Pad Assign screen, opened with PROGRAM EDIT (SHIFT+PROGRAM EDIT until 2026-11-22) on
// the MPC. A 4x4 grid of the current bank's pads, the selected pad's settings
// as a list, and the same settings on the eight screen-button labels. Hitting
// a pad selects and plays it; the bank buttons switch banks. MIT, see
// NOTICE.md (MPDJ additions).
#pragma once

#include "core/modulesBase.h"
#include "padGridControl.h"
#include "paramValueList.h"

class cPadAssign : public ModuleBase
{
  public:
    enum Param : uint8_t
    {
        ParamProgram,
        ParamTrack,
        ParamTune,
        ParamLevel,
        ParamMode,
        ParamChoke,
        ParamCut,
        ParamColor,
        ParamDynamics, // 2026-11-16: per-pad dynamics and velocity curve
        ParamCurve,
        ParamSlice, // 2026-11-16: the slice a pad plays (slice layer to bank)
        ParamChance, // 2026-11-16: recorded hits get a Chance FX (100 % = none)
        ParamCount
    };

    virtual void update(); // finishes a program copy (5d-4)
    virtual void start(uint32_t options);
    virtual void stop();
    virtual void initDisplayControls();
    virtual void destroyDisplayControls();

    // From the platform: a pad hit on this screen selects it (0-63); a bank
    // button shows that bank (the same pad number there)
    void selectPad(int pad);
    uint8_t selectedParam() const { return param; }
    int padAt(float x, float y) const; // touch -> pad, -1 off the grid

    // 5d-4: COPY + pad = the selected pad onto `dst` with its own copy of the
    // program; SHIFT+COPY + pad (shareProgram) = same program. The target keeps
    // its track. Returns a message for a popup.
    const char* copyPad(int dst, bool shareProgram);
    static constexpr int kGridX = 6, kGridY = 34, kGridW = 470, kGridH = 382;
    void showBank(int bank);
    int selectedPad() const { return selPad; }
    // Q-Link 3: the setting
    void moveParam(int steps);
    void selectParam(int p); // a screen button / label touch
    // QL1 / QL2 (Left / Right / Up / Down) move around the grid
    void moveSelection(int dx, int dy);

    // QL4 / main encoder: change the selected setting of the selected pad (5d-2)
    void changeValue(int steps);
    bool applyValue(int steps); // one change, false if nothing changed

    // 5d-6: UNDO / SHIFT+UNDO on Pad Assign; return a popup message
    const char* undo();
    const char* redo();
    // a pad-map change made elsewhere (slice layer to bank, ERASE + pad): one undo step
    // here; returns its serial. canUndoStep / canRedoStep: that step is the next to undo /
    // redo and the pad map is as it left it (the Pattern screen's UNDO, v1 item 2)
    static uint32_t recordStep(const strPadMap& before, const char* what);
    static bool canUndoStep(uint32_t serial);
    static bool canRedoStep(uint32_t serial);

    void refresh();

  private:
    int selPad = 0;
    uint8_t param = 0;

    hControl grid = -1;
    hControl list = -1;
    hControl label[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    hControl bgLabel = -1;

    strPadGridData gridData;
    strParamValueList listData;
    char paramNames[ParamCount][16];
    char paramValues[ParamCount][24];
    char* paramNamePtrs[ParamCount];
    char* paramValuePtrs[ParamCount];
    char labelValues[ParamCount][12];
    char title[32];

    void fillValues();
};

extern cPadAssign padAssign;
