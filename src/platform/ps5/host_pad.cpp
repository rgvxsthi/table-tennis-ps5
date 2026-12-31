/**
 * host_pad.cpp — light bar, vibration and speaker of the controllers of the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. One thread compares what a controller has with what it should have and calls the console when
 * they differ. One more for each controller plays the fine vibration and the speaker, which are outputs for sound, and those
 * wait. A call that fails is written to the log once. The feature then stays off for this controller until it comes back from
 * the console's menu or a loss of the connection, or the player switches the setting off and on.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "host_pad.h"

#include <pthread.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>

#include "platform/host_input.h"
#include "platform/host_settings.h"
#include "sce.h"

namespace {

enum Feature { kLightBar, kMotors, kActuators, kSpeaker, kFeatureCount };
constexpr const char* kFeatureNames[kFeatureCount] = {"light bar", "vibration", "fine vibration", "speaker"};

constexpr int     kFineVibration = 2;   // of HOST_SETTING_VIBRATION
constexpr uint32_t kIsPlaying = 1u << 24, kHasRallyLight = 1u << 25;      // of Pad::m_game

struct Motors {
    uint8_t m_low, m_high;
};

struct Input {
    bool m_isConnected, m_isUsed;
};

struct Pad {
    // Under s_mutex.
    int32_t  m_user = -1;
    int32_t  m_handle = -1;
    uint32_t m_number = 0;              // another one for each controller that was here
    bool     m_wasUsed = false;
    bool     m_isOff[kFeatureCount] = {};
    padLogic::ColorSender m_color;
    padLogic::LightBar m_light;
    padLogic::Color m_lastBase = {};    // for the log
    uint64_t m_lightTime = 0;
    uint32_t m_sentMotors = 0;          // like m_motors
    bool     m_isFine = false;          // the controller is in the mode for the actuators

    // Written by the game, and the last one by the mixer.
    std::atomic<uint32_t> m_input{0};   // see GetInput
    std::atomic<uint32_t> m_game{0};    // the colour, and flags like kIsPlaying
    std::atomic<uint32_t> m_motors{0};  // the low 16 bits; above them the number of the change, because the game repeats itself
    std::atomic<float>    m_heartPeriod{0.0f};
    std::atomic<float>    m_hitSpeed{0.0f};     // of a hit that was not played yet
    std::atomic<bool>     m_hasTick{false}, m_hasFlash{false}, m_hasHeartStart{false};
    std::atomic<padLogic::MenuMove> m_menuMove{padLogic::kNoMove};      // likewise
    padLogic::SoundRing   m_sound;
};

std::mutex        s_mutex;              // the thread of the game takes it only when a controller comes or goes
Pad               s_pads[kHostPadCount];
std::atomic<bool> s_isEnding{false};

uint64_t GetMilliseconds() {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

Input GetInput(const Pad& pad) {
    const uint32_t word = pad.m_input.load(std::memory_order_relaxed);
    return {(word & 1) != 0, (word & 2) != 0};
}

bool IsWanted(hostSetting setting) {
    return hostSettings_Get(setting) != 0;
}

/** Writes the result of a call into the log when it is another one than the last time. */
int32_t Report(const char* call, std::atomic<int32_t>& lastResult, int32_t result) {
    if (lastResult.exchange(result) != result) {
        std::fprintf(stderr, "[pad] %s: %x\n", call, static_cast<unsigned>(result));
    }
    return result;
}
constexpr int32_t kNeverCalled = 0x7FFFFFFF;
#define TT_REPORT(name, call) [&] { static std::atomic<int32_t> s_last{kNeverCalled}; return Report(name, s_last, call); }()

/** Under s_mutex. False: the feature is off now. */
bool Check(Pad& pad, Feature feature, const char* call, int32_t result) {
    static bool s_wasReported[kFeatureCount] = {};
    if (result >= 0) {
        return true;
    }
    pad.m_isOff[feature] = true;
    if (!s_wasReported[feature]) {
        s_wasReported[feature] = true;
        std::fprintf(stderr, "[pad] no %s: %s returns %x\n", kFeatureNames[feature], call, static_cast<unsigned>(result));
    }
    return false;
}

// ── the calls ───────────────────────────────────────────────────────────────

int32_t SendColor(int32_t handle, const padLogic::Color& color) {
    if (color == padLogic::Color{}) {
        return TT_REPORT("scePadResetLightBar", scePadResetLightBar(handle));
    }
    const ScePadColor value = {color.m_red, color.m_green, color.m_blue, 0};
    return TT_REPORT("scePadSetLightBar", scePadSetLightBar(handle, &value));
}

