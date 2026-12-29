/**
 * stroke_font.cpp - letters that are drawn with a pen
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. See stroke_font.hpp.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "platform/opengl/stroke_font.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace strokefont {

namespace {

/**
 * M x y: the pen goes there without drawing. L x y: a straight line. H x y and V x y: a quarter of an ellipse that begins
 * horizontally or vertically. The smallest x of each character is 0.
 */
constexpr struct {
    char        m_character;
    const char* m_pPath;
} kPaths[] = {
    {'A', "M0 0 L5.2 14 L10.4 0 M1.7 4.5 L8.7 4.5"},
    {'B', "M0 7.4 L5.2 7.4 V8.8 10.7 V5.2 14 L0 14 L0 0 L5.4 0 H9.4 3.7 V5.4 7.4"},
    {'C', "M9.8 9.8 V5.3 14 H0 8.6 L0 5.4 V5.3 0 H9.8 4.2"},
    {'D', "M0 0 L0 14 L4.2 14 H10 8.4 L10 5.6 V4.2 0 L0 0"},
    {'E', "M8 14 L0 14 L0 0 L8 0 M0 7.3 L7 7.3"},
    {'F', "M8 14 L0 14 L0 0 M0 7 L7 7"},
    {'G', "M9.8 10 V5.3 14 H0 8.6 L0 5.4 V5.3 0 H10 4.6 L10 6.6 L5.8 6.6"},
    {'H', "M0 0 L0 14 M10 0 L10 14 M0 7.3 L10 7.3"},
    {'I', "M0 0 L0 14"},
    {'J', "M6.6 14 L6.6 3.6 V3.3 0 H0 3.2"},
    {'K', "M0 0 L0 14 M9 14 L0 5.4 M3.3 8.6 L9.6 0"},
    {'L', "M0 14 L0 0 L7.6 0"},
    {'M', "M0 0 L0 14 L6 5 L12 14 L12 0"},
    {'N', "M0 0 L0 14 L10 0 L10 14"},
    {'O', "M0 8.6 V5.4 14 H10.8 8.6 L10.8 5.4 V5.4 0 H0 5.4 L0 8.6"},
    {'P', "M0 0 L0 14 L5.4 14 H9.4 10.2 V5.4 6.4 L0 6.4"},
    {'Q', "M0 8.6 V5.4 14 H10.8 8.6 L10.8 5.4 V5.4 0 H0 5.4 L0 8.6 M6.8 4 L11 -0.6"},
    {'R', "M0 0 L0 14 L5.4 14 H9.2 10.3 V5.4 6.6 L0 6.6 M5.2 6.6 L9.6 0"},
    {'S', "M8.8 11 V4.8 14 H0.4 10.7 V4.8 7.3 H9.4 3.7 V4.7 0 H0 3.1"},
    {'T', "M0 14 L10 14 M5 14 L5 0"},
    {'U', "M0 14 L0 5 V5 0 H10 5 L10 14"},
    {'V', "M0 14 L5.2 0 L10.4 14"},
    {'W', "M0 14 L3.7 0 L7.4 11.4 L11.1 0 L14.8 14"},
    {'X', "M0.3 14 L9.7 0 M9.4 14 L0 0"},
    {'Y', "M0 14 L5 6.4 L10 14 M5 6.4 L5 0"},
    {'Z', "M0.2 14 L9 14 L0 0 L9.2 0"},
    {'a', "M0.6 7.9 V4 10 H7.8 6.4 L7.8 0 M7.8 5.8 L3.3 5.8 H0 2.9 V3.3 0 H7.8 3.6"},
    {'b', "M0 14 L0 0 M0 5.6 V4.2 10 H8.2 5.4 L8.2 4.6 V4.2 0 H0 4.4"},
    {'c', "M7.5 7.1 V4.1 10 H0 5.6 L0 4.4 V4.1 0 H7.5 2.9"},
    {'d', "M8.2 14 L8.2 0 M8.2 5.6 V4 10 H0 5.4 L0 4.6 V4 0 H8.2 4.4"},
    {'e', "M0 5 L8.2 5 L8.2 5.6 V4.1 10 H0 5.6 L0 4.4 V4.1 0 H7.7 2.6"},
    {'f', "M5.4 14 L4.9 14 H1.9 11 L1.9 0 M0 9.8 L5.2 9.8"},
    {'g', "M8.2 10 L8.2 -0.3 V4.2 -4.2 H0.5 -1.9 M8.2 5.6 V4 10 H0 5.4 L0 4.6 V4 0 H8.2 4.4"},
    {'h', "M0 14 L0 0 M0 5.6 V4.2 10 H7.8 6.2 L7.8 0"},
    {'i', "M0 10 L0 0 M0 13.7 L0 14"},
    {'j', "M2.4 10 L2.4 -1.4 V0 -4.2 M2.4 13.7 L2.4 14"},
    {'k', "M0 14 L0 0 M7.1 10 L0 3.8 M2.6 6.1 L7.6 0"},
    {'l', "M0 14 L0 2.4 V2.2 0"},
    {'m', "M0 10 L0 0 M0 6 V3.4 10 H6.4 6.8 L6.4 0 M6.4 6 V9.8 10 H12.8 6.8 L12.8 0"},
    {'n', "M0 10 L0 0 M0 5.6 V4.2 10 H7.8 6.2 L7.8 0"},
    {'o', "M0 5.5 V4.2 10 H8.4 5.5 L8.4 4.5 V4.2 0 H0 4.5 L0 5.5"},
    {'p', "M0 10 L0 -4.2 M0 5.6 V4.2 10 H8.2 5.4 L8.2 4.6 V4.2 0 H0 4.4"},
    {'q', "M8.2 10 L8.2 -4.2 M8.2 5.6 V4 10 H0 5.4 L0 4.6 V4 0 H8.2 4.4"},
    {'r', "M0 10 L0 0 M0 5.6 V4 10 L4.8 10"},
    {'s', "M7 7.8 V3.7 10 H0.3 7.6 V3.7 5.2 H7.3 2.6 V3.6 0 H0 2.2"},
    {'t', "M1.9 13.2 L1.9 3 V4.9 0 L5.4 0 M0 9.8 L5.2 9.8"},
    {'u', "M7.8 10 L7.8 0 M7.8 4.4 V3.6 0 H0 3.8 L0 10"},
    {'v', "M0 10 L4 0 L8 10"},
    {'w', "M0 10 L2.9 0 L5.9 8.2 L8.9 0 L11.8 10"},
    {'x', "M0.2 10 L7.5 0 M7.3 10 L0 0"},
    {'y', "M0 10 L4.1 0 M8.2 10 L2.5 -4.2"},
    {'z', "M0.2 10 L7 10 L0 0 L7.2 0"},
    {'0', "M0 8.6 V4.4 14 H8.8 8.6 L8.8 5.4 V4.4 0 H0 5.4 L0 8.6"},
    {'1', "M0 11 L4.2 14 L4.2 0"},
    {'2', "M0.2 10.2 V4.2 14 H8.2 10.4 L8 9.1 L7.3 7.7 L6.1 6.2 L0 0 L8.6 0"},
    {'3', "M0.4 11 V4.2 14 H8 10.8 V4.4 7.5 L3.2 7.5 M4.4 7.5 H8.6 3.8 V4.2 0 H0 3.1"},
    {'4', "M6.6 0 L6.6 14 L0 3.8 L9 3.8"},
    {'5', "M7.8 14 L1 14 L0.5 7.2 L2.1 8.4 L4.3 8.8 H8.6 4.5 V4.2 0 H0 3.1"},
    {'6', "M6.1 14 L0.9 7.1 M0 4.5 V4.3 9 H8.6 4.5 V4.3 0 H0 4.5"},
    {'7', "M0 14 L8.4 14 L2.8 0"},
    {'8', "M0.6 10.8 V4.3 14 H8 10.8 V4.3 7.5 H0.6 10.8 M0 3.8 V4.3 7.5 H8.6 3.8 V4.3 0 H0 3.8"},
    {'9', "M2.5 0 L7.7 6.9 M0 9.5 V4.3 14 H8.6 9.5 V4.3 5 H0 9.5"},
    {'-', "M0 5.6 L4.6 5.6"},
    {'.', "M0 0 L0 0.3"},
    {':', "M0 1 L0 1.3 M0 8.7 L0 9"},
    {'/', "M0 -1 L5.6 15"},
    {'(', "M2.8 14.8 L1.3 12.4 L0.3 9.8 L0 7 L0.3 4.2 L1.3 1.6 L2.8 -0.8"},
    {')', "M0 14.8 L1.5 12.4 L2.5 9.8 L2.8 7 L2.5 4.2 L1.5 1.6 L0 -0.8"},
    {'<', "M5 12 L0 7 L5 2"},
    {'>', "M0 12 L5 7 L0 2"},
    {'^', "M0 4.5 L5 9.5 L10 4.5"},
    {'~', "M0 9.5 L5 4.5 L10 9.5"},
    {'@', "M0 7 V6 13 H12 7 V6 1 H0 7"},
};
constexpr int kGlyphCount = static_cast<int>(sizeof(kPaths) / sizeof(kPaths[0]));

