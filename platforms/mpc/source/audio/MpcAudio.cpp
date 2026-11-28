#include "mpdjSlices.h"
#include "mpdjTake.h"
#include "mpdjSkipBack.h"
#include "MpcAudio.h"

#include "AlsaPcm.h"
#include "JackClient.h"
#include "Tracker.h"
#include "sideload/EngineHost.h"

#include <atomic>
#include <vector>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// ---------------------------------------------------------------- audio "interrupt" lock
// On the Tracker the audio engine runs in an interrupt, and the core masks that
// interrupt (DISABLE/ENABLE_GLOBAL_INTERRUPTS, AudioNoInterrupts) around shared
// state. Here the audio thread holds this lock for a whole block, so masking =
// taking the lock, and a block is atomic with respect to those sections, as an
// interrupt would be.
//
// The mask on the MCU is an on/off flag (CPSID/CPSIE), not a counter, and the
// core relies on that: a nested section's enable switches interrupts back on,
// and some paths return without their enable (e.g. AudioPlayMemory::
// envelopeNoteOff) because the caller's enable follows. So, on every thread but
// the audio thread, disable = take the lock if this thread doesn't hold it,
// enable = release it if it does. Inside the audio thread both are no-ops: the
// block holds the lock throughout, as nothing could interrupt the audio ISR.
// Priority-inheriting: a main-thread holder runs at the audio thread's
// priority while the audio thread waits.
namespace
{
pthread_mutex_t audioLock;
thread_local bool lockHeld = false;
thread_local bool isAudioThread = false;

// Who took the lock last (return address), so a stuck lock can be traced:
// resolve with llvm-addr2line on the unstripped binary.
std::atomic<void*> lockHolder{ nullptr };

struct LockInit
{
    LockInit()
    {
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT);
        pthread_mutex_init(&audioLock, &a);
        pthread_mutexattr_destroy(&a);
    }
} lockInit;

// The audio thread's lock for one block: waits at most 500 ms, then reports
// the holder once and keeps waiting.
void lockForBlock()
{
    timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += 500000000;
    if (t.tv_nsec >= 1000000000)
    {
        t.tv_nsec -= 1000000000;
        t.tv_sec++;
    }
    if (pthread_mutex_timedlock(&audioLock, &t) != 0)
    {
        fprintf(stderr, "audio: lock held for >500 ms, last taken from %p\n", lockHolder.load());
        pthread_mutex_lock(&audioLock);
    }
}

void unlockForBlock()
{
    pthread_mutex_unlock(&audioLock);
}
} // namespace

__attribute__((noinline)) void disableAudioInterrupt()
{
    if (isAudioThread || lockHeld)
        return;
    pthread_mutex_lock(&audioLock);
    lockHeld = true;
    lockHolder = __builtin_return_address(0);
}

void enableAudioInterrupt()
{
    if (isAudioThread || !lockHeld)
        return;
    lockHeld = false;
    pthread_mutex_unlock(&audioLock);
}

// ---------------------------------------------------------------- mute / volume
namespace
{
std::atomic<bool> keyMuted{ false };
std::atomic<bool> headphoneMuted{ false };
std::atomic<float> volumeGain{ 1.0f };
} // namespace

void muteAudioOutByKey() { keyMuted = true; }
void unmuteAudioOutByKey() { keyMuted = false; }
uint8_t isAudioOutMuted() { return keyMuted; }

void MpcAudio::setVolume(float v)
{
    // SGTL5000 headphone volume: 0.01..1 -> -51.5..+12 dB in 0.5 dB steps,
    // 0 = mute; the Tracker's default (81) lands on 0 dB. Digital gain can't go
    // above 0 dB without clipping, so cap there: the MPC's own volume knob
    // does the rest.
    if (v <= 0.0f)
    {
        volumeGain = 0.0f;
        return;
    }
    if (v > 1.0f)
        v = 1.0f;
    float t = (v - 0.01f) / 0.99f;
    if (t < 0.0f)
        t = 0.0f;
    float db = roundf((-51.5f + t * 63.5f) * 2.0f) / 2.0f;
    float g = powf(10.0f, db / 20.0f);
    volumeGain = g > 1.0f ? 1.0f : g;
}

void MpcAudio::setHeadphoneMuted(bool muted)
{
    headphoneMuted = muted;
}