int32_t SendMotors(int32_t handle, Motors motors) {
    const ScePadVibration vibration = {motors.m_low, motors.m_high};
    return TT_REPORT("scePadSetVibration", scePadSetVibration(handle, &vibration));
}

int32_t SendMode(int32_t handle, int32_t mode) {
    const int32_t result = scePadSetVibrationMode(handle, mode);
    std::fprintf(stderr, "[pad] scePadSetVibrationMode %d: %x\n", mode, static_cast<unsigned>(result));
    return result;
}

/** Under s_mutex, before the controller is given up. Nobody can do anything about an error any more. */
void MakeNeutral(Pad& pad) {
    if (pad.m_handle < 0) {
        return;
    }
    if (!(pad.m_color.Get() == padLogic::Color{})) {
        SendColor(pad.m_handle, {});
    }
    if (pad.m_isFine) {
        SendMode(pad.m_handle, kScePadVibrationMotors);
    }
    if ((pad.m_sentMotors & 0xFFFF) != 0) {
        SendMotors(pad.m_handle, {});
    }
    pad.m_color = {};
    pad.m_isFine = false;
    pad.m_sentMotors = 0;
}

// ── what a controller has ───────────────────────────────────────────────────

/** base: {} for no light. */
void UpdateColor(Pad& pad, const padLogic::Color& base, uint64_t now) {
    const int index = static_cast<int>(&pad - s_pads);
    if (!(base == pad.m_lastBase)) {
        pad.m_lastBase = base;
        std::fprintf(stderr, "[pad] controller %d: the light goes to %d %d %d\n", index, base.m_red, base.m_green, base.m_blue);
    }
    padLogic::Color wanted = {};
    const bool hasFlash = pad.m_hasFlash.exchange(false, std::memory_order_relaxed);
    if (base == padLogic::Color{}) {
        pad.m_light.Stop();
    } else {
        if (hasFlash) {
            pad.m_light.Flash();
            std::fprintf(stderr, "[pad] controller %d: the light flashes\n", index);
        }
        wanted = pad.m_light.Update(base, static_cast<float>(now - pad.m_lightTime) / 1000.0f);
    }
    pad.m_lightTime = now;
    if (pad.m_color.IsDue(wanted, now)) {
        const bool isSent = Check(pad, kLightBar, "scePadSetLightBar", SendColor(pad.m_handle, wanted));
        pad.m_color.SetSent(isSent ? wanted : padLogic::Color{}, now);
    }
}

void UpdateMotors(Pad& pad, bool isOn) {
    const uint32_t word = pad.m_motors.load(std::memory_order_relaxed);
    const uint32_t wanted = isOn && !pad.m_isOff[kMotors] ? word : word & 0xFFFF0000u;
    const bool isRunning = (wanted & 0xFFFF) != 0;
    if (pad.m_sentMotors == wanted || (!isRunning && (pad.m_sentMotors & 0xFFFF) == 0)) {
        return;
    }
    pad.m_sentMotors = wanted;
    Check(pad, kMotors, "scePadSetVibration",
          SendMotors(pad.m_handle, {static_cast<uint8_t>(wanted), static_cast<uint8_t>(wanted >> 8)}));
}

/** Under s_mutex. */
void Update(Pad& pad, uint64_t now) {
    const Input input = GetInput(pad);
    if (!input.m_isConnected) {
        MakeNeutral(pad);
        pad.m_wasUsed = false;
        return;
    }
    if (input.m_isUsed && !pad.m_wasUsed) {
        std::fill_n(pad.m_isOff, static_cast<int>(kFeatureCount), false);
    }
    pad.m_wasUsed = input.m_isUsed;

    static constexpr struct { Feature m_feature; hostSetting m_setting; } kSettings[] = {
        {kLightBar, HOST_SETTING_LIGHT_BAR}, {kMotors, HOST_SETTING_VIBRATION}, {kSpeaker, HOST_SETTING_PAD_SPEAKER},
    };
    for (const auto& entry : kSettings) {
        if (!IsWanted(entry.m_setting)) {
            pad.m_isOff[entry.m_feature] = false;
        }
    }
    const int vibration = hostSettings_Get(HOST_SETTING_VIBRATION);
    if (vibration != kFineVibration) {
        pad.m_isOff[kActuators] = false;
    }

    const uint32_t game = pad.m_game.load(std::memory_order_relaxed);
    padLogic::Color color = {static_cast<uint8_t>(game), static_cast<uint8_t>(game >> 8), static_cast<uint8_t>(game >> 16)};
    if ((game & kHasRallyLight) != 0) {
        color = padLogic::tuning::kRallyColor;
    }
    const bool hasColor = input.m_isUsed && IsWanted(HOST_SETTING_LIGHT_BAR) && !pad.m_isOff[kLightBar];
    UpdateColor(pad, hasColor ? color : padLogic::Color{}, now);

    UpdateMotors(pad, input.m_isUsed && vibration != 0 && !pad.m_isFine);
}

