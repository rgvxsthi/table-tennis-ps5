/**
 * gl_installer_view.hpp — draws the pages of the installer, before the game has its renderer
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. All that is drawn are rectangles, also the letters. The functions are for one thread.
 */
#pragma once

#include "../installer_pages.hpp"

namespace installerView {

/** Opens the screen and takes the context. False if there is no screen. */
bool Open();
/** Draws the page and shows it. */
void Draw(const InstallerPage& page);
/** Leaves the context as the renderer expects it. */
void Close();

}  // namespace installerView
