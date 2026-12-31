/**
 * pad_logic.hpp — what the controller of the PlayStation 5 shows and plays
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. Only the decisions: nothing here calls the console, so that all of it can be tested on a
 * computer. host_pad.cpp does the calls.
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <utility>

namespace padLogic {

/** {} is not black but the console's own choice. */
struct Color {
    uint8_t m_red, m_green, m_blue;

    bool operator==(const Color& other) const {
        return m_red == other.m_red && m_green == other.m_green && m_blue == other.m_blue;
    }
};

// ── what can be adjusted ────────────────────────────────────────────────────

/** Strengths and volumes are from 0 to 1, lengths in seconds, frequencies in hertz. */
namespace tuning {
// The hit of the paddle, by the speed of the ball after it in metres per second. Most are between 6.5 and 10, slams reach 22.
struct SpeedStrength {
    float m_speed, m_strength;
};
constexpr SpeedStrength kHitStrengths[] = {{5.0f, 0.25f}, {6.5f, 0.32f}, {10.0f, 0.7f}, {20.0f, 1.0f}};
constexpr float kHitShortest = 0.010f, kHitLongest = 0.025f;    // until a third of it is left
constexpr float kHitFrequency = 160.0f;
// The ball at the net or at the edge of the table.
constexpr float kTickStrength = 0.2f, kTickLength = 0.004f, kTickFrequency = 320.0f;
constexpr float kTickPause = 0.3f;      // the ball can touch the net several times in a row
// The menus: strength, length and frequency of a tap. As strong as a normal hit: with 0.12 for 4 ms nobody felt them.
struct Tap {
    float m_strength, m_length, m_frequency;
};
constexpr Tap kMoveTap = {0.45f, 0.012f, 160.0f}, kSelectTap = {0.70f, 0.018f, 160.0f};
constexpr Tap kBackTap = {0.60f, 0.018f, 110.0f}, kRefuseTap = {0.60f, 0.024f, 75.0f};
constexpr uint64_t kTapWait = 500;      // milliseconds since the last input; the menus also move by themselves
// The heart at match point, until the ball is served: two soft beats, the second one a little later and weaker.
constexpr float kHeartStrength = 0.22f, kHeartSecondStrength = 0.14f;
constexpr float kHeartLength = 0.035f, kHeartFrequency = 55.0f;
constexpr float kHeartPeriod = 1.1f, kHeartSecondDelay = 0.26f;
// While the game plays its own sound of the heart: the time between its beats, and the one before its first.
constexpr float kHeartSoundPeriod = 0.894f, kHeartSoundStart = 0.15f;
// The game's own vibration, when the actuators play it.
constexpr float kMotorLevel = 0.5f;
constexpr float kMotorLowFrequency = 70.0f, kMotorHighFrequency = 160.0f;
// The speaker. The sounds are the game's own ones, and these are their volumes.
constexpr float kSpeakerVolumes[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};     // off, low, medium, high, full
// Without them the paddle reaches 0.18 to 0.3 in its loudest 50 ms, the umpire 0.15 to 0.3, the long rally 0.09, the meter 0.05 to
// 0.08, the net 0.12 to 0.2, and the two of the stance only 0.03 and 0.01. The hit is meant to stay the clearest.
constexpr float kHitSoundVolume = 1.0f, kRallySoundVolume = 1.0f, kMeterSoundVolume = 2.0f, kStanceSoundVolume = 5.0f;
constexpr float kNetSoundVolume = 0.8f, kHeartSoundVolume = 1.0f, kUmpireSoundVolume = 0.6f;
// Nearly all of the heart is below 150 Hz, where the speaker is silent. These overtones have the same beats.
constexpr float kHeartOvertones = 2.5f, kHeartOvertoneHighest = 2000.0f;
// The light bar, from 0 to 255.
constexpr Color kMenuColor = {70, 70, 70};
constexpr float kShirtBrightest = 230.0f, kShirtDarkest = 80.0f;
constexpr Color kRallyColor = {230, 80, 0};         // while the sound of the long rally lasts
constexpr Color kPointColor = {230, 230, 230};      // for a moment, when the player wins a point
constexpr float kPointLength = 0.33f, kPointHold = 0.1f;    // all of it, and the part before it gets weaker
constexpr float kFadeLength = 0.8f;                 // from one colour to another
}  // namespace tuning