// ---------------------------------------------------------------- audio thread
namespace
{
constexpr unsigned kRate = 44100;
constexpr unsigned kBlock = 128; // AUDIO_BLOCK_SAMPLES

Tracker* tracker = nullptr;
pthread_t thread;
bool threadStarted = false;
std::atomic<bool> running{ false };

AlsaPcm out, in;
FILE* wav = nullptr;
uint32_t wavBytes = 0;
bool stats = false;

int16_t blockL[kBlock], blockR[kBlock];
int16_t inBuf[kBlock * 2];
int16_t outBuf[kBlock * 2];
float currentGain = 1.0f;
int peakEngine = 0; // largest engine sample since the last stats line (before gain)

int envInt(const char* name, int def)
{
    const char* v = getenv(name);
    return v && *v ? atoi(v) : def;
}

uint64_t nowUs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000;
}

// Card whose /proc/asound id is "ACVA" (the One+ internal codec), else 1.
int findCodecCard()
{
    for (int c = 0; c < 8; c++)
    {
        char path[64], id[32] = "";
        snprintf(path, sizeof path, "/proc/asound/card%d/id", c);
        if (FILE* f = fopen(path, "r"))
        {
            if (fgets(id, sizeof id, f))
                id[strcspn(id, "\n")] = 0;
            fclose(f);
            if (!strcmp(id, "ACVA"))
                return c;
        }
    }
    return 1;
}

void wavHeader(FILE* f, uint32_t dataBytes)
{
    auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f);
    u32(36 + dataBytes);
    fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(1);
    u16(2);
    u32(kRate);
    u32(kRate * 4);
    u16(4);
    u16(16);
    fwrite("data", 1, 4, f);
    u32(dataBytes);
}

// One 128-frame block: input -> engine (sequencer tick, voices, mix) -> outBuf.
// auxL/auxR: JACK aux inputs (sideloads routed into MPDJ), mixed like the engine ring.
void renderBlock(bool haveInput, const float* auxL = nullptr, const float* auxR = nullptr)
{
    uint32_t inputFrame = mpdjSkipBackWritten(); // where this block's input lands in the ring
    if (haveInput)
        mpdjSkipBackPush(inBuf, kBlock); // skip-back sampling keeps the last minute (2026-11-16)
    lockForBlock();
    tracker->updateInputAudioBuffers(haveInput ? inBuf : nullptr, nullptr, kBlock);
    tracker->updateAudioBuffers(blockL, blockR, kBlock);
    mpdjTakeAudioBlock(inputFrame); // takes: the ring position of each pattern start (MVP item 3)
    unlockForBlock();
    EngineHost::mixBlock(blockL, blockR, kBlock); // engine sideload, if any (S3)
    if (auxL && auxR)
        for (unsigned i = 0; i < kBlock; i++)
        {
            int l = blockL[i] + (int)lrintf(auxL[i] * 32767.0f);
            int r = blockR[i] + (int)lrintf(auxR[i] * 32767.0f);
            blockL[i] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
            blockR[i] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }

    // Gain ramps across the block so volume changes and mutes don't click.
    float target = (keyMuted || headphoneMuted) ? 0.0f : volumeGain.load();
    float g = currentGain, step = (target - g) / kBlock;
    int blockPeak = 0;
    for (unsigned i = 0; i < kBlock; i++)
    {
        int a = abs(blockL[i]), b = abs(blockR[i]);
        if (a > peakEngine)
            peakEngine = a;
        if (b > peakEngine)
            peakEngine = b;
        if (a > blockPeak)
            blockPeak = a;
        if (b > blockPeak)
            blockPeak = b;
        g += step;
        if (g == 1.0f)
        {
            outBuf[2 * i] = blockL[i];
            outBuf[2 * i + 1] = blockR[i];
        }
        else
        {
            outBuf[2 * i] = (int16_t)lrintf(blockL[i] * g);
            outBuf[2 * i + 1] = (int16_t)lrintf(blockR[i] * g);
        }
    }
    currentGain = target;
    MpcAudio::outputLevel.store(blockPeak * target / 32768.0f, std::memory_order_relaxed);
    unsigned w = MpcAudio::scopeWrite.load(std::memory_order_relaxed);
    for (unsigned i = 0; i < kBlock; i++)
        MpcAudio::scope[(w + i) % MpcAudio::kScopeFrames] = (int16_t)((blockL[i] + blockR[i]) / 2);
    MpcAudio::scopeWrite.store(w + kBlock, std::memory_order_release);
}

std::vector<int16_t> testIn; // MPDJ_AUDIO_IN_WAV
size_t testInPos = 0;

