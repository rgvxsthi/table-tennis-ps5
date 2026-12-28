/**
 * host_screens.c - a host without a microphone and without screens for the online service
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The player signs in with a file, see docs/ONLINE.md, and answers invitations on the page
 * of the server. Messages stand in the corner of the screen.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include <stdio.h>

#include "game_folder.h"
#include "platform/host_files.h"
#include "platform/host_microphone.h"
#include "platform/host_screens.h"

bool hostScreens_ShowSignIn(const hostSignInForm* form, void (*answer)(hostSignInChoice choice, const hostSignInForm* form))
{
    (void)answer;
    char text[400];
    if (form->m_message[0] != '\0') {
        snprintf(text, sizeof(text), "Table Tennis: %s", form->m_message);
        fprintf(stderr, "[live] %s\n", form->m_message);
    } else {
        snprintf(text, sizeof(text), "Table Tennis: to sign in, write the file %s/sign_in.txt and start the game again. "
                                     "docs/ONLINE.md describes it.", hostFiles_GetSavedDataFolder());
    }
    ps5_Notify(text);
    return false;
}

void hostScreens_ShowInvite(const char* gamertag, void (*answer)(bool isAccepted))
{
    (void)answer;
    char text[200];
    snprintf(text, sizeof(text), "Table Tennis: %s invites you to a match. Accept it on the page of the server.", gamertag);
    ps5_Notify(text);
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