constexpr float kPixels = 3.0f;     // of the texture, for a unit
constexpr int kRowHeight = static_cast<int>((kHighest - kLowest + 2 * kMargin) * kPixels) + 1;

Glyph s_glyphs[kGlyphCount];

struct Point {
    float m_x, m_y;
};
struct Piece {
    Point m_from, m_to;
};

std::vector<Piece> ReadPath(const char* pPath) {
    constexpr int kSteps = 8;       // straight pieces of a quarter
    constexpr float kQuarter = 1.5707963f;
    std::vector<Piece> pieces;
    Point pen = {};
    char command;
    Point to;
    for (int length; std::sscanf(pPath, " %c%f %f%n", &command, &to.m_x, &to.m_y, &length) == 3; pPath += length) {
        const Point from = pen;
        if (command == 'L') {
            pieces.push_back({from, to});
        }
        for (int i = 1; (command == 'H' || command == 'V') && i <= kSteps; ++i) {
            const float angle = kQuarter * static_cast<float>(i) / kSteps;
            const float early = std::sin(angle);            // of the way in the direction in which it begins
            const float late = 1.0f - std::cos(angle);
            const bool isHorizontal = command == 'H';
            const Point next = {from.m_x + (to.m_x - from.m_x) * (isHorizontal ? early : late),
                                from.m_y + (to.m_y - from.m_y) * (isHorizontal ? late : early)};
            pieces.push_back({pen, next});
            pen = next;
        }
        pen = to;
    }
    return pieces;
}

