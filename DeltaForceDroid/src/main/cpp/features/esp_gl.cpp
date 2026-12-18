#include "df_features.h"
#include "hook.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <cmath>
#include <dlfcn.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

#define LOGG(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/gl", __VA_ARGS__)

namespace df {

/* =======================================================================
 *  OpenGL ES ESP（GL 路径兜底，部分机型 Vulkan 不可用）
 *  hook eglSwapBuffers：在 swap 之前默认帧缓冲还绑着，
 *  直接用我们自己的 program 画线，然后让游戏继续 swap。
 * ======================================================================= */

namespace {

struct GlState {
    GLuint prog = 0;
    GLint  posLoc = -1, colLoc = -1;
    GLuint vbo = 0;
    int    w = 0, h = 0;
    bool   inited = false;
};
GlState g_gl;

constexpr int kMaxVerts = 8192;
struct Gv { float x, y, r, g, b, a; };
Gv g_v[kMaxVerts];
int g_n = 0;

void push(float x1, float y1, float x2, float y2, float r, float g, float b, float a) {
    if (g_n + 2 > kMaxVerts) return;
    g_v[g_n++] = {x1, y1, r, g, b, a};
    g_v[g_n++] = {x2, y2, r, g, b, a};
}

const char* kVS = R"(
attribute vec2 aPos;
attribute vec4 aCol;
varying vec4 vCol;
void main() {
    gl_Position = vec4(aPos, 0.0, 1.0);
    vCol = aCol;
}
)";
const char* kFS = R"(
precision mediump float;
varying vec4 vCol;
void main() { gl_FragColor = vCol; }
)";

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { glDeleteShader(s); return 0; }
    return s;
}

bool gl_init(int w, int h) {
    GLuint vs = compile(GL_VERTEX_SHADER, kVS);
    GLuint fs = compile(GL_FRAGMENT_SHADER, kFS);
    if (!vs || !fs) return false;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) return false;
    g_gl.prog = p;
    g_gl.posLoc = glGetAttribLocation(p, "aPos");
    g_gl.colLoc = glGetAttribLocation(p, "aCol");
    glGenBuffers(1, &g_gl.vbo);
    g_gl.w = w;
    g_gl.h = h;
    g_gl.inited = true;
    LOGG("gl esp ready %dx%d", w, h);
    return true;
}

EGLBoolean (*real_eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;

EGLBoolean my_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    if (g_cfg.esp.enabled && g_gl.inited && g_n > 0) {
        // 保存 GL 状态
        GLint oldProg = 0, oldVbo = 0;
        GLboolean oldBlend = glIsEnabled(GL_BLEND);
        glGetIntegerv(GL_CURRENT_PROGRAM, &oldProg);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &oldVbo);

        glUseProgram(g_gl.prog);
        glBindBuffer(GL_ARRAY_BUFFER, g_gl.vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(Gv) * g_n, g_v, GL_STREAM_DRAW);
        glEnableVertexAttribArray((GLuint)g_gl.posLoc);
        glEnableVertexAttribArray((GLuint)g_gl.colLoc);
        glVertexAttribPointer((GLuint)g_gl.posLoc, 2, GL_FLOAT, GL_FALSE, sizeof(Gv),
                              (void*)0);
        glVertexAttribPointer((GLuint)g_gl.colLoc, 4, GL_FLOAT, GL_FALSE, sizeof(Gv),
                              (void*)8);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glLineWidth(g_cfg.esp.lineThickness);
        glDrawArrays(GL_LINES, 0, g_n);
        glDisableVertexAttribArray((GLuint)g_gl.posLoc);
        glDisableVertexAttribArray((GLuint)g_gl.colLoc);

        // 恢复
        glUseProgram((GLuint)oldProg);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)oldVbo);
        if (!oldBlend) glDisable(GL_BLEND);
        else glEnable(GL_BLEND);
    }
    g_n = 0;
    return real_eglSwapBuffers(dpy, surface);
}

} // namespace

void esp_gl_install() {
    void* h = dlopen("libEGL.so", RTLD_NOW | RTLD_NOLOAD);
    if (!h) return;
    void* p = dlsym(h, "eglSwapBuffers");
    if (!p) return;
    if (!hook_install((uintptr_t)p, (void*)my_eglSwapBuffers, (void**)&real_eglSwapBuffers))
        return;
    LOGG("eglSwapBuffers hooked");
}

void esp_draw_gl(FrameData* f) {
    // GL 路径：把 FrameData 投到 NDC
    if (!g_cfg.esp.enabled) { g_n = 0; return; }
    g_n = 0;
    int w = g_gl.w, h = g_gl.h;
    if (w <= 0 || h <= 0) {
        // 从 surface 拿尺寸：简化用 eglQuerySurface
        return;
    }
    for (int i = 0; i < f->entCount; ++i) {
        const EntityView& e = f->ents[i];
        if (e.isLocal || !e.boxValid) continue;
        if (e.distance > g_cfg.esp.maxDist) continue;
        bool enemy = e.teamId != f->local.teamId;
        float r = enemy ? 1.f : 0.2f, g = enemy ? 0.2f : 1.f, b = 0.2f;
        auto ndc = [&](const Vec2& s) {
            return Vec2{ (s.x / w) * 2.f - 1.f, 1.f - (s.y / h) * 2.f };
        };
        Vec2 a = ndc(e.boxMin), b2 = ndc(e.boxMax);
        push(a.x, a.y, b2.x, a.y, r, g, b, 0.9f);
        push(b2.x, a.y, b2.x, b2.y, r, g, b, 0.9f);
        push(b2.x, b2.y, a.x, b2.y, r, g, b, 0.9f);
        push(a.x, b2.y, a.x, a.y, r, g, b, 0.9f);
    }
}

} // namespace df