void* RunUpdates(void*) {
    constexpr uint32_t kMicroseconds = 8000;
    while (!s_isEnding.load()) {
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            const uint64_t now = GetMilliseconds();
            for (Pad& pad : s_pads) {
                if (pad.m_handle >= 0 && !s_isEnding.load()) {
                    Update(pad, now);
                }
            }
        }
        sceKernelUsleep(kMicroseconds);
    }
    return nullptr;
}

// ── fine vibration and speaker ──────────────────────────────────────────────

/** The outputs for one controller. Only for the thread that plays them. */
struct Outputs {
    // Two for each output, in turn: it can read the samples until its next call returns.
    alignas(64) int16_t m_actuatorSamples[2][2 * padLogic::kBlockFrames] = {};
    alignas(64) int16_t m_speakerSamples[2][padLogic::kBlockFrames] = {};
    int                 m_buffer = 0;
    float               m_volume = -1.0f;   // the last one, for the log
    uint64_t            m_lastRound = 0;    // for CountLateBlocks
    uint32_t            m_blockCount = 0, m_lateCount = 0;
    uint32_t           m_number = 0;    // of the controller that they belong to
    int32_t            m_actuators = -1;
    int32_t            m_speaker = -1;
    padLogic::Actuators     m_vibration;
    padLogic::SpeakerFilter m_filter;
};

int32_t Open(int32_t user, int32_t type, int32_t format) {
    const int32_t output =
        sceAudioOutOpen(user, type, 0, padLogic::kBlockFrames, padLogic::kSampleRate, static_cast<uint32_t>(format));
    std::fprintf(stderr, "[pad] sceAudioOutOpen of type %d: %x\n", type, static_cast<unsigned>(output));
    return output;
}

void Close(int32_t& output) {
    if (output >= 0) {
        std::fprintf(stderr, "[pad] sceAudioOutClose %x: %x\n", static_cast<unsigned>(output),
                     static_cast<unsigned>(sceAudioOutClose(output)));
        output = -1;
    }
}

/**
 * Under s_mutex. Opens and closes what the settings ask for. Both outputs are closed while the console shows its menu, because
 * it can take them away there, for instance when it goes to rest.
 */
void UpdateOutputs(Pad& pad, Outputs& outputs, bool isUsed) {
    if (outputs.m_number != pad.m_number) {     // the mode of the former controller was already set back
        Close(outputs.m_actuators);
        Close(outputs.m_speaker);
        outputs = {};
        outputs.m_number = pad.m_number;
    }
    const bool isFine = isUsed && hostSettings_Get(HOST_SETTING_VIBRATION) == kFineVibration && !pad.m_isOff[kActuators];
    if (isFine && outputs.m_actuators < 0) {
        if (Check(pad, kActuators, "scePadSetVibrationMode", SendMode(pad.m_handle, kScePadVibrationFine))) {
            outputs.m_actuators = Open(pad.m_user, kSceAudioVibration, kSceAudioInt16Stereo);
            pad.m_isFine = Check(pad, kActuators, "sceAudioOutOpen", outputs.m_actuators);
            if (pad.m_isFine) {
                outputs.m_vibration.Stop();
            } else {
                SendMode(pad.m_handle, kScePadVibrationMotors);
            }
        }
    } else if (!isFine && outputs.m_actuators >= 0) {
        Close(outputs.m_actuators);
        pad.m_isFine = false;
        SendMode(pad.m_handle, kScePadVibrationMotors);
    }

    const bool isHeard = isUsed && IsWanted(HOST_SETTING_PAD_SPEAKER) && !pad.m_isOff[kSpeaker];
    if (isHeard && outputs.m_speaker < 0) {
        outputs.m_speaker = Open(pad.m_user, kSceAudioPadSpeaker, kSceAudioInt16Mono);
        pad.m_sound.Skip();
        Check(pad, kSpeaker, "sceAudioOutOpen", outputs.m_speaker);
    } else if (!isHeard) {
        Close(outputs.m_speaker);
    }
}

