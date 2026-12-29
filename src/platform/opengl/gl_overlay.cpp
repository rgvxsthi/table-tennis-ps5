/**
 * gl_overlay.cpp - what this port draws over the game's picture
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. Everything is a list of rectangles: boxes with round corners and the characters of
 * stroke_font.hpp. The list goes to the graphics chip only when it has changed.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "platform/opengl/gl_overlay.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "platform/host_menu.h"
#include "platform/host_settings.h"
#include "platform/opengl/stroke_font.hpp"

namespace opengl {

namespace {

// ── Drawing ──────────────────────────────────────────────────────────────────────────────────────────────────────────

const char kVertexText[] = R"(#version 450 core
layout(location = 0) in vec2 a_Position;
layout(location = 1) in vec2 a_Place;
layout(location = 2) in vec3 a_Shape;
layout(location = 3) in vec4 a_Color;
out gl_PerVertex { vec4 gl_Position; };
layout(location = 0) out vec2 v_Place;
layout(location = 1) out vec3 v_Shape;
layout(location = 2) out vec4 v_Color;
void main() {
    v_Place = a_Place;
    v_Shape = a_Shape;
    v_Color = a_Color;
    gl_Position = vec4(a_Position, 0.0, 1.0);
}
)";

/** How far a pixel is outside of the shape, in pixels, says how much of it is covered. */
const char kPixelText[] = R"(#version 450 core
layout(binding = 0) uniform sampler2D s_Font;
layout(location = 0) in vec2 v_Place;       // in the texture, or in pixels from the middle of the box
layout(location = 1) in vec3 v_Shape;       // a character: pixels for white, half the pen, -1. A box: half its size, its corners
layout(location = 2) in vec4 v_Color;
layout(location = 0) out vec4 o_Color;
void main() {
    float character = texture(s_Font, v_Place).r * v_Shape.x - v_Shape.y;
    vec2 beyond = abs(v_Place) - v_Shape.xy + v_Shape.z;
    float box = length(max(beyond, 0.0)) + min(max(beyond.x, beyond.y), 0.0) - v_Shape.z;
    float outside = v_Shape.z < 0.0 ? character : box;
    o_Color = vec4(v_Color.rgb, v_Color.a * clamp(0.5 - outside, 0.0, 1.0));
}
)";

struct Vertex {
    float   m_position[2];
    float   m_place[2];
    float   m_shape[3];
    uint8_t m_color[4];
};

GLuint s_program, s_font, s_vertexArray, s_buffer;

GLuint MakeProgram() {
    const GLuint program = glCreateProgram();
    for (const auto& [kind, pText] : {std::pair(GL_VERTEX_SHADER, kVertexText), std::pair(GL_FRAGMENT_SHADER, kPixelText)}) {
        const GLuint shader = glCreateShader(kind);
        const char* const pSource = pText;
        glShaderSource(shader, 1, &pSource, nullptr);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint isGood = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &isGood);
    if (isGood == 0) {
        std::fprintf(stderr, "[opengl] the program for the menu does not work\n");
    }
    return program;
}