void loadTestInput()
{
    const char* p = getenv("MPDJ_AUDIO_IN_WAV");
    if (!p || !*p)
        return;
    FILE* f = fopen(p, "rb");
    if (!f)
        return;
    fseek(f, 44, SEEK_SET); // a plain 44-byte header
    int16_t buf[4096];
    size_t n;
    while ((n = fread(buf, 2, 4096, f)) > 0)
        testIn.insert(testIn.end(), buf, buf + n);
    fclose(f);
    if (testIn.size() & 1)
        testIn.pop_back();
    printf("audio: test input %s, %zu frames\n", p, testIn.size() / 2);
}

void* audioThread(void*)
{
    isAudioThread = true;
    uint64_t blocks = 0, xruns = 0, renderSum = 0, renderMax = 0, statBlocks = 0;
    uint64_t lastReport = nowUs();
    timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    const long blockNs = (long)(1e9 * kBlock / kRate);

    static const int16_t silence[kBlock * 2] = {};
    if (out.isOpen())
    {
        // Fill the buffer before the first render: the first write starts the
        // device. With capture, leave one period free, since the capture read
        // paces the loop.
        unsigned fill = out.bufferFrames - (in.isOpen() ? kBlock : 0);
        for (unsigned f = 0; f + kBlock <= fill; f += kBlock)
            out.write(silence, kBlock);
        mpdjOutputLatencyFrames = out.bufferFrames; // 5g-3: live slicing lands where it was heard
        if (in.isOpen())
            in.start();
    }

    while (running)
    {
        if (in.isOpen())
        {
            int r = in.read(inBuf, kBlock);
            if (r < 0)
            {
                xruns++;
                memset(inBuf, 0, sizeof inBuf);
                in.prepare();
                in.start();
            }
        }

        // MPDJ_AUDIO_IN_WAV (tests): a 16-bit stereo 44.1 kHz WAV as the input, looped
        bool haveIn = in.isOpen();
        if (!haveIn && testIn.size() > 1)
        {
            for (unsigned i = 0; i < kBlock * 2; i++)
            {
                inBuf[i] = testIn[testInPos];
                testInPos = (testInPos + 1) % testIn.size();
            }
            haveIn = true;
        }
        uint64_t t0 = nowUs();
        renderBlock(haveIn);
        uint64_t dt = nowUs() - t0;
        renderSum += dt;
        if (dt > renderMax)
            renderMax = dt;
        blocks++;
        statBlocks++;

        if (out.isOpen())
        {
            int w = out.write(outBuf, kBlock);
            if (w == -EPIPE)
            {
                xruns++;
                out.prepare();
                for (unsigned f = 0; f + kBlock <= out.bufferFrames - kBlock; f += kBlock)
                    out.write(silence, kBlock);
                out.write(outBuf, kBlock);
            }
            else if (w < 0)
            {
                fprintf(stderr, "audio: write failed: %s\n", strerror(-w));
                break;
            }
        }
        else
        {
            if (wav)
            {
                fwrite(outBuf, sizeof outBuf, 1, wav);
                wavBytes += sizeof outBuf;
            }
            // No device clock: pace the blocks in real time.
            next.tv_nsec += blockNs;
            if (next.tv_nsec >= 1000000000)
            {
                next.tv_nsec -= 1000000000;
                next.tv_sec++;
            }
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, nullptr);
        }

        uint64_t now = nowUs();
        if (now - lastReport >= 5000000)
        {
            if (stats || xruns)
                printf("audio: %llu blocks, render avg %llu us max %llu us (budget %u us), "
                       "xruns %llu, peak %.1f dBFS, gain %.1f dB\n",
                       (unsigned long long)statBlocks,
                       (unsigned long long)(statBlocks ? renderSum / statBlocks : 0),
                       (unsigned long long)renderMax, kBlock * 1000000u / kRate,
                       (unsigned long long)xruns,
                       peakEngine ? 20.0 * log10(peakEngine / 32768.0) : -99.0,
                       currentGain > 0 ? 20.0 * log10(currentGain) : -99.0);
            peakEngine = 0;

            renderSum = renderMax = statBlocks = 0;
            xruns = 0;
            lastReport = now;
        }
    }
    return nullptr;
}
} // namespace