// ── light bar ───────────────────────────────────────────────────────────────

/**
 * From a colour of the game, each part from 0 to 1. A lamp shows the part that all three have in common much stronger than a
 * screen does, so the values are made linear first. Dark shirts get a dim light of the same tint, because black is no light.
 */
inline Color MakeLampColor(float red, float green, float blue) {
    const float parts[3] = {std::clamp(red, 0.0f, 1.0f), std::clamp(green, 0.0f, 1.0f), std::clamp(blue, 0.0f, 1.0f)};
    const float brightest = std::max({parts[0], parts[1], parts[2]});
    const float level = tuning::kShirtDarkest + (tuning::kShirtBrightest - tuning::kShirtDarkest) * brightest;
    const auto convert = [&](float part) {
        return static_cast<uint8_t>((brightest > 0.0f ? std::pow(part / brightest, 2.2f) : 1.0f) * level);
    };
    return {convert(parts[0]), convert(parts[1]), convert(parts[2])};
}

/** The light over time: a base colour that changes softly, and a short flash above it. */
class LightBar {
public:
    void Flash() { m_flashLeft = tuning::kPointLength; }

    /** seconds: since the last call. After a time without light it starts with the base colour itself. */
    Color Update(const Color& base, float seconds) {
        const float wanted[3] = {static_cast<float>(base.m_red), static_cast<float>(base.m_green), static_cast<float>(base.m_blue)};
        const float flash = std::clamp(m_flashLeft / (tuning::kPointLength - tuning::kPointHold), 0.0f, 1.0f);
        const float white[3] = {static_cast<float>(tuning::kPointColor.m_red), static_cast<float>(tuning::kPointColor.m_green),
                                static_cast<float>(tuning::kPointColor.m_blue)};
        uint8_t parts[3];
        for (int i = 0; i < 3; ++i) {
            const float step = 255.0f / tuning::kFadeLength * seconds;
            m_base[i] = m_isOn ? m_base[i] + std::clamp(wanted[i] - m_base[i], -step, step) : wanted[i];
            parts[i] = static_cast<uint8_t>(m_base[i] + (white[i] - m_base[i]) * flash);
        }
        m_isOn = true;
        m_flashLeft = std::max(m_flashLeft - seconds, 0.0f);
        return {parts[0], parts[1], parts[2]};
    }

    void Stop() { *this = {}; }

private:
    float m_base[3] = {};
    float m_flashLeft = 0.0f;
    bool  m_isOn = false;
};

/** Remembers what the controller has. A change waits until the last one is old enough, but never the way back to {}. */
class ColorSender {
public:
    static constexpr uint64_t kLeastMilliseconds = 34;

    bool IsDue(const Color& wanted, uint64_t now) const {
        return !(wanted == m_color) && (wanted == Color{} || !m_wasSent || now - m_time >= kLeastMilliseconds);
    }
    void SetSent(const Color& color, uint64_t now) {
        m_color = color;
        m_time = now;
        m_wasSent = true;
    }
    const Color& Get() const { return m_color; }

private:
    Color    m_color = {};
    uint64_t m_time = 0;
    bool     m_wasSent = false;
};

// ── fine vibration ──────────────────────────────────────────────────────────

constexpr uint32_t kSampleRate = 48000;
constexpr uint32_t kBlockFrames = 256;

/** Between the entries of the table in a straight line. */
inline float GetHitStrength(float speed) {
    const tuning::SpeedStrength* pLast = nullptr;
    for (const tuning::SpeedStrength& entry : tuning::kHitStrengths) {
        if (speed <= entry.m_speed) {
            return pLast == nullptr ? entry.m_strength
                                    : pLast->m_strength + (entry.m_strength - pLast->m_strength) * (speed - pLast->m_speed) /
                                                              (entry.m_speed - pLast->m_speed);
        }
        pLast = &entry;
    }
    return pLast->m_strength;
}

