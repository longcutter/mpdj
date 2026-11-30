#include <string.h>

#include "ConfigManager.h"
#include "Platform.h"
#include "core/interface.h"
#include "display.h"
#include "ThemeManager.h"

#include "mtStructs.h"

#include "performanceMode/performanceEngine.h"

#include "convertOldFileVersionVolume.h"
#include "mtConfig.h"
#include "mpdjQuick.h"

void firmwareVersionChangeMini();
void firmwareVersionChange();
void memoryStructureChange();
void eepromStructureChange();

extern void checkFuncitonKey(int key);

static ConfigManager* configManager;

elapsedMillis save_delay;

static uint8_t saveFlag = 0;
static uint8_t saveAsapFlag = 0;

static const uint8_t eepromStructsCount = 9;
static uint8_t* eepromStructsPtr[eepromStructsCount]{
    (uint8_t*)&mtConfig.audioCodecConfig,
    (uint8_t*)&mtConfig.firmware,
    (uint8_t*)&mtConfig.midi,
    (uint8_t*)&mtConfig.values,
    (uint8_t*)&mtConfig.general,
    (uint8_t*)&mtConfig.interface,
    (uint8_t*)&mtConfig.metronome,
    (uint8_t*)&mtConfig.debug,
    (uint8_t*)&mtConfig.common,
};

static uint16_t eepromStructsSizes[]{
    sizeof(mtConfig.audioCodecConfig), sizeof(mtConfig.firmware), sizeof(mtConfig.midi),
    sizeof(mtConfig.values),           sizeof(mtConfig.general),  sizeof(mtConfig.interface),
    sizeof(mtConfig.metronome),        sizeof(mtConfig.debug),    sizeof(mtConfig.common),
};

void initConfig(Platform* platform)
{
    configManager = platform->getConfigManager();
}

void updateConfig(bool force)
{
    if (saveFlag && (save_delay > 5000 || force || saveAsapFlag))
    {
        saveAsapFlag = 0;
        saveFlag = 0;
        forceSaveConfig();
    }

    if (save_delay > 5000)
    {
        save_delay = 0;
    }
}

void saveConfig()
{
    saveFlag = 1;
}
void saveConfigAsap()
{
    saveFlag = 1;
    saveAsapFlag = 1;
}

void forceSaveConfig()
{
    strcpy(mtConfig.header.id, "EEPROM");
    mtConfig.header.id[6] = 0;
    mtConfig.header.version = CONFIG_STRUCT_VER;
    mtConfig.header.totalSize = sizeof(mtConfig);

    mtConfig.audioCodecConfig.size = sizeof(mtConfig.audioCodecConfig);
    mtConfig.firmware.size = sizeof(mtConfig.firmware);
    mtConfig.midi.size = sizeof(mtConfig.midi);
    mtConfig.values.size = sizeof(mtConfig.values);
    mtConfig.general.size = sizeof(mtConfig.general);
    mtConfig.interface.size = sizeof(mtConfig.interface);
    mtConfig.metronome.size = sizeof(mtConfig.metronome);
    mtConfig.debug.size = sizeof(mtConfig.debug);
    mtConfig.common.size = sizeof(mtConfig.common);

    //	uint16_t writedSize = 0;
    //
    //	for(uint8_t i = 0; writedSize < mtConfig.header.totalSize-1; i++)
    //	{
    //
    //
    //		// nadanie aktulanej wielkosci podstruktury
    //		memcpy(eepromStructsPtr[i], &eepromStructsSizes[i], 2);
    //
    //		writedSize += eepromStructsSizes[i];
    //	}

    configManager->writeData(((uint32_t)&mtConfig.header - (uint32_t)&mtConfig),
                             &mtConfig.header,
                             sizeof(mtConfig.header));
    configManager->writeData(((uint32_t)&mtConfig.audioCodecConfig - (uint32_t)&mtConfig),
                             &mtConfig.audioCodecConfig,
                             sizeof(mtConfig.audioCodecConfig));
    configManager->writeData(((uint32_t)&mtConfig.firmware - (uint32_t)&mtConfig),
                             &mtConfig.firmware,
                             sizeof(mtConfig.firmware));
    configManager->writeData(
      ((uint32_t)&mtConfig.midi - (uint32_t)&mtConfig), &mtConfig.midi, sizeof(mtConfig.midi));
    configManager->writeData(((uint32_t)&mtConfig.values - (uint32_t)&mtConfig),
                             &mtConfig.values,
                             sizeof(mtConfig.values));
    configManager->writeData(((uint32_t)&mtConfig.general - (uint32_t)&mtConfig),
                             &mtConfig.general,
                             sizeof(mtConfig.general));
    configManager->writeData(((uint32_t)&mtConfig.interface - (uint32_t)&mtConfig),
                             &mtConfig.interface,
                             sizeof(mtConfig.interface));
    configManager->writeData(((uint32_t)&mtConfig.metronome - (uint32_t)&mtConfig),
                             &mtConfig.metronome,
                             sizeof(mtConfig.metronome));
    configManager->writeData(
      ((uint32_t)&mtConfig.debug - (uint32_t)&mtConfig), &mtConfig.debug, sizeof(mtConfig.debug));
    configManager->writeData(((uint32_t)&mtConfig.common - (uint32_t)&mtConfig),
                             &mtConfig.common,
                             sizeof(mtConfig.common));
}

