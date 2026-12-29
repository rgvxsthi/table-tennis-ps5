/**
 * gl_objects.hpp — what the parts of the OpenGL renderer share
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The renderer needs OpenGL 4.5. Its commands come from one thread, the one that has the
 * context; see UseContext in gl_renderer.cpp.
 */
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "platform/platform.h"

#if TT_PLATFORM_PS5
#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
#include <GL/glext.h>
#else
#include <GL/glew.h>
#endif

#include "platform/host_renderer.hpp"
#include "platform/opengl/glsl_translator.hpp"

namespace opengl {

// ── The window: host_window.cpp of the platform ──────────────────────────────────────────────────────────────────────

/** Gives the context to this thread. No other thread may have it. */
bool   MakeCurrent();
/** Takes it away again. */
void   ReleaseCurrent();
/** In pixels. */
void   GetWindowSize(int& width, int& height);
/** Shows what was drawn to the framebuffer 0. */
void   SwapWindow();
double GetRefreshRate();

// ── The size of the picture: gl_renderer.cpp ─────────────────────────────────────────────────────────────────────────

/** The game always believes that this is the size of its screen. */
constexpr uint32_t kScreenWidth = 1280, kScreenHeight = 720;

/**
 * How many pixels a target or the destination of a resolve gets for each one of the game, in both directions. Only what is as
 * large as the screen gets more than one, by the setting for the resolution. The others are shadow maps, the mirrored court,
 * and the steps of blurs, whose shaders count in pixels: with more of them the blur would be another one.
 */
float  GetScale(uint32_t width, uint32_t height);
/** Pixels of a length, or of a place, of the game. */
inline int32_t ToPixels(int32_t length, float scale) {
    return static_cast<int32_t>(std::lround(static_cast<float>(length) * scale));
}

// ── Textures: gl_textures.cpp ────────────────────────────────────────────────────────────────────────────────────────

/** In gl_hd_textures.cpp: what is shown instead of one or more textures of the game. */
struct HdTexture {
    GLuint                m_shownName;   // 0: not now
    std::atomic<uint32_t> m_lastPicture; // in which it was wanted
};

/** Whether there is a larger texture for one that the game has loaded with the setting off. */
struct HdQuestion {
    uint32_t             m_width, m_height, m_dataFormat;
    GLint                m_swizzle[4];
    std::vector<uint8_t> m_rows;         // of the first level, one after the other
    HdTexture*           m_pLarger;      // with m_isAnswered; null: there is none
    std::atomic<bool>    m_isAnswered;
};

struct Texture {
    GLuint      m_name;                  // the one to draw with
    HdTexture*  m_pLarger;               // null: there is none
    GLuint      m_ownName;               // with m_pLarger: the original
    SamplerKind m_kind;
    uint32_t    m_width, m_height, m_levelCount;    // for the game
    float       m_scale;                 // see GetScale
    GLenum      m_format;
    bool        m_isTarget;              // the destination of a resolve
    int         m_targetChannels[4];     // the part of the colour that each component gets in a resolve; -1: zero
    uint32_t    m_words[6];              // the description it was made from
    bool        m_wasAsked;              // whether there is a larger one; also if there can be none
    std::shared_ptr<HdQuestion> m_pQuestion;    // null: not now
};

/** With the contents that the game has in its memory. Null if the format is not known. */
const Texture* GetTexture(D3DResource* pResource);
/** Whether GetTexture gave out this one already and would do so again. It does not touch OpenGL. */
bool           IsUnchanged(D3DResource* pResource);
/** For a resolve. */
const Texture* GetTargetTexture(D3DResource* pResource);
/** Once for each picture, after its last drawing call. */
void           UpdateTextures();
/** To the log: what the copies since the last time took. */
void           PrintTextureTimes();
/** With glTextureStorage2D. False if there is no memory; then the next picture gets fewer lines. */
bool           CreateStorage(GLuint texture, GLsizei levels, GLenum format, GLsizei width, GLsizei height);
/** The whole first level, for the same picture in another size. scale: pixels of the first one for each of the second. */
void           CopyPixels(GLuint from, GLuint to, GLsizei width, GLsizei height, float scale);
/** After GetScale has changed. They keep what they show, because the game shows some of them for many pictures. */
void           ResizeTargetTextures();
/** Zeros in all parts. */
GLuint         GetEmptyTexture(SamplerKind kind);
/** states: 20, by D3DSAMPLERSTATETYPE / 4. */
GLuint         GetSampler(const uint32_t* states);
/** Any thread. The texture itself goes with the next use of the textures. */
void           ForgetTexture(const D3DResource* pResource);
/** Any thread. The game has just read it from a file and will draw it soon. */
void           PrepareTexture(D3DResource& resource);

// ── Larger textures: gl_hd_textures.cpp ──────────────────────────────────────────────────────────────────────────────

/** Any thread. Whether the player wants them and there is a pack. */
bool           WantsHdTextures();
/** Any thread. Loads the larger one for the rows of a first level. Null if the pack has none for it. */
HdTexture*     UseHdTexture(uint32_t width, uint32_t height, uint32_t dataFormat, const GLint* pSwizzle,
                            const std::vector<uint8_t>& rows);
/** The same, but not at once. False if this picture has asked enough. */
bool           CanAskForHdTexture();
void           AskForHdTexture(std::shared_ptr<HdQuestion> pQuestion);
/** With each use, so that it stays. */
void           MarkHdTexture(HdTexture& texture);
/** Once for each picture, before it is shown. */
void           UpdateHdTextures();
/** Once for each picture, right after it was shown. */
void           CopyHdTextures();

// ── Effects on the finished court: gl_effects.cpp ────────────────────────────────────────────────────────────────────

/** hasEmptyEdge: the first row and column have nothing. */
void   DrawEffects(GLuint picture, GLenum format, GLsizei width, GLsizei height, bool hasEmptyEdge, int sharpening);
/** Shows a picture in a larger area of the window. show: the program that would do it without this; its textures are bound. */
void   DrawUpscaled(GLuint show, GLsizei width, GLsizei height, const hostRect& area, int sharpening);
/** Nothing is made larger any more. */
void   ForgetUpscaled();

/** In gl_renderer.cpp: a program for Cover. pName: for messages. */
GLuint MakeCoverProgram(const char* pPixelText, const char* pName);
/** A triangle over the whole area with one of the renderer's own shaders. */
void   Cover(GLuint program, GLint x, GLint y, GLsizei width, GLsizei height);

}  // namespace opengl
