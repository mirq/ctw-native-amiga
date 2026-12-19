// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The null GL's few stateful calls, on top of the generated do-nothing table (gl_null.cpp): object names, texture
// sizes (assets.cpp and pda.cpp lay out sprites from glGetTexLevelParameteriv), the viewport, the matrix mode and the
// current colour, so every query the port makes answers as a GL would. Nothing is drawn.
#include <glad/gl.h>
#include <cstring>
#include <map>

void GlNull_InstallDefaults();

namespace {
struct TexSize { GLint w = 0, h = 0; };
std::map<GLuint, TexSize> g_textures;
GLuint g_nextName = 1;
GLuint g_bound[8];
GLint g_unit = 0;
GLint g_viewport[4] = {0, 0, 1280, 720};
GLint g_matrixMode = GL_MODELVIEW;
GLfloat g_color[4] = {1, 1, 1, 1};

void GLAD_API_PTR genNames(GLsizei n, GLuint* names) {
    for (GLsizei i = 0; i < n; ++i) names[i] = g_nextName++;
}
void GLAD_API_PTR genTextures(GLsizei n, GLuint* names) {
    for (GLsizei i = 0; i < n; ++i) g_textures[names[i] = g_nextName++] = TexSize{};
}
void GLAD_API_PTR deleteTextures(GLsizei n, const GLuint* names) {
    for (GLsizei i = 0; i < n; ++i) {
        g_textures.erase(names[i]);
        for (GLuint& b : g_bound)
            if (b == names[i]) b = 0;
    }
}
void GLAD_API_PTR activeTexture(GLenum unit) {
    const GLint u = (GLint)(unit - GL_TEXTURE0);
    g_unit = u >= 0 && u < 8 ? u : 0;
}
void GLAD_API_PTR bindTexture(GLenum, GLuint name) {
    g_bound[g_unit] = name;
    if (name) g_textures.emplace(name, TexSize{});
}
void setSize(GLint level, GLsizei w, GLsizei h) {
    if (level == 0 && g_bound[g_unit]) g_textures[g_bound[g_unit]] = TexSize{w, h};
}
void GLAD_API_PTR texImage2D(GLenum, GLint level, GLint, GLsizei w, GLsizei h, GLint, GLenum, GLenum, const void*) {
    setSize(level, w, h);
}
void GLAD_API_PTR compressedTexImage2D(GLenum, GLint level, GLenum, GLsizei w, GLsizei h, GLint, GLsizei, const void*) {
    setSize(level, w, h);
}
void GLAD_API_PTR copyTexImage2D(GLenum, GLint level, GLenum, GLint, GLint, GLsizei w, GLsizei h, GLint) {
    setSize(level, w, h);
}
void GLAD_API_PTR getTexLevelParameteriv(GLenum, GLint level, GLenum pname, GLint* out) {
    const auto it = g_textures.find(g_bound[g_unit]);
    const TexSize s = level == 0 && it != g_textures.end() ? it->second : TexSize{};
    *out = pname == GL_TEXTURE_WIDTH ? s.w : pname == GL_TEXTURE_HEIGHT ? s.h : 0;
}
void GLAD_API_PTR getTexParameteriv(GLenum, GLenum, GLint* out) { *out = 0; }
void GLAD_API_PTR viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    g_viewport[0] = x; g_viewport[1] = y; g_viewport[2] = w; g_viewport[3] = h;
}
void GLAD_API_PTR matrixMode(GLenum mode) { g_matrixMode = (GLint)mode; }
void GLAD_API_PTR color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    g_color[0] = r; g_color[1] = g; g_color[2] = b; g_color[3] = a;
}
void GLAD_API_PTR getIntegerv(GLenum pname, GLint* out) {
    switch (pname) {
        case GL_VIEWPORT: std::memcpy(out, g_viewport, sizeof g_viewport); return;
        case GL_MATRIX_MODE: *out = g_matrixMode; return;
        case GL_TEXTURE_BINDING_2D: *out = (GLint)g_bound[g_unit]; return;
        case GL_ACTIVE_TEXTURE: *out = (GLint)GL_TEXTURE0 + g_unit; return;
        default: *out = 0; return;
    }
}
void GLAD_API_PTR getFloatv(GLenum pname, GLfloat* out) {
    if (pname == GL_CURRENT_COLOR) std::memcpy(out, g_color, sizeof g_color);
    else *out = 0;
}
const GLubyte* GLAD_API_PTR getString(GLenum name) {
    return (const GLubyte*)(name == GL_VERSION ? "1.3 null" : name == GL_RENDERER ? "null" : "");
}
GLuint GLAD_API_PTR createObject() { return g_nextName++; }
GLuint GLAD_API_PTR createShader(GLenum) { return g_nextName++; }
// Shaders "fail": postfx.cpp then draws without its post effects, as the Amiga build will.
void GLAD_API_PTR getShaderiv(GLuint, GLenum, GLint* out) { *out = GL_FALSE; }
void GLAD_API_PTR getProgramiv(GLuint, GLenum, GLint* out) { *out = GL_FALSE; }
void GLAD_API_PTR getShaderInfoLog(GLuint, GLsizei size, GLsizei* length, GLchar* log) {
    if (length) *length = 0;
    if (log && size > 0) log[0] = 0;
}
GLenum GLAD_API_PTR checkFramebufferStatus(GLenum) { return 0; }   // never complete: no render targets
void GLAD_API_PTR readPixels(GLint, GLint, GLsizei w, GLsizei h, GLenum format, GLenum type, void* out) {
    const int comps = format == GL_RGBA || format == GL_BGRA ? 4 : format == GL_RGB || format == GL_BGR ? 3 : 1;
    if (type == GL_UNSIGNED_BYTE && w > 0 && h > 0) std::memset(out, 0, (size_t)w * (size_t)h * (size_t)comps);
}
}  // namespace

void GlNull_Install() {
    GlNull_InstallDefaults();
    glad_glGenTextures = genTextures;
    glad_glDeleteTextures = deleteTextures;
    glad_glGenBuffers = genNames;
    glad_glGenFramebuffers = genNames;
    glad_glActiveTexture = activeTexture;
    glad_glBindTexture = bindTexture;
    glad_glTexImage2D = texImage2D;
    glad_glCompressedTexImage2D = compressedTexImage2D;
    glad_glCopyTexImage2D = copyTexImage2D;
    glad_glGetTexLevelParameteriv = getTexLevelParameteriv;
    glad_glGetTexParameteriv = getTexParameteriv;
    glad_glViewport = viewport;
    glad_glMatrixMode = matrixMode;
    glad_glColor4f = color4f;
    glad_glGetIntegerv = getIntegerv;
    glad_glGetFloatv = getFloatv;
    glad_glGetString = getString;
    glad_glCreateProgram = createObject;
    glad_glCreateShader = createShader;
    glad_glGetShaderiv = getShaderiv;
    glad_glGetProgramiv = getProgramiv;
    glad_glGetShaderInfoLog = getShaderInfoLog;
    glad_glCheckFramebufferStatus = checkFramebufferStatus;
    glad_glReadPixels = readPixels;
}