//###############################################################
//
//###############################################################
void readConfig()
{
    bool isCorrect = configManager->readData(0, &mtConfig.header, sizeof(mtConfig.header));

    if (!isCorrect)
    {
        resetConfig();
        checkConfig();
        forceSaveConfig();
        return;
    }

    bool saveConfigAtEnd = false;

    if (strcmp(mtConfig.header.id, "EEPROM") != 0) // nie rozpoznana zawartosc eepromu
    {
        // mozliwe ze w eepromie jest stary config wiec dokonaj konwersji
        recoverConfigFromOldVerison();

        // teraz napraw zawartosc jesli bylo inaczej i byl tam po prostu syf
        checkConfig();

        saveConfigAtEnd = true;
    }
    else // normalny odczyt configu w nowej wersji
    {
        uint16_t offsetToRead, sizeToRead, sizeFromEeprom;

        uint16_t configMinSize = mtConfig.header.totalSize < sizeof(mtConfig)
                                   ? mtConfig.header.totalSize
                                   : sizeof(mtConfig);

        // pierwsza pozycja do odczytu podstruktury
        offsetToRead = ((uint32_t)eepromStructsPtr[0] - (uint32_t)&mtConfig); // start+header

        for (uint8_t i = 0; i < eepromStructsCount; i++)
        {
            // odczyt zapisanej wielksoci podstruktury
            configManager->readData(offsetToRead, &sizeFromEeprom, 2);

            // ustalenie ilosci danych do odczytania
            sizeToRead =
              sizeFromEeprom < eepromStructsSizes[i] ? sizeFromEeprom : eepromStructsSizes[i];

            // odczyt
            configManager->readData(offsetToRead, eepromStructsPtr[i], sizeToRead);
#ifdef PLATFORM_MPC
            // MPDJ (2026-11-28): MPDJ appends fields to "general". A file written by an
            // older MPDJ is shorter, and its last byte may be the struct's padding (whatever
            // was in memory), which a field appended since then would read: Mike's new
            // Take length came up as "Until STOP". Fields from the last stored byte on get
            // their defaults instead (at worst the last old field is reset once).
            if (eepromStructsPtr[i] == (void*)&mtConfig.general && sizeFromEeprom < eepromStructsSizes[i] &&
                sizeFromEeprom > 2)
            {
                decltype(mtConfig.general) defaults{};
                size_t from = sizeFromEeprom - 1;
                memcpy((uint8_t*)&mtConfig.general + from, (uint8_t*)&defaults + from,
                       sizeof(mtConfig.general) - from);
            }
#endif

            // nadanie aktulanej wielkosci podstruktury - to jest przy zapisie
            // memcpy(eepromStructsPtr[i], &eepromStructsSizes[i], 2);

            // kolejna pozycja do odczytu podstruktury
            offsetToRead += sizeFromEeprom;

            if (offsetToRead >= configMinSize - 1)
            {
                break;
            }
        }

        // napraw zawartosc
        checkConfig();
    }
    if ((mtConfig.firmware.ver_1 != PRODUCT_VER_1) || (mtConfig.firmware.ver_2 != PRODUCT_VER_2) ||
        (mtConfig.firmware.ver_3 != PRODUCT_VER_3) || (mtConfig.firmware.beta != PRODUCT_BETA))
    {

#if defined(TRACKER_MINI)
        firmwareVersionChangeMini();
#elif defined(PLATFORM_IMX) // TRACKER_PLUS
// nothing todo yet
#else                       // TRACKER_OG
        firmwareVersionChange();
#endif
        mtConfig.firmware.ver_1 = PRODUCT_VER_1;
        mtConfig.firmware.ver_2 = PRODUCT_VER_2;
        mtConfig.firmware.ver_3 = PRODUCT_VER_3;
        mtConfig.firmware.beta = PRODUCT_BETA;

        saveConfigAtEnd = true;
    }

    if (mtConfig.firmware.eepromStructVer != CONFIG_STRUCT_VER)
    {
        eepromStructureChange();

        mtConfig.firmware.eepromStructVer = CONFIG_STRUCT_VER;

        saveConfigAtEnd = true;
    }

    if (saveConfigAtEnd)
    {
        forceSaveConfig();
    }
}

