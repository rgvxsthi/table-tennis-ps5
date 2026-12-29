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
// The heart at match point, until the ball is served: two soft beats, the second one a little later and weaker.
constexpr float kHeartStrength = 0.22f, kHeartSecondStrength = 0.14f;
constexpr float kHeartLength = 0.035f, kHeartFrequency = 55.0f;
constexpr float kHeartPeriod = 1.1f, kHeartSecondDelay = 0.26f;
// The game's own vibration, when the actuators play it.
constexpr float kMotorLevel = 0.5f;
constexpr float kMotorLowFrequency = 70.0f, kMotorHighFrequency = 160.0f;
// The speaker. The two sounds are the game's own ones, and these are their parts of the whole.
constexpr float kSpeakerVolumes[] = {0.0f, 0.25f, 0.5f, 1.0f};     // off, low, medium, high
constexpr float kHitSoundVolume = 1.0f, kRallySoundVolume = 0.6f;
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

    void Stop() { *this = {}; }

    void Fill(int16_t (&samples)[2 * kBlockFrames], uint8_t lowMotor, uint8_t highMotor, bool hasHeartbeat) {
        constexpr float kMotorSteps[2] = {kTurn * tuning::kMotorLowFrequency / kSampleRate,
                                          kTurn * tuning::kMotorHighFrequency / kSampleRate};
        constexpr float kGlide = 1.0f / 240;    // 5 ms, so that a motor starts and stops without a click
        const float wanted[2] = {lowMotor / 255.0f * tuning::kMotorLevel, highMotor / 255.0f * tuning::kMotorLevel};
        m_framesToTick -= std::min<int32_t>(m_framesToTick, kBlockFrames);
        if (!hasHeartbeat) {
            m_heartFrame = 0;
        }
        for (uint32_t i = 0; i < kBlockFrames; ++i) {
            if (hasHeartbeat) {
                Beat();
            }
            const float pulses = m_hit.Next() + m_tick.Next() + m_heart.Next();
            for (uint32_t side = 0; side < 2; ++side) {
                m_motorLevels[side] += (wanted[side] - m_motorLevels[side]) * kGlide;
                const float motor = m_motorLevels[side] * std::sin(m_motorPhases[side]);
                m_motorPhases[side] = Turn(m_motorPhases[side] + kMotorSteps[side]);
                samples[2 * i + side] = static_cast<int16_t>(std::clamp(pulses + motor, -1.0f, 1.0f) * 32767.0f);
            }
        }
    }

private:
    void Beat() {
        constexpr auto kPeriod = static_cast<uint32_t>(tuning::kHeartPeriod * kSampleRate);
        constexpr auto kSecond = static_cast<uint32_t>(tuning::kHeartSecondDelay * kSampleRate);
        if (m_heartFrame == 0 || m_heartFrame == kSecond) {
            m_heart = Pulse(m_heartFrame == 0 ? tuning::kHeartStrength : tuning::kHeartSecondStrength, tuning::kHeartLength,
                            tuning::kHeartFrequency);
        }
        m_heartFrame = (m_heartFrame + 1) % kPeriod;
    }

    static float Turn(float phase) { return phase >= kTurn ? phase - kTurn : phase; }

    Pulse    m_hit, m_tick, m_heart;
    int32_t  m_framesToTick = 0;
    uint32_t m_heartFrame = 0;
    float    m_motorLevels[2] = {}, m_motorPhases[2] = {};
};

// ── speaker ─────────────────────────────────────────────────────────────────

/** From the thread of the mixer to that of the controller's sound. One thread writes, one reads. */
class SoundRing {
public:
    /** Leaves out silence. What finds no room is lost. */
    void Write(const float* samples, uint32_t count) {
        const bool isSilent = std::all_of(samples, samples + count, [](float sample) { return std::fabs(sample) < 0.0001f; });
        const uint32_t written = m_written.load(std::memory_order_relaxed);
        if (isSilent || written - m_read.load(std::memory_order_acquire) + count > kSize) {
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
    // Only for the reader.
    bool                  m_isRunning = false;
    uint32_t              m_neededBlocks = 2;
    uint32_t              m_quietReads = 1000;  // since the last sound
    uint32_t              m_waitedReads = 0;    // of them, those with something to read
    uint32_t              m_gapCount = 0;
};

/** Of HOST_SETTING_PAD_SPEAKER. A setting with only two values has off and medium. */
inline float GetSpeakerVolume(int value, int valueCount) {
    constexpr int kMedium = 2, kHigh = 3;
    return tuning::kSpeakerVolumes[value <= 0 ? 0 : valueCount == 2 ? kMedium : std::min(value, kHigh)];
}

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
