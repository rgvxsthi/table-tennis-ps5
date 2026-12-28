/**
 * host_audio.c - sound output of the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "platform/host_audio.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "../limit_peak.h"
#include "sce.h"

enum {
    kFrameCount = 256,
    kOutputRate = 48000,                /* the only one that the console has */
    kOutputChannels = 8,                /* it mixes them down for the television */
    kMostInputFrames = 2 * kFrameCount,
    kStackSize = 0x40000,
};

static struct Output {
    pthread_t m_thread;
    atomic_bool m_isOpen;
    int32_t m_handle;
    uint32_t m_sampleRate, m_channelCount;
    HostAudioFill m_fill;
    void* m_context;
} s_outputs[HOST_AUDIO_SOURCE_COUNT];   /* the console adds them */

/** One frame. The first six channels are in the same order: left, right, centre, low, the two behind. */
static void Spread(const float* input, uint32_t channelCount, int16_t* output)
{
    memset(output, 0, kOutputChannels * sizeof(int16_t));
    for (uint32_t i = 0; i < channelCount; ++i) {
        output[i] = (int16_t)(LimitPeak(input[i]) * 32767.0f);
    }
    if (channelCount == 1) {
        output[1] = output[0];
    }
}

static void* Run(void* argument)
{
    struct Output* const output = (struct Output*)argument;
    float input[(kMostInputFrames + 1) * kOutputChannels];
    _Alignas(64) int16_t samples[kFrameCount * kOutputChannels];
    const uint32_t channelCount = output->m_channelCount;
    bool hasFailed = false;
    double position = 0.0;              /* in the input, for another rate than the console's */
    memset(input, 0, sizeof(input));
    while (atomic_load(&output->m_isOpen)) {
        if (output->m_sampleRate == kOutputRate) {
            output->m_fill(output->m_context, input, kFrameCount);
            for (uint32_t i = 0; i < kFrameCount; ++i) {
                Spread(input + i * channelCount, channelCount, samples + i * kOutputChannels);
            }
        } else {
            /* input[0] is the last frame of the time before. */
            const double step = (double)output->m_sampleRate / kOutputRate;
            const uint32_t needed = (uint32_t)(position + step * kFrameCount);
            output->m_fill(output->m_context, input + channelCount, needed);
            for (uint32_t i = 0; i < kFrameCount; ++i) {
                const double at = position + step * i;
                const uint32_t index = (uint32_t)at;
                const float part = (float)(at - index);
                float frame[kOutputChannels];
                for (uint32_t c = 0; c < channelCount; ++c) {
                    const float* const sample = input + index * channelCount + c;
                    frame[c] = index < needed ? sample[0] + (sample[channelCount] - sample[0]) * part : sample[0];
                }
                Spread(frame, channelCount, samples + i * kOutputChannels);
            }
            position += step * kFrameCount - needed;
            memcpy(input, input + needed * channelCount, channelCount * sizeof(float));
        }
        const int32_t result = sceAudioOutOutput(output->m_handle, samples);
        if (result < 0) {
            if (!hasFailed) {
                fprintf(stderr, "[AUDIO] sceAudioOutOutput: %x\n", (unsigned)result);
                hasFailed = true;
            }
            sceKernelUsleep(1000000 * kFrameCount / kOutputRate);   /* otherwise the console waits */
        }
    }
    return NULL;
}

bool hostAudio_Open(HostAudioSource source, uint32_t sampleRate, uint32_t channelCount, HostAudioFill fill, void* context)
{
    struct Output* const output = &s_outputs[source];
    if (channelCount > kOutputChannels || sampleRate >= 2 * kOutputRate) {
        fprintf(stderr, "[AUDIO] %u channels at %u Hz are not possible\n", channelCount, sampleRate);
        return false;
    }
    sceAudioOutInit();                  /* an error if it was done before */
    output->m_handle = sceAudioOutOpen(kSceAudioUserSystem, 0, 0, kFrameCount, kOutputRate, kSceAudioInt16Channels8);
    if (output->m_handle < 0) {
        fprintf(stderr, "[AUDIO] sceAudioOutOpen: %x\n", (unsigned)output->m_handle);
        return false;
    }
    output->m_sampleRate = sampleRate;
    output->m_channelCount = channelCount;
    output->m_fill = fill;
    output->m_context = context;
    atomic_store(&output->m_isOpen, true);
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kStackSize);
    const bool isStarted = pthread_create(&output->m_thread, &attributes, Run, output) == 0;
    pthread_attr_destroy(&attributes);
    if (!isStarted) {
        atomic_store(&output->m_isOpen, false);
        sceAudioOutClose(output->m_handle);
        return false;
    }
    return true;
}

void hostAudio_Close(HostAudioSource source)
{
    struct Output* const output = &s_outputs[source];
    if (!atomic_exchange(&output->m_isOpen, false)) {
        return;
    }
    pthread_join(output->m_thread, NULL);
    sceAudioOutOutput(output->m_handle, NULL);
    sceAudioOutClose(output->m_handle);
}

void hostAudio_SetThreadPriority(uint32_t periodMicroseconds)
{
    (void)periodMicroseconds;
}

#endif