float GetSquaredDistance(const Piece& piece, float x, float y) {
    const float alongX = piece.m_to.m_x - piece.m_from.m_x;
    const float alongY = piece.m_to.m_y - piece.m_from.m_y;
    const float fromX = x - piece.m_from.m_x;
    const float fromY = y - piece.m_from.m_y;
    const float place = std::clamp((fromX * alongX + fromY * alongY) / (alongX * alongX + alongY * alongY), 0.0f, 1.0f);
    const float restX = fromX - alongX * place;
    const float restY = fromY - alongY * place;
    return restX * restX + restY * restY;
}

}  // namespace

std::vector<uint8_t> MakeTexture() {
    std::vector<uint8_t> pixels(static_cast<size_t>(kTextureWidth) * kTextureHeight, 255);
    int left = 0;
    int top = 0;
    for (int i = 0; i < kGlyphCount; ++i) {
        const std::vector<Piece> pieces = ReadPath(kPaths[i].m_pPath);
        float width = 0.0f;
        for (const Piece& piece : pieces) {
            width = std::max({width, piece.m_from.m_x, piece.m_to.m_x});
        }
        const int columns = static_cast<int>((width + 2 * kMargin) * kPixels) + 1;
        if (left + columns > kTextureWidth) {
            left = 0;
            top += kRowHeight;
        }
        for (int row = 0; row < kRowHeight; ++row) {
            for (int column = 0; column < columns; ++column) {
                const float x = (static_cast<float>(column) + 0.5f) / kPixels - kMargin;
                const float y = kHighest + kMargin - (static_cast<float>(row) + 0.5f) / kPixels;
                float nearest = kRange * kRange;
                for (const Piece& piece : pieces) {
                    nearest = std::min(nearest, GetSquaredDistance(piece, x, y));
                }
                pixels[static_cast<size_t>(top + row) * kTextureWidth + static_cast<size_t>(left + column)] =
                    static_cast<uint8_t>(std::sqrt(nearest) / kRange * 255.0f + 0.5f);
            }
        }
        const float x = static_cast<float>(left);
        const float y = static_cast<float>(top);
        s_glyphs[i] = {width, x / kTextureWidth, y / kTextureHeight,
                       (x + (width + 2 * kMargin) * kPixels) / kTextureWidth,
                       (y + (kHighest - kLowest + 2 * kMargin) * kPixels) / kTextureHeight};
        left += columns;
    }
    return pixels;
}

const Glyph* FindGlyph(char character) {
    for (int i = 0; i < kGlyphCount; ++i) {
        if (kPaths[i].m_character == character) {
            return &s_glyphs[i];
        }
    }
    return nullptr;
}

}  // namespace strokefont

#endif