void checkConfig()
{

    if (mtConfig.audioCodecConfig.headphoneVolume < MASTER_VOLUME_MIN)
        mtConfig.audioCodecConfig.headphoneVolume = MASTER_VOLUME_MIN;
    else if (mtConfig.audioCodecConfig.headphoneVolume > MASTER_VOLUME_MAX)
        mtConfig.audioCodecConfig.headphoneVolume = MASTER_VOLUME_MAX;

    if (mtConfig.audioCodecConfig.inSelect >= inputSelectCount)
        mtConfig.audioCodecConfig.inSelect = inputSelectMic;
    if (mtConfig.audioCodecConfig.outSelect >= outputSelectCount)
        mtConfig.audioCodecConfig.outSelect = outputSelectHeadphones;

    if (mtConfig.audioCodecConfig.inputGain > 63)
        mtConfig.audioCodecConfig.inputGain = INPUT_MIC_GAIN_DEFAULT;

    if (mtConfig.audioCodecConfig.mutedHeadphone > 1)
        mtConfig.audioCodecConfig.mutedHeadphone = 0;
    if (mtConfig.audioCodecConfig.mutedLineOut > 1)
        mtConfig.audioCodecConfig.mutedLineOut = 0;

    if (mtConfig.audioCodecConfig.lineInLeft > 15)
        mtConfig.audioCodecConfig.lineInLeft = LINE_IN_SENS_LEVEL_DEFAULT;
    if (mtConfig.audioCodecConfig.lineInRight > 15)
        mtConfig.audioCodecConfig.lineInRight = LINE_IN_SENS_LEVEL_DEFAULT;

    if (mtConfig.audioCodecConfig.lineOutLeft > 31)
        mtConfig.audioCodecConfig.lineOutLeft = LINE_OUT_LEVEL_DEFAULT;
    else if (mtConfig.audioCodecConfig.lineOutLeft < 13)
        mtConfig.audioCodecConfig.lineOutLeft = LINE_OUT_LEVEL_DEFAULT;

    if (mtConfig.audioCodecConfig.lineOutRight > 31)
        mtConfig.audioCodecConfig.lineOutRight = LINE_OUT_LEVEL_DEFAULT;
    else if (mtConfig.audioCodecConfig.lineOutRight < 13)
        mtConfig.audioCodecConfig.lineOutRight = LINE_OUT_LEVEL_DEFAULT;

    if (mtConfig.audioCodecConfig.volume > MASTER_VOLUME_MAX)
        mtConfig.audioCodecConfig.volume = MASTER_VOLUME_MAX;

    //	mtConfig.startup.lastProjectName[PROJECT_NAME_SIZE-1] = 0;
    //	if(mtConfig.startup.startMode >= interfaceCommandsCount) mtConfig.startup.startMode =
    // interfaceOpenLastProject;
    //
    //	if(mtConfig.startup.powerState > powerStateRun)
    //	{
    //		mtConfig.startup.powerState = powerStateSleep;
    //	}

    // midi ----------------------------------------
    if (mtConfig.midi.clkIn > 2)
    {
        mtConfig.midi.clkIn = 0;
    }

    if (mtConfig.midi.clkOut > 3)
    {
        mtConfig.midi.clkOut = 0;
    }

    if (mtConfig.midi.transportIn > 2)
    {
        mtConfig.midi.transportIn = 0;
    }

    if (mtConfig.midi.transportOut > 3)
    {
        mtConfig.midi.transportOut = 0;
    }

    if (mtConfig.midi.notesOutMode > 3)
    {
        mtConfig.midi.notesOutMode = 0;
    }

    if (mtConfig.midi.notesInMode > 3)
    {
        mtConfig.midi.notesInMode = 0;
    }

    if (mtConfig.midi.notesInChannel > 16)
    {
        mtConfig.midi.notesInChannel = 0;
    }

    if (mtConfig.midi.ccInMode > 3)
    {
        mtConfig.midi.ccInMode = 0;
    }

    if (mtConfig.midi.ccInChannel > 16)
    {
        mtConfig.midi.ccInChannel = 0;
    }

    if (mtConfig.midi.middleC > 3)
    {
        mtConfig.midi.middleC = 2;
    }

    mtConfig.midi.slaveClockComp =
      clamp(mtConfig.midi.slaveClockComp, (uint8_t)0, (uint8_t)kExternalClockCompMaxVal);

    // VALUES CHECK  --------------------
    if (mtConfig.values.padsLightBack > 31)
        mtConfig.values.padsLightBack = PADS_LIGHT_BACK_DEFAULT;
    if (mtConfig.values.padsLightFront > 31)
        mtConfig.values.padsLightFront = PADS_LIGHT_FRONT_DEFAULT;
    if (mtConfig.values.padsLightBackDim > 31)
        mtConfig.values.padsLightBackDim = PADS_LIGHT_BACK_DEFAULT / 2;

    // performance mode i inne
    for (uint8_t i = 0; i < 8; i++)
    {
        // paterny na trakach w performance mode
        if (mtConfig.values.perfTracksPatterns[i] < 1 ||
            mtConfig.values.perfTracksPatterns[i] > 255)
        {
            mtConfig.values.perfTracksPatterns[i] = 1;
        }
    }

    for (uint8_t i = 0; i < 12; i++)
    {
        if (mtConfig.values.perfFxPlaces[i] > performance.getFxCount() - 1)
        {
            mtConfig.values.perfFxPlaces[i] = (i + 1 < performance.getFxCount()) ? i + 1 : 0;
        }

        if (mtConfig.values.perfSelectedValues[i] > 3)
            mtConfig.values.perfSelectedValues[i] = 0;

        if (mtConfig.values.perfFxValues[i][0] != 0)
            mtConfig.values.perfFxValues[i][0] = 0;
        if (mtConfig.values.perfFxValues[i][1] > 255 || mtConfig.values.perfFxValues[i][1] < -255)
            mtConfig.values.perfFxValues[i][1] = 0;
        if (mtConfig.values.perfFxValues[i][2] > 255 || mtConfig.values.perfFxValues[i][2] < -255)
            mtConfig.values.perfFxValues[i][2] = 0;
        if (mtConfig.values.perfFxValues[i][3] > 255 || mtConfig.values.perfFxValues[i][3] < -255)
            mtConfig.values.perfFxValues[i][3] = 0;
    }

    // general ----------------------------------------
    if (mtConfig.general.dispBrightness > 2)
    {
        mtConfig.general.dispBrightness = 2;
    }

    if (mtConfig.general.padsBrightness > 2)
    {
        mtConfig.general.padsBrightness = 2;
    }

    if (mtConfig.general.radioRegion > 3)
    {
        mtConfig.general.radioRegion = 0;
    }

    if (mtConfig.general.mtpState > 0)
    {
        mtConfig.general.mtpState = 0;
    }

    if (mtConfig.general.recOptions > recOptions_max)
        mtConfig.general.recOptions = 0;
    if (mtConfig.general.recThreshold > recThreshold_max)
        mtConfig.general.recThreshold = recThreshold_default;
#ifdef PLATFORM_MPC
    if (mtConfig.general.buttonLights > 3)
        mtConfig.general.buttonLights = 3;
    if (mtConfig.general.tapTempoFlash > 2)
        mtConfig.general.tapTempoFlash = 1;
    if (mtConfig.general.padCurve > 2)
        mtConfig.general.padCurve = 1;
    if (mtConfig.general.padTop > 38)
        mtConfig.general.padTop = 18;
    if (mtConfig.general.padVelToVolume > 1)
        mtConfig.general.padVelToVolume = 1;
    if (mtConfig.general.notesSource > 1)
        mtConfig.general.notesSource = 0;
    if (mtConfig.general.tcDefault > 1)
        mtConfig.general.tcDefault = 1;
    if (mtConfig.general.padLights > 2)
        mtConfig.general.padLights = 2;
    if (mtConfig.general.trackMuteMode > 1)
        mtConfig.general.trackMuteMode = 0;
    if (mtConfig.general.trackMuteTiming > 2)
        mtConfig.general.trackMuteTiming = 0;
    if (mtConfig.general.fullLevelDefault > 1)
        mtConfig.general.fullLevelDefault = 0;
    if (mtConfig.general.popupTime > 6)
        mtConfig.general.popupTime = 0;
    for (int i = 0; i < mpdjQuick::kKnobs; i++)
        if (mtConfig.general.quickControl[i] >= mpdjQuick::kCount)
            mtConfig.general.quickControl[i] = mpdjQuick::kDefault[i];
    if (mtConfig.general.patternDefaultView > 3)
        mtConfig.general.patternDefaultView = 0;
    if (mtConfig.general.inputMonitor > 2)
        mtConfig.general.inputMonitor = 0;
    if (mtConfig.general.takeLength > 3)
        mtConfig.general.takeLength = 0;
    if (mtConfig.general.takeTrack > 1)
        mtConfig.general.takeTrack = 0;
    if (mtConfig.general.stepVolumeRelative > 1)
        mtConfig.general.stepVolumeRelative = 1;
    if (mtConfig.general.performancePads > 1)
        mtConfig.general.performancePads = 0;
    if (mtConfig.general.eightViewColumn > 4)
        mtConfig.general.eightViewColumn = 0;
    if (mtConfig.general.screensaver > 1)
        mtConfig.general.screensaver = 1;
    if (mtConfig.general.screensaverTime > 5)
        mtConfig.general.screensaverTime = 2;
    if (mtConfig.general.screensaverKind > 2) // Logo, Starfield, Meters
        mtConfig.general.screensaverKind = 0;
    if (mtConfig.general.screensaverDim > 1)
        mtConfig.general.screensaverDim = 1;
    if (mtConfig.general.brightness > 9)
        mtConfig.general.brightness = 9;
    if (mtConfig.general.captureTo > 1)
        mtConfig.general.captureTo = 0;
    if (mtConfig.general.padColorMode > 2)
        mtConfig.general.padColorMode = 0;
    if (mtConfig.general.columnHeadings > 2)
        mtConfig.general.columnHeadings = 0;
    if (mtConfig.general.padDefaultColor > 17)
        mtConfig.general.padDefaultColor = 17;
#endif
    if (mtConfig.general.performanceSource > 1)
        mtConfig.general.performanceSource = 0;

    if (mtConfig.general.numberingMode >= NumberingMode::kNumberingModeCount)
        mtConfig.general.numberingMode = NumberingMode::kNumberingModeDefault;

    if (mtConfig.general.padPreviewInPatternEdit > padPreviewModePattern)
        mtConfig.general.padPreviewInPatternEdit = padPreviewModePattern;
    if (mtConfig.general.patternArrangement > 2)
        mtConfig.general.patternArrangement = 0;
    if (mtConfig.general.patternInfo > 2)
        mtConfig.general.patternInfo = 0;

    if (mtConfig.general.lineInOutType > 2)
    {
        mtConfig.general.lineInOutType = 0;
    }

    if (mtConfig.general.theme >= ThemeManager::kMaxCustomThemes)
    {
        mtConfig.general.theme = DisplayThemes::kOriginal;
    }
    if (mtConfig.general.font >= ThemeManager::kMaxCustomFonts)
    {
        mtConfig.general.font = 0;
    }

    if (mtConfig.general.previewVolume > PREVIEW_VOLUME_MAX)
    {
        mtConfig.general.previewVolume = PREVIEW_VOLUME_MAX;
    }

    // interface ----------------------------------------
    if (mtConfig.interface.fxPopupDescription > 1)
    {
        mtConfig.interface.fxPopupDescription = 0;
    }

    for (uint8_t i = 0; i < 8; i++)
    {
        if (mtConfig.interface.functionKeysBinding[i] >= kMenuModulesCount)
        {
            mtConfig.interface.functionKeysBinding[i] = 0;
        }
        checkFuncitonKey(i);
    }

    // metornome ----------------------------------------
    if (mtConfig.metronome.state > 1)
        mtConfig.metronome.state = 0;
    if (mtConfig.metronome.preRoll > 2) // MPDJ: Off / 1 bar / 2 bars
        mtConfig.metronome.preRoll = 0;
    if (mtConfig.metronome.timeSignatureNumerator > 11)
        mtConfig.metronome.timeSignatureNumerator = 3;
    if (mtConfig.metronome.timeSignatureDenominator > 11)
        mtConfig.metronome.timeSignatureDenominator = 3;
    if (mtConfig.metronome.volume > 100)
        mtConfig.metronome.volume = 50;

    // debug ----------------------------------------
    if (mtConfig.debug.debugLogState > 0)
    {
        mtConfig.debug.debugLogState = 0;
    }

    // common ----------------------------------------
    if (mtConfig.common.equalSliceNumber < 1)
        mtConfig.common.equalSliceNumber = 8;
    else if (mtConfig.common.equalSliceNumber > 48)
        mtConfig.common.equalSliceNumber = 8;

    if (mtConfig.common.usbAudioMode >= 4)
        mtConfig.common.usbAudioMode = 0;

    // TODO dodac zapis spowrotem do configu jesli np przy sprawdzaniu wazne dane sie nie zgadzały
    // TODO
    // TODO
}