// ---------------------------------------------------------------- JACK (MPDJ_AUDIO=jack, S3 option A)
namespace
{
bool useJack = false;
bool jackInput = true;
std::atomic<uint32_t> jBlocks{ 0 }, jRenderMax{ 0 }, jPeak{ 0 };
std::atomic<uint64_t> jRenderSum{ 0 };
uint64_t jLastReport = 0;
bool jGoneReported = false;

// JACK's process callback: the audio thread is JACK's now. Renders in 128-frame
// blocks (the engine's block size), so JACK's period must be a multiple of 128.
void jackProcess(const float* inL, const float* inR, const float* auxL, const float* auxR, float* outL,
                 float* outR, unsigned frames, void*)
{
    isAudioThread = true;
    if (frames % kBlock)
    {
        memset(outL, 0, frames * sizeof(float));
        memset(outR, 0, frames * sizeof(float));
        return;
    }
    for (unsigned o = 0; o < frames; o += kBlock)
    {
        if (jackInput)
            for (unsigned i = 0; i < kBlock; i++)
            {
                auto q = [](float v) { return (int16_t)lrintf((v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v) * 32767.0f); };
                inBuf[2 * i] = q(inL[o + i]);
                inBuf[2 * i + 1] = q(inR[o + i]);
            }
        uint64_t t0 = nowUs();
        renderBlock(jackInput, auxL + o, auxR + o);
        uint32_t dt = (uint32_t)(nowUs() - t0);
        jRenderSum.fetch_add(dt, std::memory_order_relaxed);
        if (dt > jRenderMax.load(std::memory_order_relaxed))
            jRenderMax.store(dt, std::memory_order_relaxed);
        jBlocks.fetch_add(1, std::memory_order_relaxed);
        if ((uint32_t)peakEngine > jPeak.load(std::memory_order_relaxed))
            jPeak.store((uint32_t)peakEngine, std::memory_order_relaxed);
        peakEngine = 0;
        for (unsigned i = 0; i < kBlock; i++)
        {
            outL[o + i] = outBuf[2 * i] / 32768.0f;
            outR[o + i] = outBuf[2 * i + 1] / 32768.0f;
        }
    }
}

bool startJack()
{
    jackInput = envInt("MPDJ_AUDIO_IN", 1) != 0;
    if (!JackClient::open("mpdj", jackProcess, nullptr))
        return false;
    unsigned rate = JackClient::sampleRate(), period = JackClient::bufferSize();
    if (rate != kRate || period % kBlock)
    {
        printf("audio: jackd runs at %u Hz, period %u; MPDJ needs %u Hz and a multiple of %u frames\n", rate,
               period, kRate, kBlock);
        JackClient::close();
        return false;
    }
    if (!JackClient::activate(jackInput))
    {
        JackClient::close();
        return false;
    }
    printf("audio: JACK client \"mpdj\", %u Hz, period %u frames; ports out_1/2 -> system:playback, "
           "%saux_1/2 for sideloads (jack_connect <port> mpdj:aux_1)\n",
           rate, period, jackInput ? "in_1/2 <- system:capture, " : "");
    printf("audio: JACK reports capture %u + playback %u frames on the system ports\n",
           JackClient::systemLatency(true), JackClient::systemLatency(false));
    return true;
}
} // namespace

void MpcAudio::poll()
{
    if (!useJack)
        return;
    if (JackClient::serverGone())
    {
        if (!jGoneReported)
            printf("audio: jackd went away; no sound or sequencer clock until MPDJ restarts\n");
        jGoneReported = true;
        return;
    }
    uint64_t now = nowUs();
    if (!jLastReport)
        jLastReport = now;
    if (now - jLastReport < 5000000)
        return;
    jLastReport = now;
    uint32_t blocks = jBlocks.exchange(0), mx = jRenderMax.exchange(0), pk = jPeak.exchange(0);
    uint64_t sum = jRenderSum.exchange(0);
    unsigned xr = JackClient::takeXruns();
    if (!stats && !xr)
        return;
    printf("audio: jack %u blocks, render avg %llu us max %u us (budget %u us), xruns %u, "
           "DSP load %.1f%%, peak %.1f dBFS\n",
           blocks, (unsigned long long)(blocks ? sum / blocks : 0), mx, kBlock * 1000000u / kRate, xr,
           JackClient::cpuLoad(), pk ? 20.0 * log10(pk / 32768.0) : -99.0);
}

int MpcAudio::codecCard()
{
    return findCodecCard();
}