void Prepare() {
    s_program = MakeProgram();
    const std::vector<uint8_t> font = strokefont::MakeTexture();
    glCreateTextures(GL_TEXTURE_2D, 1, &s_font);
    glTextureStorage2D(s_font, 1, GL_R8, strokefont::kTextureWidth, strokefont::kTextureHeight);
    glTextureSubImage2D(s_font, 0, 0, 0, strokefont::kTextureWidth, strokefont::kTextureHeight, GL_RED, GL_UNSIGNED_BYTE,
                        font.data());
    glTextureParameteri(s_font, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

    glCreateBuffers(1, &s_buffer);
    glCreateVertexArrays(1, &s_vertexArray);
    glVertexArrayVertexBuffer(s_vertexArray, 0, s_buffer, 0, sizeof(Vertex));
    const auto addInput = [](GLuint location, GLint size, GLenum type, size_t offset) {
        glEnableVertexArrayAttrib(s_vertexArray, location);
        glVertexArrayAttribFormat(s_vertexArray, location, size, type, GL_TRUE, static_cast<GLuint>(offset));
        glVertexArrayAttribBinding(s_vertexArray, location, 0);
    };
    addInput(0, 2, GL_FLOAT, offsetof(Vertex, m_position));
    addInput(1, 2, GL_FLOAT, offsetof(Vertex, m_place));
    addInput(2, 3, GL_FLOAT, offsetof(Vertex, m_shape));
    addInput(3, 4, GL_UNSIGNED_BYTE, offsetof(Vertex, m_color));
}

// ── Boxes and text ───────────────────────────────────────────────────────────────────────────────────────────────────

struct Color {
    uint8_t m_red, m_green, m_blue, m_alpha;
};
constexpr Color kPanel = {12, 14, 18, 245};
constexpr Color kYellow = {255, 200, 0, 255};       // of the game's own menus
constexpr Color kBlack = {12, 14, 18, 255};
constexpr Color kWhite = {255, 255, 255, 255};
constexpr Color kGrey = {190, 196, 206, 255};

/** Lengths are pixels of a screen with 1080 rows, y goes down. */
class Painter {
public:
    Painter(int width, int height)
        : m_width(static_cast<float>(width)), m_height(static_cast<float>(height)),
          m_scale(std::min(m_width / 1920.0f, m_height / 1080.0f)) {}

    float GetWidth() const { return m_width / m_scale; }
    float GetHeight() const { return m_height / m_scale; }

    void AddBox(float x, float y, float width, float height, float corner, const Color& color) {
        const float left = std::round(x * m_scale);
        const float top = std::round(y * m_scale);
        const float halfWidth = std::round(width * m_scale) / 2;
        const float halfHeight = std::round(height * m_scale) / 2;
        AddRectangle(left, top, halfWidth * 2, halfHeight * 2, {-halfWidth, -halfHeight, halfWidth, halfHeight},
                     {halfWidth, halfHeight, std::min({corner * m_scale, halfWidth, halfHeight})}, color);
    }

    /** `size` is the height of a capital letter, y the line that the letters stand on. */
    void AddText(float x, float y, float size, const char* pText, const Color& color) {
        const float unit = size * m_scale / strokefont::kCapitalHeight;
        const float margin = strokefont::kMargin * unit;
        float pen = x * m_scale;
        const float line = std::round(y * m_scale);
        for (; *pText != '\0'; ++pText) {
            const strokefont::Glyph* const pGlyph = strokefont::FindGlyph(*pText);
            if (pGlyph != nullptr) {
                AddRectangle(pen + kPen / 2 * unit - margin, line - strokefont::kHighest * unit - margin,
                             pGlyph->m_width * unit + 2 * margin,
                             (strokefont::kHighest - strokefont::kLowest) * unit + 2 * margin,
                             {pGlyph->m_left, pGlyph->m_top, pGlyph->m_right, pGlyph->m_bottom},
                             {strokefont::kRange * unit, kPen / 2 * unit, -1.0f}, color);
            }
            pen += GetAdvance(pGlyph) * unit;
        }
    }

    static float MeasureText(float size, const char* pText) {
        float width = -kGap;
        for (; *pText != '\0'; ++pText) {
            width += GetAdvance(strokefont::FindGlyph(*pText));
        }
        return width * size / strokefont::kCapitalHeight;
    }

    const std::vector<Vertex>& GetVertices() const { return m_vertices; }

private:
    static constexpr float kPen = 2.4f;     // all three in units of the font
    static constexpr float kGap = 2.6f;
    static constexpr float kSpace = 5.0f;

    static float GetAdvance(const strokefont::Glyph* pGlyph) {
        return pGlyph != nullptr ? pGlyph->m_width + kPen + kGap : kSpace;
    }

    struct Area {
        float m_left, m_top, m_right, m_bottom;
    };
    struct Shape {
        float m_values[3];
    };

    /** In pixels of the screen. `place` is what the shader gets at its corners. */
    void AddRectangle(float x, float y, float width, float height, const Area& place, const Shape& shape, const Color& color) {
        const auto addCorner = [&](bool isRight, bool isLower) {
            m_vertices.push_back({{(x + (isRight ? width : 0.0f)) / m_width * 2.0f - 1.0f,
                                   (y + (isLower ? height : 0.0f)) / m_height * 2.0f - 1.0f},
                                  {isRight ? place.m_right : place.m_left, isLower ? place.m_bottom : place.m_top},
                                  {shape.m_values[0], shape.m_values[1], shape.m_values[2]},
                                  {color.m_red, color.m_green, color.m_blue, color.m_alpha}});
        };
        addCorner(false, false);
        addCorner(true, false);
        addCorner(false, true);
        addCorner(false, true);
        addCorner(true, false);
        addCorner(true, true);
    }

    float               m_width, m_height, m_scale;
    std::vector<Vertex> m_vertices;
};

// ── The menu ─────────────────────────────────────────────────────────────────────────────────────────────────────────

constexpr float kSafeBorder = 0.05f;    // some televisions do not show what is outside of it

/** A button and what it does. Returns where the next one begins. */
float AddHint(Painter& painter, float x, float middle, const char* pButton, const char* pText) {
    constexpr float kSize = 17.0f;
    constexpr float kButtonHeight = 36.0f;
    const float buttonWidth = std::max(kButtonHeight, Painter::MeasureText(kSize, pButton) + 20.0f);
    painter.AddBox(x, middle - kButtonHeight / 2, buttonWidth, kButtonHeight, kButtonHeight / 2, kGrey);
    painter.AddText(x + (buttonWidth - Painter::MeasureText(kSize, pButton)) / 2, middle + kSize / 2, kSize, pButton, kBlack);
    x += buttonWidth + 10.0f;
    painter.AddText(x, middle + kSize / 2, kSize, pText, kGrey);
    return x + Painter::MeasureText(kSize, pText) + 26.0f;
}

/** A box for each step, in the middle of the place for the value. */
void AddSlider(Painter& painter, float middle, float y, const hostMenuLine& line, const Color& color) {
    constexpr float kStepWidth = 34.0f;
    constexpr float kGap = 6.0f;
    constexpr float kHeight = 7.0f;
    Color rest = color;
    rest.m_alpha = color.m_alpha / 4;
    float x = middle - (static_cast<float>(line.m_stepCount) * (kStepWidth + kGap) - kGap) / 2;
    for (int step = 0; step < line.m_stepCount; ++step, x += kStepWidth + kGap) {
        painter.AddBox(x, y, kStepWidth, kHeight, kHeight / 2, step < line.m_step ? color : rest);
    }
}

void AddMenu(Painter& painter, const hostMenuLine* lines, int count) {
    constexpr float kWidth = 680.0f;
    constexpr float kEdge = 32.0f;
    constexpr float kTitleHeight = 84.0f;
    constexpr float kLineHeight = 58.0f;
    constexpr float kHintHeight = 82.0f;
    constexpr float kTextSize = 23.0f;
    constexpr float kValueWidth = 256.0f;
    const float height = kTitleHeight + kLineHeight * static_cast<float>(count) + kHintHeight;
    const float left = painter.GetWidth() * kSafeBorder;
    const float top = (painter.GetHeight() - height) / 2;
    painter.AddBox(left, top, kWidth, height, 20.0f, kPanel);
    painter.AddText(left + kEdge, top + 55.0f, 26.0f, "SETTINGS", kYellow);

    float y = top + kTitleHeight;
    for (int i = 0; i < count; ++i, y += kLineHeight) {
        const hostMenuLine& line = lines[i];
        const Color& color = line.m_isChosen ? kBlack : kWhite;
        const float base = y + (kLineHeight + kTextSize) / 2;
        const float valueLeft = left + kWidth - kEdge - kValueWidth;
        if (line.m_isChosen) {
            painter.AddBox(left + kEdge / 2, y, kWidth - kEdge, kLineHeight, 12.0f, kYellow);
            painter.AddText(valueLeft, base, kTextSize, "<", color);
            painter.AddText(valueLeft + kValueWidth - Painter::MeasureText(kTextSize, ">"), base, kTextSize, ">", color);
        }
        painter.AddText(left + kEdge, base, kTextSize, line.m_pName, color);
        const bool hasSlider = line.m_stepCount != 0;
        painter.AddText(valueLeft + (kValueWidth - Painter::MeasureText(kTextSize, line.m_pValue)) / 2,
                        hasSlider ? base - 8.0f : base, kTextSize, line.m_pValue, color);
        if (hasSlider) {
            AddSlider(painter, valueLeft + kValueWidth / 2, y + kLineHeight - 16.0f, line, color);
        }
    }

    const float middle = y + kHintHeight / 2;
    float x = AddHint(painter, left + kEdge, middle, "^ ~", "Choose");
    x = AddHint(painter, x, middle, "< >", "Change");
    AddHint(painter, x, middle, TT_PLATFORM_PS5 ? "@" : "B", "Close");
}

/** For hostMenu_ShowsHint, in the middle at the top. */
void AddMenuHint(Painter& painter) {
    constexpr float kWidth = 700.0f;
    constexpr float kHeight = 64.0f;
    constexpr float kSize = 17.0f;
    const float left = (painter.GetWidth() - kWidth) / 2;
    const float top = painter.GetHeight() * kSafeBorder;
    const float middle = top + kHeight / 2;
    painter.AddBox(left, top, kWidth, kHeight, 20.0f, kPanel);
    painter.AddText(left + 32.0f, middle + kSize / 2, kSize, "Hold", kGrey);
    const float x = AddHint(painter, left + 32.0f + Painter::MeasureText(kSize, "Hold") + 12.0f, middle, "R3", "and press");
    AddHint(painter, x - 14.0f, middle, "<", "on the D-pad for settings");
}

// ── The speed ────────────────────────────────────────────────────────────────────────────────────────────────────────

/** Pictures per second, a new number twice a second. To be called for each picture. */
int MeasureSpeed() {
    using Clock = std::chrono::steady_clock;
    constexpr double kPeriod = 0.5;
    constexpr double kPause = 1.0;      // it was switched off, or the game was loading
    static Clock::time_point s_start;
    static int s_count = 0;
    static int s_speed = 0;
    const Clock::time_point now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - s_start).count();
    ++s_count;
    if (seconds >= kPeriod) {
        s_speed = seconds < kPause ? static_cast<int>(std::lround(s_count / seconds)) : s_speed;
        s_start = now;
        s_count = 0;
    }
    return s_speed;
}

