// Entry point for the MPC One+ build of Polyend Tracker CE.
#include "PlatformImpl.h"
#include "Tracker.h"
#include "mpdjPrograms.h"
#include "mpdjSlices.h"
#include "mpdjBatchTest.h"
#include "mpdjFeatures.h"
#include "Recovery.h"
#include "input/SystemMenu.h"
#include "fileManager.h"
#include "audio/AudioProbe.h"
#include "audio/MpcAudio.h"
#include "input/LedProbe.h"
#include "usb/UsbTest.h"
#include "sideload/EngineHost.h"
#include "sideload/Sideload.h"

#include <signal.h>
#include <sys/prctl.h>
#include <ucontext.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

PlatformImpl platform;
volatile bool g_running = true;
static Tracker* trackerInstance = nullptr;

// CMSIS arm_sin_q15 replacement: input 0..32767 maps to 0..2*pi.
int16_t sin_q15(int16_t value)
{
    float x = (float)(uint16_t)value / 32768.0f * 6.283185307f;
    float s = __builtin_sinf(x) * 32767.0f;
    return (int16_t)s;
}

// ---------------------------------------------------------------- main
static void onSignal(int) { g_running = false; }

// On the MPC a crash looks like a freeze or a silent exit. Print where it
// happened, then die as before. Resolve the addresses on the unstripped build:
//   addr2line -f -C -i -e platforms/mpc/build/tracker <pc> <lr> <stack words...>
// (if "image start" differs from the build's __executable_start, subtract the difference)
extern "C" char __executable_start, etext;
static void onCrash(int sig, siginfo_t* si, void* ctx)
{
    ucontext_t* uc = (ucontext_t*)ctx;
    char thread[17] = {};
    prctl(PR_GET_NAME, thread, 0, 0, 0);
    uintptr_t lo = (uintptr_t)&__executable_start, hi = (uintptr_t)&etext;
    fprintf(stderr,
            "\nMPDJ CRASH: signal %d (%s) in thread \"%s\", fault address %p\n"
            "  pc %#lx  lr %#lx  sp %#lx  image start %#lx (onCrash %p)\n  stack words in code:",
            sig,
            strsignal(sig),
            thread,
            si->si_addr,
            (unsigned long)uc->uc_mcontext.arm_pc,
            (unsigned long)uc->uc_mcontext.arm_lr,
            (unsigned long)uc->uc_mcontext.arm_sp,
            (unsigned long)lo,
            (void*)&onCrash);
    uintptr_t* sp = (uintptr_t*)uc->uc_mcontext.arm_sp;
    int shown = 0;
    for (int i = 0; i < 512 && shown < 24; i++)
    {
        uintptr_t v = sp[i];
        if (v >= lo && v < hi)
        {
            fprintf(stderr, " %#lx", (unsigned long)v);
            shown++;
        }
    }
    fprintf(stderr, "\n");
    fflush(stderr);
    signal(sig, SIG_DFL);
    raise(sig);
}

static void installCrashReport()
{
    struct sigaction sa = {};
    sa.sa_sigaction = onCrash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int sig : { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT })
        sigaction(sig, &sa, nullptr);
}

int main(int argc, char** argv)
{
    (void)argc;
    {
        // the System menu's Restart runs this file again (2026-11-16)
        char exe[256];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
        exe[n > 0 ? n : 0] = 0;
        SystemMenu::setExecutable(n > 0 ? exe : argv[0], argv);
    }
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
    installCrashReport();

    printf("Tracker CE for MPC One+ starting\n");
    setvbuf(stdout, nullptr, _IOLBF, 0); // line-buffered logs over ssh

    // Stand-alone checks: run and exit instead of the tracker.
    auto envOn = [](const char* n) { const char* v = getenv(n); return v && *v && *v != '0'; };
    if (envOn("MPDJ_LED_PROBE"))
        return runLedProbe();
    if (envOn("MPDJ_USB_TEST"))
        return runUsbTest(); // milestone 10b, step 1
    if (envOn("MPDJ_AUDIO_CONTROLS"))
        return AudioProbe::listControls();
    if (envOn("MPDJ_LATENCY_TEST"))
        return AudioProbe::latencyTest();
    mpdjFeaturesReport(); // MPDJ_OFF
    if (int rc = batchSelfTest(); rc >= 0)
        return rc; // MPDJ_BATCH_TEST: all of the ones below and more
    if (int rc = programsSelfTest(); rc >= 0)
        return rc;
    if (int rc = padsSelfTest(); rc >= 0)
        return rc;
    if (int rc = slicesSelfTest(); rc >= 0)
        return rc;

    Recovery::atLaunch(); // File > Restore, or the launch snapshot (2026-11-16)
    trackerInstance = Tracker::getInstance();
    platform.init();
    if (auto startDisplay = trackerInstance->getStartDisplayFunc())
        startDisplay(&platform); // same point in boot as the Tracker+ hardware init
    trackerInstance->init(&platform);
    printf("Tracker initialized, version %s\n", Tracker::getVersion());
    EngineHost::start();
    MpcAudio::start(trackerInstance); // audio callback also clocks the sequencer
    Sideload::init();

    uint32_t frames = 0, lastReport = platform.getTimer()->millis();
    while (g_running)
    {
        platform.update();
        Sideload::poll();
        EngineHost::poll();
        MpcAudio::poll();
        trackerInstance->update();
        frames++;

        uint32_t now = platform.getTimer()->millis();
        if (now - lastReport >= 5000)
        {
            printf("main loop: %u updates/s\n", frames / 5);
            frames = 0;
            lastReport = now;
        }
        usleep(500);
    }
    MpcAudio::stop();
    EngineHost::stop();
    // the newest changes into the workspace before quitting (it's otherwise saved now and then)
    if (newFileManager.flushWorkspaceSave())
        printf("workspace saved\n");
    platform.input.close(); // controller LEDs off
    // MVP item 9: the panel keeps its last frame after MPDJ quits; say what happened
    switch (SystemMenu::requested())
    {
    case SystemMenu::Exit::Restart: platform.display.showFinalMessage("Restarting MPDJ", nullptr); break;
    case SystemMenu::Exit::SwitchToMpc:
        platform.display.showFinalMessage("Starting the MPC app", "One moment");
        break;
    case SystemMenu::Exit::PowerOff: platform.display.showFinalMessage("Powering off", nullptr); break;
    default:
        platform.display.showFinalMessage("MPDJ stopped",
                                          "To restart: power off and on, or ssh mpc reboot");
        break;
    }
    Recovery::atCleanExit();
    printf("Bye.\n");
    if (SystemMenu::requested() != SystemMenu::Exit::None)
        return SystemMenu::finish(); // Restart / Switch to the MPC app / Power off
    return 0;
}