constexpr float kTurn = 6.2831853f;

/** A vibration that starts at once and dies away. */
class Pulse {
public:
    Pulse() = default;
    /** length: until a third of it is left */
    Pulse(float strength, float length, float frequency)
        : m_level(strength), m_decay(std::exp(-1.0f / (length * kSampleRate))), m_step(kTurn * frequency / kSampleRate) {}

    float Next() {
        const float sample = m_level * std::sin(m_phase);
        m_level = m_level > 0.0001f ? m_level * m_decay : 0.0f;
        m_phase += m_step;
        return sample;
    }

private:
    float m_level = 0.0f, m_decay = 0.0f, m_step = 0.0f, m_phase = 0.0f;
};

/** What happens in a menu. */
enum MenuMove { kNoMove, kMove, kSelect, kBack, kRefuse, kMenuMoveCount };
constexpr const char* kMenuMoveNames[kMenuMoveCount] = {"", "a move", "a choice", "the way back", "nothing there"};

/** By the sound that the game plays for it, with the bank in front. */
inline MenuMove GetMenuMove(std::string_view sound) {
    if (sound.substr(0, 4) != "HUD:") {
        return kNoMove;
    }
    sound.remove_prefix(4);
    if (sound.substr(0, 11) == "MENU_SCROLL" || sound == "PAGE_CHANGE") {
        return kMove;
    }
    return sound == "SELECT" || sound == "MENU_SELECT" ? kSelect : sound == "BACK" ? kBack
           : sound == "ERROR" || sound == "NAV_STOP"   ? kRefuse : kNoMove;
}

/** Everything that the two actuators play, as samples, left and right side by side. */
class Actuators {
public:
    /** A strong hit is also a little longer. */
    void Hit(float strength) {
        m_hit = Pulse(strength, tuning::kHitShortest + (tuning::kHitLongest - tuning::kHitShortest) * strength,
                      tuning::kHitFrequency);
    }

    /** False: the last one was just now. */
    bool Tick() {
        if (m_framesToTick > 0) {
            return false;
        }
        m_framesToTick = static_cast<int32_t>(tuning::kTickPause * kSampleRate);
        m_tick = Pulse(tuning::kTickStrength, tuning::kTickLength, tuning::kTickFrequency);
        return true;
    }

    void Tap(MenuMove move) {
        const tuning::Tap& tap = move == kMove ? tuning::kMoveTap : move == kSelect ? tuning::kSelectTap
                                 : move == kBack ? tuning::kBackTap : tuning::kRefuseTap;
        m_tap = Pulse(tap.m_strength, tap.m_length, tap.m_frequency);
    }

    /** The game's sound of the heart begins now. */
    void StartHeart() { m_heartFrame = -static_cast<int32_t>(tuning::kHeartSoundStart * kSampleRate); }

    void Stop() { *this = {}; }