void resetConfig()
{
    // header ----------------------------------------
    strcpy(mtConfig.header.id, "EEPROM");
    mtConfig.header.id[6] = 0;
    mtConfig.header.version = CONFIG_STRUCT_VER;
    mtConfig.header.totalSize = sizeof(mtConfig);

    // firmware ----------------------------------------

    mtConfig.firmware.ver_1 = PRODUCT_VER_1;
    mtConfig.firmware.ver_2 = PRODUCT_VER_2;
    mtConfig.firmware.ver_3 = PRODUCT_VER_3;
    mtConfig.firmware.beta = PRODUCT_BETA;

    mtConfig.firmware.eepromStructVer = CONFIG_STRUCT_VER;

    // interface ----------------------------------------
    mtConfig.audioCodecConfig.headphoneVolume = MASTER_VOLUME_DEFAULT;
    mtConfig.audioCodecConfig.inSelect = inputSelectMic;
    mtConfig.audioCodecConfig.outSelect = outputSelectHeadphones;
    mtConfig.audioCodecConfig.inputGain = INPUT_MIC_GAIN_DEFAULT;
    mtConfig.audioCodecConfig.mutedHeadphone = 0;
    mtConfig.audioCodecConfig.mutedLineOut = 0;
    mtConfig.audioCodecConfig.lineInLeft = LINE_IN_SENS_LEVEL_DEFAULT;
    mtConfig.audioCodecConfig.lineInRight = LINE_IN_SENS_LEVEL_DEFAULT;
    mtConfig.audioCodecConfig.lineOutLeft = LINE_OUT_LEVEL_DEFAULT;
    mtConfig.audioCodecConfig.lineOutRight = LINE_OUT_LEVEL_DEFAULT;
    mtConfig.audioCodecConfig.volume = MASTER_VOLUME_DEFAULT;

    // midi ----------------------------------------
    mtConfig.midi.clkIn = 0;
    mtConfig.midi.clkOut = 0;
    mtConfig.midi.transportIn = 0;
    mtConfig.midi.transportOut = 0;
    mtConfig.midi.notesInMode = 0;
    mtConfig.midi.notesInChannel = 0;
    mtConfig.midi.notesOutMode = 0;
    mtConfig.midi.ccInMode = 0;
    mtConfig.midi.ccInChannel = 0;
    mtConfig.midi.middleC = 2;
    mtConfig.midi.slaveClockComp = kExternalClockCompDefaultVal;

    // values ----------------------------------------
    mtConfig.values.padsLightBack = PADS_LIGHT_BACK_DEFAULT;
    mtConfig.values.padsLightFront = PADS_LIGHT_FRONT_DEFAULT;
    mtConfig.values.padsLightBackDim = PADS_LIGHT_BACK_DEFAULT / 2;

    for (uint32_t i = 0; i < 8; i++)
    {
        mtConfig.values.perfTracksPatterns[i] = 1;
        mtConfig.values.perfTracksState[i] = 0;
    }

    for (uint32_t i = 0; i < 12; i++)
    {
        mtConfig.values.perfSelectedValues[i] = 0;
        mtConfig.values.perfFxPlaces[i] = (i + 1);
        mtConfig.values.perfFxValues[i][0] = 0;
        mtConfig.values.perfFxValues[i][1] = 0;
        mtConfig.values.perfFxValues[i][2] = 0;
        mtConfig.values.perfFxValues[i][3] = 0;
    }

    // general ----------------------------------------
    mtConfig.general.dispBrightness = 2;
    mtConfig.general.padsBrightness = 2;
    mtConfig.general.radioRegion = 0;
    mtConfig.general.mtpState = 0;

    mtConfig.general.recOptions = 0;
    mtConfig.general.performanceSource = 0;
    mtConfig.general.numberingMode = NumberingMode::kNumberingModeDefault;
    mtConfig.general.padPreviewInPatternEdit = padPreviewModePattern;
    mtConfig.general.patternArrangement = 0;
    mtConfig.general.patternInfo = 0;
    mtConfig.general.lineInOutType = 0;
    mtConfig.general.previewVolume = PREVIEW_VOLUME_DEFAULT;
    mtConfig.general.recThreshold = recThreshold_default;
#ifdef PLATFORM_MPC
    mtConfig.general.buttonLights = 3;  // Dynamic (Mike's default, 2026-11-12)
    mtConfig.general.tapTempoFlash = 1; // Dim
    mtConfig.general.padCurve = 1;       // Normal
    mtConfig.general.padTop = 18;        // 100%
    mtConfig.general.padVelToVolume = 1; // On
    mtConfig.general.notesSource = 0;    // last pad
    mtConfig.general.tcDefault = 1;      // TC on
    mtConfig.general.padLights = 2;      // Bright
    mtConfig.general.trackMuteMode = 0;  // Latch
    mtConfig.general.trackMuteTiming = 0; // Now
    mtConfig.general.fullLevelDefault = 0; // Off
    mtConfig.general.popupTime = 0;        // 0.5 s (Mike 2026-11-14)
    for (int i = 0; i < mpdjQuick::kKnobs; i++)
        mtConfig.general.quickControl[i] = mpdjQuick::kDefault[i];
    mtConfig.general.patternDefaultView = 0;
    mtConfig.general.eightViewColumn = 0;
    mtConfig.general.inputMonitor = 0;
    mtConfig.general.takeLength = 0;
    mtConfig.general.takeTrack = 0;
    mtConfig.general.stepVolumeRelative = 1;
    mtConfig.general.performancePads = 0;
    mtConfig.general.screensaver = 1;
    mtConfig.general.screensaverTime = 2;
    mtConfig.general.screensaverKind = 0;
    mtConfig.general.screensaverDim = 1;
    mtConfig.general.brightness = 9;
    mtConfig.general.captureTo = 0;
    mtConfig.general.padColorMode = 0;
    mtConfig.general.padDefaultColor = 17; // Light gray
    mtConfig.general.columnHeadings = 0;
#endif

    // interface ----------------------------------------
    mtConfig.interface.fxPopupDescription = 0;

    mtConfig.interface.functionKeysBinding[0] = 0;
    mtConfig.interface.functionKeysBinding[1] = 1;
    mtConfig.interface.functionKeysBinding[2] = 2;
    mtConfig.interface.functionKeysBinding[3] = 3;
    mtConfig.interface.functionKeysBinding[4] = 4;
    mtConfig.interface.functionKeysBinding[5] = 5;
    mtConfig.interface.functionKeysBinding[6] = 6;
    mtConfig.interface.functionKeysBinding[7] = 7;

    // metronome ----------------------------------------
    mtConfig.metronome.state = 0;
    mtConfig.metronome.preRoll = 0;
    mtConfig.metronome.timeSignatureNumerator = 3;
    mtConfig.metronome.timeSignatureDenominator = 3;
    mtConfig.metronome.volume = 50;

    // debug ----------------------------------------
    mtConfig.debug.debugLogState = 0;

    // common ----------------------------------------
    mtConfig.common.equalSliceNumber = 8;
    mtConfig.common.usbAudioMode = 0;
}