/** For the log: a round that takes much longer than a block can be heard and felt. */
void CountLateBlocks(Pad& pad, Outputs& outputs, int index) {
    constexpr uint64_t kLongestRound = 8;       // milliseconds; a block has 5.3
    if (outputs.m_actuators < 0 && outputs.m_speaker < 0) {
        if (outputs.m_blockCount > 0) {
            std::fprintf(stderr, "[pad] controller %d: %u of %u blocks were late, %u gaps in the sounds\n", index, outputs.m_lateCount,
                         outputs.m_blockCount, pad.m_sound.TakeGapCount());
        }
        outputs.m_blockCount = outputs.m_lateCount = 0;
        outputs.m_lastRound = 0;
        return;
    }
    const uint64_t now = GetMilliseconds();
    ++outputs.m_blockCount;
    outputs.m_lateCount += outputs.m_lastRound != 0 && now - outputs.m_lastRound > kLongestRound ? 1 : 0;
    outputs.m_lastRound = now;
}

/** Waits until the output takes the samples. */
void Play(Pad& pad, const Outputs& outputs, Feature feature, int32_t output, const int16_t* samples) {
    const int32_t result = std::min(sceAudioOutOutput(output, samples), 0);     // above 0 is a success as well
    if (feature == kSpeaker) {
        TT_REPORT("sceAudioOutOutput for the speaker", result);
    } else {
        TT_REPORT("sceAudioOutOutput for the actuators", result);
    }
    if (result < 0) {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (pad.m_number == outputs.m_number) {
            Check(pad, feature, "sceAudioOutOutput", result);   // UpdateOutputs then closes it
        }
    }
}

/**
 * One for each controller, so that a slow output of one does not hold up another. The two outputs of a controller share it:
 * each call waits only until the output has played the samples before, so a round takes as long as one block.
 */
void* RunSound(void* argument) {
    constexpr uint32_t kIdleMicroseconds = 50000;
    Pad& pad = *static_cast<Pad*>(argument);
    const int index = static_cast<int>(&pad - s_pads);
    static Outputs s_outputs[kHostPadCount];
    Outputs& outputs = s_outputs[index];
    float block[padLogic::kBlockFrames];
    [[maybe_unused]] static const int32_t s_init = TT_REPORT("sceAudioOutInit", sceAudioOutInit());   // an error if it was done before
    while (!s_isEnding.load()) {
        const Input input = GetInput(pad);
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_isEnding.load()) {
                return nullptr;
            }
            UpdateOutputs(pad, outputs, input.m_isConnected && input.m_isUsed && pad.m_handle >= 0);
        }
        CountLateBlocks(pad, outputs, index);
        outputs.m_buffer ^= 1;
        const uint32_t game = pad.m_game.load(std::memory_order_relaxed);
        const bool isPlaying = input.m_isUsed && (game & kIsPlaying) != 0;
        const float speed = pad.m_hitSpeed.exchange(0.0f, std::memory_order_relaxed);
        const bool hasTick = pad.m_hasTick.exchange(false, std::memory_order_relaxed);
        const padLogic::MenuMove menuMove = pad.m_menuMove.exchange(padLogic::kNoMove, std::memory_order_relaxed);
        if (speed > 0.0f) {
            std::fprintf(stderr, "[pad] controller %d: strength %.2f, %s\n", index,
                         static_cast<double>(padLogic::GetHitStrength(speed)),
                         outputs.m_actuators < 0 ? "no fine vibration" : isPlaying ? "to the actuators" : "but nobody plays");
        }
        if (outputs.m_actuators >= 0) {
            if (isPlaying && speed > 0.0f) {
                outputs.m_vibration.Hit(padLogic::GetHitStrength(speed));
            }
            if (hasTick && isPlaying && outputs.m_vibration.Tick()) {
                std::fprintf(stderr, "[pad] controller %d: a tick\n", index);
            }
            if (menuMove != padLogic::kNoMove && input.m_isUsed) {
                outputs.m_vibration.Tap(menuMove);
                std::fprintf(stderr, "[pad] controller %d: %s in a menu\n", index, padLogic::kMenuMoveNames[menuMove]);
            }
            if (pad.m_hasHeartStart.exchange(false, std::memory_order_relaxed)) {
                outputs.m_vibration.StartHeart();
            }
            const uint32_t motors = pad.m_motors.load(std::memory_order_relaxed);
            auto& samples = outputs.m_actuatorSamples[outputs.m_buffer];
            outputs.m_vibration.Fill(samples, static_cast<uint8_t>(motors), static_cast<uint8_t>(motors >> 8),
                                     isPlaying ? pad.m_heartPeriod.load(std::memory_order_relaxed) : 0.0f);
            Play(pad, outputs, kActuators, outputs.m_actuators, samples);
        }
        if (outputs.m_speaker >= 0) {
            const float volume = padLogic::GetSpeakerVolume(hostSettings_Get(HOST_SETTING_PAD_SPEAKER));
            if (volume != outputs.m_volume) {
                outputs.m_volume = volume;
                std::fprintf(stderr, "[pad] controller %d: the volume of the speaker is %.2f\n", index, static_cast<double>(volume));
            }
            if (pad.m_sound.Read(block)) {
                std::fprintf(stderr, "[pad] controller %d: a sound starts in the speaker\n", index);
            }
            auto& samples = outputs.m_speakerSamples[outputs.m_buffer];
            outputs.m_filter.Fill(samples, block, isPlaying ? volume : 0.0f);
            Play(pad, outputs, kSpeaker, outputs.m_speaker, samples);
        }
        if (outputs.m_actuators < 0 && outputs.m_speaker < 0) {
            sceKernelUsleep(kIdleMicroseconds);
        }
    }
    return nullptr;
}