    /** heartPeriod: in seconds, 0 for no heartbeat */
    void Fill(int16_t (&samples)[2 * kBlockFrames], uint8_t lowMotor, uint8_t highMotor, float heartPeriod) {
        constexpr float kMotorSteps[2] = {kTurn * tuning::kMotorLowFrequency / kSampleRate,
                                          kTurn * tuning::kMotorHighFrequency / kSampleRate};
        constexpr float kGlide = 1.0f / 240;    // 5 ms, so that a motor starts and stops without a click
        const float wanted[2] = {lowMotor / 255.0f * tuning::kMotorLevel, highMotor / 255.0f * tuning::kMotorLevel};
        m_framesToTick -= std::min<int32_t>(m_framesToTick, kBlockFrames);
        if (heartPeriod == 0.0f) {
            m_heartFrame = std::min(m_heartFrame, 0);
        }
        const auto period = static_cast<int32_t>(heartPeriod * kSampleRate);
        for (uint32_t i = 0; i < kBlockFrames; ++i) {
            if (period > 0 || m_heartFrame < 0) {
                Beat(period);
            }
            const float pulses = m_hit.Next() + m_tick.Next() + m_tap.Next() + m_heart.Next();
            for (uint32_t side = 0; side < 2; ++side) {
                m_motorLevels[side] += (wanted[side] - m_motorLevels[side]) * kGlide;
                const float motor = m_motorLevels[side] * std::sin(m_motorPhases[side]);
                m_motorPhases[side] = Turn(m_motorPhases[side] + kMotorSteps[side]);
                samples[2 * i + side] = static_cast<int16_t>(std::clamp(pulses + motor, -1.0f, 1.0f) * 32767.0f);
            }
        }
    }

private:
    void Beat(int32_t period) {
        constexpr auto kSecond = static_cast<int32_t>(tuning::kHeartSecondDelay * kSampleRate);
        if (period > 0 && (m_heartFrame == 0 || m_heartFrame == kSecond)) {
            m_heart = Pulse(m_heartFrame == 0 ? tuning::kHeartStrength : tuning::kHeartSecondStrength, tuning::kHeartLength,
                            tuning::kHeartFrequency);
        }
        ++m_heartFrame;
        if (m_heartFrame > 0 && m_heartFrame >= period) {
            m_heartFrame = 0;
        }
    }

    static float Turn(float phase) { return phase >= kTurn ? phase - kTurn : phase; }

    Pulse    m_hit, m_tick, m_tap, m_heart;
    int32_t  m_framesToTick = 0;
    int32_t  m_heartFrame = 0;      // below 0: the first beat is still to come
    float    m_motorLevels[2] = {}, m_motorPhases[2] = {};
};

// ── which sounds go to which controllers ────────────────────────────────────

enum SoundKind { kHitSound, kRallySound, kMeterSound, kStanceSound, kNetSound, kHeartSound, kUmpireSound, kSoundKindCount };
constexpr const char* kSoundNames[kSoundKindCount] = {"the hit", "the long rally", "the focus meter", "the serve stance",
                                                      "the net", "the heart", "the umpire"};

constexpr float kSoundVolumes[kSoundKindCount] = {tuning::kHitSoundVolume, tuning::kRallySoundVolume, tuning::kMeterSoundVolume,
                                                  tuning::kStanceSoundVolume, tuning::kNetSoundVolume, tuning::kHeartSoundVolume,
                                                  tuning::kUmpireSoundVolume};

/** The numbers of a sound in the game's sound engine. */
struct Sound {
    static constexpr int32_t kAny = -1;     // each sound of the bank

    int32_t m_bank = -1, m_number = kAny;
};

/** Who plays in this moment. */
struct Players {
    int  m_controllers[2] = {-1, -1};   // of each player; -1 for the computer and for somebody in the network
    int  m_server = 0;
    bool m_isPlaying = false;           // not in a menu and not in a replay
};

/** The controllers that play a sound, one bit for each. player: whose sound it is, if it belongs to one */
inline uint32_t GetListeners(SoundKind kind, int player, const Players& players) {
    const auto getBit = [&](int index) {
        const int controller = index == 0 || index == 1 ? players.m_controllers[index] : -1;
        return controller >= 0 ? 1u << controller : 0u;
    };
    if (!players.m_isPlaying) {
        return 0;
    }
    switch (kind) {
    case kHitSound:
    case kRallySound:
    case kMeterSound:
        return getBit(player);
    case kStanceSound:
        return getBit(players.m_server);
    default:
        return getBit(0) | getBit(1);
    }
}

/**
 * Recognises the sounds that start. Most of them have only one meaning, so their numbers are enough, however late they start.
 * Both players share the sounds of the hits and of the long rally, so those are announced just before they start.
 */
class SoundRouter {
public:
    struct Route {
        SoundKind m_kind;
        uint32_t  m_controllers;    // 0: nobody hears it
    };