uint16_t sizes[10];

// odczytanie eepromu w starej konwencji i wstawienie do nowej
void recoverConfigFromOldVerison()
{
    configManager->readData(36, ((uint8_t*)&mtConfig.audioCodecConfig) + 2, 13);
    configManager->readData(52, ((uint8_t*)&mtConfig.firmware) + 2, 5);
    configManager->readData(57, ((uint8_t*)&mtConfig.midi) + 2, 18);
    configManager->readData(76, ((uint8_t*)&mtConfig.values) + 2, 151);
    configManager->readData(228, ((uint8_t*)&mtConfig.general) + 2, 10);
    configManager->readData(238, ((uint8_t*)&mtConfig.interface) + 2, 1);
    configManager->readData(239, ((uint8_t*)&mtConfig.metronome) + 2, 5);
    configManager->readData(244, ((uint8_t*)&mtConfig.debug) + 2, 1);
    configManager->readData(245, ((uint8_t*)&mtConfig.common) + 2, 1);

    sizes[0] = sizeof(mtConfig.audioCodecConfig);
    sizes[1] = sizeof(mtConfig.firmware);
    sizes[2] = sizeof(mtConfig.midi);
    sizes[3] = sizeof(mtConfig.values);
    sizes[4] = sizeof(mtConfig.general);
    sizes[5] = sizeof(mtConfig.interface);
    sizes[6] = sizeof(mtConfig.metronome);
    sizes[7] = sizeof(mtConfig.debug);
    sizes[8] = sizeof(mtConfig.common);

    strcpy(mtConfig.header.id, "EEPROM");
    mtConfig.header.id[6] = 0;
    mtConfig.header.version = CONFIG_STRUCT_VER;
    mtConfig.header.totalSize = sizeof(mtConfig);

    // ustaw nowe parametry
    mtConfig.audioCodecConfig.volume = MASTER_VOLUME_DEFAULT;
    mtConfig.general.numberingMode = NumberingMode::kNumberingModeDefault;
    mtConfig.general.padPreviewInPatternEdit = padPreviewModePattern;
    mtConfig.general.previewVolume = PREVIEW_VOLUME_DEFAULT;
}

void firmwareVersionChange()
{
    // Community Edition (CE) resets version numbers to 1.0.0.
    // Legacy pre-1.9 EEPROM migrations are disabled so CE 1.0.x
    // upgrades do not overwrite existing user settings.
}

#ifdef TRACKER_MINI
void firmwareVersionChangeMini()
{
    // Community Edition (CE) resets version numbers to 1.0.0.
}
#endif

void eepromStructureChange()
{
    // Serial.println("Eeprom structure changed!");
    // resetConfig();
}
