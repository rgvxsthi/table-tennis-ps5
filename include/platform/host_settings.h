/**
 * host_settings.h - what the player can choose about this port
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The settings are numbers in the file port_settings.txt beside the saved games. The menu
 * over the game changes them while it runs, so ask for them each time and keep no copy. Any thread.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hostSetting {
    HOST_SETTING_MOTION_BLUR,       /* 0 off, 1 as in the original */
    HOST_SETTING_RESOLUTION,        /* height of what is drawn: 0 720, 1 1080, 2 1440, 3 2160 */
    HOST_SETTING_ANTI_ALIASING,     /* 0 off, 1 FXAA, 2 SMAA */
    HOST_SETTING_SHARPENING,        /* 0 off, 1 low, 2 high */
    HOST_SETTING_UPSCALER,          /* if the screen has more lines than the picture: 0 smooth, 1 sharp (FSR 1) */
    HOST_SETTING_HD_TEXTURES,       /* 0 off, 1 on */
    HOST_SETTING_HD_MOVIES,         /* 0 off, 1 on; from the next start of a movie on */
    HOST_SETTING_VIBRATION,         /* 0 off, 1 as in the original, 2 fine */
    HOST_SETTING_LIGHT_BAR,         /* 0 off, 1 on */
    HOST_SETTING_PAD_SPEAKER,       /* volume of the controller's speaker: 0 off, 1 low, 2 medium, 3 high, 4 full */
    HOST_SETTING_SHOW_SPEED,        /* pictures per second in a corner: 0 off, 1 on */
    HOST_SETTING_MERGE_DRAWS,       /* not in the menu. Calls with the same state become one: 0 off, 1 on, 2 in turns, 3 always */
    HOST_SETTING_FAST_CLEARS,       /* not in the menu. Clears wait and are drawn: 0 off, 1 on, 2 in turns */
    HOST_SETTING_FEW_CONSTANTS,     /* not in the menu. Only those that the shader reads: 0 off, 1 on, 2 in turns */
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