    void SetPlayers(const Players& players) { m_players = players; }

    void Know(SoundKind kind, int player, const Sound& sound) {
        if (sound.m_bank >= 0 && m_knownCount < kMostKnown) {
            m_known[m_knownCount++] = {kind, player, sound};
        }
    }
    void Forget() { m_knownCount = 0; }

    /** Takes the place of the last one of this kind and player; the hits of both have one place. */
    void Await(SoundKind kind, int player, const Sound& sound, uint64_t now) {
        m_awaited[kind == kHitSound ? 0 : 1 + player] = {kind, sound, GetListeners(kind, player, m_players), now};
    }

    Route Take(const Sound& sound, uint64_t now) {
        constexpr uint64_t kLongestWait = 200;      // older ones were never started, because nobody would have heard them
        for (Awaited& awaited : m_awaited) {
            if (awaited.m_controllers != 0 && IsSame(awaited.m_sound, sound)) {
                const Route route = {awaited.m_kind, awaited.m_controllers};
                awaited.m_controllers = 0;
                if (now - awaited.m_time <= kLongestWait) {
                    return route;
                }
            }
        }
        for (int i = 0; i < m_knownCount; ++i) {
            if (IsSame(m_known[i].m_sound, sound)) {
                return {m_known[i].m_kind, GetListeners(m_known[i].m_kind, m_known[i].m_player, m_players)};
            }
        }
        return {kHitSound, 0};
    }

private:
    static constexpr int kMostKnown = 16;
    struct Known {
        SoundKind m_kind;
        int       m_player;
        Sound     m_sound;
    };
    struct Awaited {
        SoundKind m_kind = kHitSound;
        Sound     m_sound;
        uint32_t  m_controllers = 0;
        uint64_t  m_time = 0;
    };

    static bool IsSame(const Sound& wanted, const Sound& sound) {
        return wanted.m_bank == sound.m_bank && (wanted.m_number == Sound::kAny || wanted.m_number == sound.m_number);
    }

    Players m_players;
    Known   m_known[kMostKnown] = {};
    int     m_knownCount = 0;
    Awaited m_awaited[3];
};

// ── speaker ─────────────────────────────────────────────────────────────────

/** From the thread of the mixer to that of the controller's sound. One thread writes, one reads. */
class SoundRing {
public:
    /** Leaves out silence, but not a pause between two words, which would be a gap. What finds no room is lost. */
    void Write(const float* samples, uint32_t count) {
        constexpr uint32_t kLongestPause = 40;      // blocks, 0.2 seconds
        const bool isSilent = std::all_of(samples, samples + count, [](float sample) { return std::fabs(sample) < 0.0001f; });
        const uint32_t written = m_written.load(std::memory_order_relaxed);
        m_silentWrites = isSilent ? std::min(m_silentWrites + 1, kLongestPause) : 0;
        if (m_silentWrites == kLongestPause || written - m_read.load(std::memory_order_acquire) + count > kSize) {
            return;
        }
        for (uint32_t i = 0; i < count; ++i) {
            m_samples[(written + i) % kSize] = samples[i];
        }
        m_written.store(written + count, std::memory_order_release);
    }

