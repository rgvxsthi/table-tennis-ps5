/**
 * installer_run.hpp — finds the installed game, or lets the player install it
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#pragma once

#include <string>

#include "installer_pages.hpp"

/** The folder "tabletennis" of a finished installation, "" if there is none. The one that the player has chosen goes first. */
std::string installer_FindInstalled(const InstallerSystem& system);
/** Shows the installer until the game is installed, and returns its folder; "" if the player closes it or there is no screen. */
std::string installer_ShowPages(const InstallerSystem& system);
