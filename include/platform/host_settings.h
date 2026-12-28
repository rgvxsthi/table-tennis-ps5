/**
 * host_settings.h - what the player can choose about this port
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The settings are numbers in the file port_settings.txt beside the saved games. They
 * can change while the game runs, so ask for them each time and keep no copy. Any thread.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hostSetting {
    HOST_SETTING_MOTION_BLUR,       /* 0 off, 1 as in the original */
    HOST_SETTING_COUNT
} hostSetting;

int         hostSettings_Get(hostSetting setting);
/** Also writes the file. A number that is out of range is brought into it. */
void        hostSettings_Set(hostSetting setting, int value);
/** How many values it has: 0 to this minus 1. */
int         hostSettings_GetValueCount(hostSetting setting);

#ifdef __cplusplus
}
#endif
