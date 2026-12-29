/**
 * stroke_font.hpp - letters that are drawn with a pen
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The renderer has no font outside the game's files, so this one was drawn for the menu of
 * this port: each character is the path of a round pen. The texture has the distance to that path, and so the letters are
 * sharp in every size and the pen can be thicker or thinner.
 */
#pragma once

#include <cstdint>
#include <vector>

namespace strokefont {

// In units of the font: a capital letter is 14 high, a small one 10. y goes up from the line that the letters stand on.
constexpr float kCapitalHeight = 14.0f;
constexpr float kRange = 4.0f;          // the distance that is white in the texture; the pen may not come near it
constexpr float kMargin = 2.5f;         // that a character has around its path in the texture
constexpr float kLowest = -4.2f;        // of all paths
constexpr float kHighest = 14.0f;

constexpr int kTextureWidth = 512;
constexpr int kTextureHeight = 512;

struct Glyph {
    float m_width;          // of the path
    float m_left, m_top;    // in the texture, 0 to 1: the corner of the character with its margin
    float m_right, m_bottom;
};

/** The distances, one byte for each pixel. To be called before the first FindGlyph. */
std::vector<uint8_t> MakeTexture();
/** Null: there is no such character, as for a space. '<', '>', '^' and '~' are arrows to the four sides, '@' is a circle. */
const Glyph* FindGlyph(char character);

}  // namespace strokefont
