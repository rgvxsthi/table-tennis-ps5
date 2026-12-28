/**
 * sce.h - the functions of the console's own libraries that the program uses
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The homebrew toolchain has these libraries to link against, but no headers for them.
 * None of these functions may be weak: the console's loader leaves the address of a weak import at null, also when it exists.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Kernel ──────────────────────────────────────────────────────────────────────────────────────────────────────────── */

int32_t sceKernelSendNotificationRequest(int32_t device, void* request, size_t size, int32_t isBlocking);
int32_t sceKernelUsleep(uint32_t microseconds);
/** Starts another program in place of this one; "exit" only closes this one. */
int32_t sceSystemServiceLoadExec(const char* path, char* const arguments[]);

/* ── Users and controllers ───────────────────────────────────────────────────────────────────────────────────────────── */

enum { kSceUserCount = 4 };

int32_t sceUserServiceInitialize(const void* parameters);
int32_t sceUserServiceGetInitialUser(int32_t* user);
/** The users that are signed in to the console; -1 where there is none. */
int32_t sceUserServiceGetLoginUserIdList(int32_t users[kSceUserCount]);

enum {
    kScePadL3 = 0x2, kScePadR3 = 0x4, kScePadOptions = 0x8,
    kScePadUp = 0x10, kScePadRight = 0x20, kScePadDown = 0x40, kScePadLeft = 0x80,
    kScePadL1 = 0x400, kScePadR1 = 0x800,
    kScePadTriangle = 0x1000, kScePadCircle = 0x2000, kScePadCross = 0x4000, kScePadSquare = 0x8000,
    kScePadTouchPad = 0x100000,
    kScePadIntercepted = (int32_t)0x80000000,       /* the console uses the controller itself, in one of its menus */
};

typedef struct ScePadState {
    uint32_t m_buttons;
    uint8_t m_leftX, m_leftY, m_rightX, m_rightY;   /* 128 in the middle; down is positive */
    uint8_t m_leftTrigger, m_rightTrigger;
    uint8_t m_unknown0[66];
    int32_t m_isConnected;
    uint8_t m_unknown1[40];
} ScePadState;
#ifndef __cplusplus
_Static_assert(sizeof(ScePadState) == 120, "the size that the library writes");
#endif

typedef struct ScePadVibration {
    uint8_t m_lowFrequency, m_highFrequency;
} ScePadVibration;

int32_t scePadInit(void);
int32_t scePadOpen(int32_t user, int32_t type, int32_t index, const void* parameters);
int32_t scePadClose(int32_t pad);
int32_t scePadReadState(int32_t pad, ScePadState* state);
int32_t scePadSetVibration(int32_t pad, const ScePadVibration* vibration);

/* Only a DualSense has these. */

typedef struct ScePadColor {
    uint8_t m_red, m_green, m_blue, m_unused;
} ScePadColor;

/** Fine: the two actuators play the sound of an output of the type kSceAudioVibration. */
enum { kScePadVibrationFine = 1, kScePadVibrationMotors = 2 };

int32_t scePadSetLightBar(int32_t pad, const ScePadColor* color);
/** The colour that the console gives the player. */
int32_t scePadResetLightBar(int32_t pad);
int32_t scePadSetVibrationMode(int32_t pad, int32_t mode);

/* ── Sound ───────────────────────────────────────────────────────────────────────────────────────────────────────────── */

enum { kSceAudioUserSystem = 0xFF };
enum { kSceAudioPadSpeaker = 4, kSceAudioVibration = 10 };     /* types, for the controller of one user */
enum { kSceAudioInt16Mono = 0, kSceAudioInt16Stereo = 1, kSceAudioInt16Channels8 = 2 };

int32_t sceAudioOutInit(void);
int32_t sceAudioOutOpen(int32_t user, int32_t type, int32_t index, uint32_t frameCount, uint32_t sampleRate, uint32_t format);
/** Waits until the output can take the samples. NULL waits until everything has been played. */
int32_t sceAudioOutOutput(int32_t output, const void* samples);
int32_t sceAudioOutClose(int32_t output);

#ifdef __cplusplus
}
#endif
