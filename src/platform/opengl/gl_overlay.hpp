/**
 * gl_overlay.hpp - what this port draws over the game's picture
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#pragma once

#include "platform/opengl/gl_objects.hpp"

namespace opengl {

/**
 * The menu of platform/host_menu.h and the speed, if one of them is to be seen: one drawing call to the framebuffer 0, which
 * is bound and has this size in pixels. No test may be on, as after the picture is drawn. `vertexArray` is bound again after
 * it. Blending is off then, and the program, the texture 0 and the viewport have changed.
 */
void DrawOverlay(int width, int height, GLuint vertexArray);

}  // namespace opengl
