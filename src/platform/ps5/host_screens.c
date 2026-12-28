/**
 * host_screens.c - a host without a microphone and without screens for the online service
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "platform/host_microphone.h"
#include "platform/host_screens.h"

bool hostScreens_ShowSignIn(const hostSignInForm* form, void (*answer)(hostSignInChoice choice, const hostSignInForm* form))
{
    (void)form;
    (void)answer;
    return false;
}

void hostScreens_ShowInvite(const char* gamertag, void (*answer)(bool isAccepted))
{
    (void)gamertag;
    (void)answer;
}

bool hostScreens_OpenPage(const char* url)
{
    (void)url;
    return false;
}

bool hostMicrophone_Open(HostMicrophoneHandler handler)
{
    (void)handler;
    return false;
}

void hostMicrophone_Close(void) {}

#endif