    /**
     * Silence for what is not there. A sound starts when two blocks wait. The mixer does not work at an even pace, so after each
     * gap in a long sound one more has to wait, and what would come too late is skipped. True: a new sound starts now.
     */
    bool Read(float (&samples)[kBlockFrames]) {
        constexpr uint32_t kFewestBlocks = 2, kMostBlocks = 6;
        constexpr uint32_t kMostWaiting = 12 * kBlockFrames;    // 64 ms
        constexpr uint32_t kQuietReads = 40;                    // 0.2 seconds; the next sound is a new one then
        const uint32_t written = m_written.load(std::memory_order_acquire);
        uint32_t read = m_read.load(std::memory_order_relaxed);
        if (written - read > kMostWaiting) {
            read = written - kMostWaiting;
        }
        const uint32_t waiting = written - read;
        bool isNew = false;
        if (m_isRunning && waiting == 0) {
            m_isRunning = false;
            m_neededBlocks = std::min(m_neededBlocks + 1, kMostBlocks);
            m_quietReads = m_waitedReads = 0;
        } else if (!m_isRunning) {
            ++m_quietReads;
            m_waitedReads += waiting > 0 ? 1 : 0;
            if (m_quietReads == kQuietReads) {
                m_neededBlocks = kFewestBlocks;
            }
            // The end of a sound can be shorter than what is needed, so the time counts as well.
            if (waiting >= m_neededBlocks * kBlockFrames || m_waitedReads >= m_neededBlocks) {
                m_isRunning = true;
                isNew = m_quietReads >= kQuietReads;
                m_gapCount += isNew ? 0 : 1;
            }
        }
        const uint32_t count = m_isRunning ? std::min(waiting, kBlockFrames) : 0;
        for (uint32_t i = 0; i < count; ++i) {
            samples[i] = m_samples[(read + i) % kSize];
        }
        std::fill(samples + count, samples + kBlockFrames, 0.0f);
        m_read.store(read + count, std::memory_order_release);
        return isNew;
    }

    /** For the reader and the log. Two sounds with a short pause count as well. */
    uint32_t TakeGapCount() { return std::exchange(m_gapCount, 0u); }

    /** For the reader: what waits is from a time when nobody listened. */
    void Skip() {
        m_read.store(m_written.load(std::memory_order_acquire), std::memory_order_release);
        m_isRunning = false;
        m_waitedReads = 0;
    }

private:
    static constexpr uint32_t kSize = 4096;     // a power of two
    float                 m_samples[kSize];
    std::atomic<uint32_t> m_written{0};
    std::atomic<uint32_t> m_read{0};
    uint32_t              m_silentWrites = 1000;    // since the last sound, only for the writer
    // Only for the reader.
    bool                  m_isRunning = false;
    uint32_t              m_neededBlocks = 2;
    uint32_t              m_quietReads = 1000;  // since the last sound
    uint32_t              m_waitedReads = 0;    // of them, those with something to read
    uint32_t              m_gapCount = 0;
};

/** Of HOST_SETTING_PAD_SPEAKER. */
inline float GetSpeakerVolume(int value) {
    constexpr int kFull = static_cast<int>(std::size(tuning::kSpeakerVolumes)) - 1;
    return tuning::kSpeakerVolumes[std::clamp(value, 0, kFull)];
}

/** Adds overtones to a deep sound. The ear takes them for the deep tone itself, also when that one is missing. */
class Overtones {
public:
    float Next(float input) {
        const float decay = 1.0f - 1.0f / (0.02f * kSampleRate);
        constexpr float kSmoothing = kTurn * tuning::kHeartOvertoneHighest / kSampleRate;
        constexpr float kSteepness = 10.0f;
        m_level = std::max(std::fabs(input), m_level * decay);      // a loud beat stays louder than a weak one
        const float edged = m_level > 0.00001f ? m_level * std::tanh(kSteepness * input / m_level) : 0.0f;
        m_edged += (edged - m_edged) * kSmoothing;
        return input + tuning::kHeartOvertones * m_edged;
    }

private:
    float m_level = 0.0f, m_edged = 0.0f;
};

/** Without the low sounds that the small speaker cannot play. */
class SpeakerFilter {
public:
    void Fill(int16_t (&output)[kBlockFrames], const float (&input)[kBlockFrames], float volume) {
        constexpr float kKept = 0.9622f;        // of a high-pass at 300 Hz
        for (uint32_t i = 0; i < kBlockFrames; ++i) {
            m_high = kKept * (m_high + input[i] - m_last);
            m_last = input[i];
            output[i] = static_cast<int16_t>(std::clamp(m_high * volume, -1.0f, 1.0f) * 32767.0f);
        }
    }

private:
    float m_high = 0.0f, m_last = 0.0f;
};

}  // namespace padLogic