void AddSpeed(Painter& painter, int speed) {
    constexpr float kWidth = 132.0f;
    constexpr float kHeight = 44.0f;
    constexpr float kSize = 20.0f;
    char text[16];
    std::snprintf(text, sizeof(text), "%d FPS", speed);
    const float left = painter.GetWidth() * kSafeBorder;
    const float top = painter.GetHeight() * (1.0f - kSafeBorder) - kHeight;
    painter.AddBox(left, top, kWidth, kHeight, 12.0f, kPanel);
    painter.AddText(left + (kWidth - Painter::MeasureText(kSize, text)) / 2, top + (kHeight + kSize) / 2, kSize, text, kWhite);
}

}  // namespace

void DrawOverlay(int width, int height, GLuint vertexArray) {
    static std::vector<Vertex> s_shown;
    if (s_program == 0) {
        Prepare();      // with the first picture, so that the menu opens at once later
    }
    hostMenuLine lines[HOST_SETTING_COUNT];
    const int count = hostMenu_GetLines(lines);
    Painter painter(width, height);
    if (const int speed = hostSettings_Get(HOST_SETTING_SHOW_SPEED) != 0 ? MeasureSpeed() : 0; speed != 0) {
        AddSpeed(painter, speed);
    }
    if (count != 0) {
        AddMenu(painter, lines, count);
    }
    if (hostMenu_ShowsHint()) {
        AddMenuHint(painter);
    }
    const std::vector<Vertex>& vertices = painter.GetVertices();
    if (vertices.empty()) {
        return;
    }
    const size_t size = vertices.size() * sizeof(Vertex);
    if (vertices.size() != s_shown.size() || std::memcmp(vertices.data(), s_shown.data(), size) != 0) {
        glNamedBufferData(s_buffer, static_cast<GLsizeiptr>(size), vertices.data(), GL_DYNAMIC_DRAW);
        s_shown = vertices;
    }
    glUseProgram(s_program);
    glBindVertexArray(s_vertexArray);
    glBindTextureUnit(0, s_font);
    glBindSampler(0, 0);
    glViewport(0, 0, width, height);
    glScissor(0, 0, width, height);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    glDisable(GL_BLEND);
    glBindVertexArray(vertexArray);
}

}  // namespace opengl

#endif