/** It does not run the game's code, so it needs no stack of host_stack.h. */
void StartThread(void* (*run)(void*), void* argument) {
    constexpr size_t kStackSize = 0x40000;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kStackSize);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    if (pthread_create(&thread, &attributes, run, argument) != 0) {
        std::fprintf(stderr, "[pad] there is no thread for the controllers\n");
    }
    pthread_attr_destroy(&attributes);
}

}  // namespace

void hostPad_SetController(int index, int32_t user, int32_t handle) {
    static bool s_hasUpdates = false, s_hasSound[kHostPadCount] = {};       // only the thread of the game comes here
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        Pad& pad = s_pads[index];
        MakeNeutral(pad);
        pad.m_user = user;
        pad.m_handle = handle;
        pad.m_wasUsed = false;
        ++pad.m_number;
    }
    if (handle >= 0 && !s_hasUpdates) {
        s_hasUpdates = true;
        StartThread(RunUpdates, nullptr);
    }
    if (handle >= 0 && !s_hasSound[index]) {
        s_hasSound[index] = true;
        StartThread(RunSound, &s_pads[index]);
    }
}

void hostPad_SetInput(int index, bool isConnected, bool isUsed) {
    s_pads[index].m_input.store((isConnected ? 1u : 0u) | (isUsed ? 2u : 0u), std::memory_order_relaxed);
}

void hostPad_SetGame(int index, const hostPadGame& game) {
    s_pads[index].m_game.store(static_cast<uint32_t>(game.m_color.m_red) | static_cast<uint32_t>(game.m_color.m_green) << 8 |
                               static_cast<uint32_t>(game.m_color.m_blue) << 16 | (game.m_isPlaying ? kIsPlaying : 0) |
                               (game.m_hasRallyLight ? kHasRallyLight : 0),
                               std::memory_order_relaxed);
    s_pads[index].m_heartPeriod.store(game.m_heartPeriod, std::memory_order_relaxed);
}

void hostPad_SetMotors(int index, uint8_t low, uint8_t high) {
    std::atomic<uint32_t>& motors = s_pads[index].m_motors;
    motors.store(((motors.load(std::memory_order_relaxed) & 0xFFFF0000u) + 0x10000u) | low | static_cast<uint32_t>(high) << 8,
                 std::memory_order_relaxed);
}

void hostPad_Hit(int index, float speed) {
    s_pads[index].m_hitSpeed.store(speed, std::memory_order_relaxed);
}

void hostPad_Tick(int index) {
    s_pads[index].m_hasTick.store(true, std::memory_order_relaxed);
}

void hostPad_Tap(int index, padLogic::MenuMove move) {
    s_pads[index].m_menuMove.store(move, std::memory_order_relaxed);
}

void hostPad_StartHeart(int index) {
    s_pads[index].m_hasHeartStart.store(true, std::memory_order_relaxed);
}

void hostPad_Flash(int index) {
    s_pads[index].m_hasFlash.store(true, std::memory_order_relaxed);
}

void hostPad_AddSound(int index, const float* samples, uint32_t count) {
    s_pads[index].m_sound.Write(samples, count);
}

void hostPad_Stop() {
    s_isEnding.store(true);
    // The program may end because one of the threads hangs.
    constexpr int kMostTries = 100;
    for (int i = 0; i < kMostTries; ++i) {
        if (s_mutex.try_lock()) {
            for (Pad& pad : s_pads) {
                MakeNeutral(pad);
            }
            s_mutex.unlock();
            return;
        }
        sceKernelUsleep(1000);
    }
}

#endif