namespace
{
bool useDevice = false;

// Opens the codec (playback, then capture unless MPDJ_AUDIO_IN=0). retryMs > 0:
// keep trying while the device is busy (a sideload that just exited may still
// be closing it). Returns false if playback didn't open.
bool openDevice(int retryMs)
{
    int card = envInt("MPDJ_AUDIO_CARD", -1);
    if (card < 0)
        card = findCodecCard();
    int device = envInt("MPDJ_AUDIO_DEVICE", 0);
    int periods = envInt("MPDJ_AUDIO_PERIODS", 3);
    if (periods < 2)
        periods = 2;
    char err[200];
    bool ok = false;
    for (int waited = 0;; waited += 100)
    {
        ok = out.open(card, device, false, kRate, 2, kBlock, periods, err, sizeof err);
        if (ok || waited >= retryMs)
            break;
        usleep(100000);
    }
    if (ok)
        printf("audio: hw:%d,%d %u Hz, %u x %u frames (%.1f ms)\n", card, device, out.rate,
               out.bufferFrames / out.periodFrames, out.periodFrames,
               out.bufferFrames * 1000.0 / out.rate);
    else
        printf("audio: %s; running without sound\n", err);

    if (out.isOpen() && envInt("MPDJ_AUDIO_IN", 1))
    {
        if (in.open(card, device, true, kRate, 2, kBlock, periods + 1, err, sizeof err))
            printf("audio: input hw:%d,%d on\n", card, device);
        else
            printf("audio: input: %s\n", err);
    }
    return ok;
}

void startThread();
} // namespace

void MpcAudio::start(Tracker* t)
{
    tracker = t;
    stats = envInt("MPDJ_AUDIO_STATS", 0) != 0;

    const char* mode = getenv("MPDJ_AUDIO");
    const char* wavPath = getenv("MPDJ_AUDIO_WAV");
    if (wavPath && *wavPath)
    {
        wav = fopen(wavPath, "wb");
        if (wav)
            wavHeader(wav, 0);
        printf("audio: writing %s (no device)\n", wavPath);
    }
    else if (mode && !strcmp(mode, "jack"))
    {
        if (startJack())
        {
            useJack = true;
            return;
        }
        printf("audio: JACK failed; running on a timer with no sound\n");
    }
    else if (mode && !strcmp(mode, "none"))
    {
        printf("audio: none (timer clock)\n");
    }
    else
    {
        useDevice = true;
        openDevice(0);
    }
    loadTestInput();
    startThread();
}

namespace
{
void startThread()
{
    running = true;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    sched_param sp = {};
    sp.sched_priority = envInt("MPDJ_AUDIO_PRIO", 70);
    pthread_attr_setschedparam(&attr, &sp);
    int e = pthread_create(&thread, &attr, audioThread, nullptr);
    pthread_attr_destroy(&attr);
    if (e != 0)
    {
        // Not root, or QEMU without real-time scheduling: run at normal priority.
        printf("audio: SCHED_FIFO unavailable (%s), normal priority\n", strerror(e));
        e = pthread_create(&thread, nullptr, audioThread, nullptr);
    }
    threadStarted = e == 0;
    if (!threadStarted)
        printf("audio: thread failed: %s\n", strerror(e));
}
} // namespace

// Sideloads: let go of the codec (the WAV file, if any, stays open) and take it back.
void MpcAudio::suspend()
{
    if (useJack)
    {
        JackClient::deactivate();
        printf("audio: suspended, JACK client deactivated\n");
        return;
    }
    if (!threadStarted)
        return;
    running = false;
    pthread_join(thread, nullptr);
    threadStarted = false;
    out.drop();
    out.close();
    in.drop();
    in.close();
    currentGain = 0.0f; // ramp up from silence on resume
    printf("audio: suspended, codec released\n");
}

void MpcAudio::resume()
{
    if (useJack)
    {
        JackClient::activate(jackInput);
        return;
    }
    if (threadStarted)
        return;
    if (useDevice)
        openDevice(3000);
    startThread();
}

void MpcAudio::stop()
{
    if (useJack)
    {
        JackClient::close();
        useJack = false;
        return;
    }
    if (!threadStarted)
        return;
    running = false;
    pthread_join(thread, nullptr);
    threadStarted = false;
    out.drop();
    out.close();
    in.drop();
    in.close();
    if (wav)
    {
        fseek(wav, 0, SEEK_SET);
        wavHeader(wav, wavBytes);
        fclose(wav);
        wav = nullptr;
    }
}

std::atomic<float> MpcAudio::outputLevel{ 0.0f };
int16_t MpcAudio::scope[MpcAudio::kScopeFrames];
std::atomic<unsigned> MpcAudio::scopeWrite{ 0 };
