/*
 * Broforce, from NFH2Vita (MIT) — PS Vita loader.
 * Emulator build only: logs every GL call (arguments, GL errors) of the frames
 * named in ux0:data/broforce/gltrace.txt ("FIRST COUNT") and saves shader sources
 * to ux0:data/broforce/glsl/. Does nothing when that file is missing.
 */
#ifdef NFH2_VITA3K
#include <psp2/kernel/threadmgr.h>
#include "utils/gltrace.h"
#include "utils/logger.h"
#include "config.h"

#include <psp2/io/stat.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vitaGL.h>

#define MAX_THUNKS 256
#define THUNK_SIZE 32

static const char *g_name[MAX_THUNKS];
static uintptr_t g_real[MAX_THUNKS];
static int g_n, g_first = -1, g_count, g_on, g_test;

void gltrace_before_swap(void);
/* TEST = 3: at GL call number COUNT, hold the magenta clear (bisection aid). */
static void hold(const char *name) {
    static int calls;
    if (++calls != g_count) return;
    l_info("gl: hold before call %d (%s)", calls, name);
    g_test = 1;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (int i = 0; i < 900; i++) {
        gltrace_before_swap();
        vglSwapBuffers(GL_FALSE);
    }
}

__attribute__((used)) uintptr_t gltrace_call(int i, const uint32_t *r) {
    if (g_test == 3) hold(g_name[i]);
    if (g_on || (g_first >= 0 && !strncmp(g_name[i], "glCompressedTex", 15))) {
        GLenum e = glGetError();
        if (e) l_info("gl:    ^ GL error 0x%x", (unsigned) e);
        l_info("gl: %s(%x, %x, %x, %x | %x, %x, %x, %x, %x)", g_name[i], (unsigned) r[0], (unsigned) r[1], (unsigned) r[2],
               (unsigned) r[3], (unsigned) r[6], (unsigned) r[7], (unsigned) r[8], (unsigned) r[9], (unsigned) r[10]);
        if (!strncmp(g_name[i], "glUniform", 9) && strstr(g_name[i], "fv")) {
            const float *f = (const float *) (!strncmp(g_name[i], "glUniformMatrix", 15) ? r[3] : r[2]);
            int n = strstr(g_name[i], "4fv") ? (strstr(g_name[i], "Matrix") ? 16 : 4) : 1;
            for (int k = 0; k + 3 < n; k += 4)
                l_info("gl:      %.4f %.4f %.4f %.4f", (double) f[k], (double) f[k + 1], (double) f[k + 2], (double) f[k + 3]);
        }
    }
    return g_real[i];
}

__asm__(
    ".arm\n.balign 32\n.global gltrace_thunks\n.type gltrace_thunks, %function\ngltrace_thunks:\n"
    ".set i, 0\n.rept 256\n"
    "push {r0-r3, ip, lr}\nmov r0, #i\nmov r1, sp\nbl gltrace_call\n"
    "str r0, [sp, #16]\npop {r0-r3, ip, lr}\nbx ip\nnop\n.set i, i + 1\n.endr\n");
extern char gltrace_thunks[];

uintptr_t gltrace_wrap(const char *name, uintptr_t fn) {
    if (g_first == -1) {
        g_first = -2;
        FILE *f = fopen(DATA_PATH "gltrace.txt", "r");
        if (f) {
            if (fscanf(f, "%d %d %d", &g_first, &g_count, &g_test) < 2) g_first = -2;
            fclose(f);
        }
        g_on = g_first == 0;
    }
    if (g_first < 0 || strncmp(name, "gl", 2) || g_n >= MAX_THUNKS || !strcmp(name, "glGetError"))
        return fn;
    g_name[g_n] = name;
    g_real[g_n] = fn;
    return (uintptr_t) gltrace_thunks + THUNK_SIZE * g_n++;
}

/* TEST = 4: own quad (left half, green/red gradient) on a blue clear before the engine starts; 5: the same quad over each frame of
 * the game, nothing cleared; 6: like 5, with a vertex buffer and an index buffer, as Unity draws. */
static GLuint prog;
static void quad(int buffers) {
    static GLuint vb, ib;
    static const float v[] = {-1, -1, 0, 0, 0,  0, -1, 0, 1, 0,  0, 1, 0, 1, 1,  -1, 1, 0, 0, 1};
    static const uint16_t ix[] = {0, 1, 2, 0, 2, 3};
    if (!prog) {
        const char *vs = g_test == 8   /* 8: a matrix in a vec4 array, as Unity's shaders have */
            ? "#version 100\nuniform vec4 m[4]; attribute vec4 p; attribute vec2 t; varying vec2 u; void main() { gl_Position = m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3] * p.w; u = t; }"
            : "#version 100\nattribute vec4 p; attribute vec2 t; varying vec2 u; void main() { gl_Position = p; u = t; }";
        const char *fs = "#version 100\nprecision highp float; varying vec2 u; void main() { gl_FragColor = vec4(u, 0.0, 1.0); }";
        GLuint a = glCreateShader(GL_VERTEX_SHADER), b = glCreateShader(GL_FRAGMENT_SHADER);
        GLint ok = 0;
        glShaderSource(a, 1, &vs, NULL); glCompileShader(a);
        glShaderSource(b, 1, &fs, NULL); glCompileShader(b);
        prog = glCreateProgram();
        glAttachShader(prog, a); glAttachShader(prog, b);
        glBindAttribLocation(prog, 0, "p"); glBindAttribLocation(prog, 1, "t");
        glLinkProgram(prog);
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        l_info("gl: test quad program %u link=%d", (unsigned) prog, (int) ok);
        glGenBuffers(1, &vb); glGenBuffers(1, &ib);
        glBindBuffer(GL_ARRAY_BUFFER, vb); glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(ix), ix, GL_STATIC_DRAW);
    }
    glUseProgram(prog);
    static const float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (g_test == 8) glUniform4fv(glGetUniformLocation(prog, "m"), 4, id);
    glBindBuffer(GL_ARRAY_BUFFER, buffers ? vb : 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers ? ib : 0);
    const char *base = buffers ? NULL : (const char *) v;
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, base);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, base + 12);
    if (g_test != 7) glDisable(GL_DEPTH_TEST);   /* 7: keep the depth state the engine left */
    glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glDisable(GL_STENCIL_TEST); glDisable(GL_SCISSOR_TEST);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, buffers ? NULL : ix);
    GLenum e = glGetError();
    static int said;
    if (e && !said++) l_error("gl: test quad: GL error 0x%x", (unsigned) e);
}

/* Around the engine's draws to the screen. TEST = 10: own quad just before; 11: the engine's vertices with the own program;
 * 13: no depth test; 14: scissor switched on and off first; 15: a clear first. */
int gltrace_screen_draw(GLuint current) {
    static int said;
    if (g_test >= 10 && said < 3) { said++; l_info("gl: screen draw hook, test %d, thread %x", g_test, sceKernelGetThreadId()); }
    if (g_test == 29) { quad(1); vglSwapBuffers(GL_FALSE); return 0; }   /* 29: own quad, then swap at once */
    if (g_test == 10) { quad(1); glUseProgram(current); }
    if (g_test == 11) { if (!prog) quad(1); glUseProgram(prog); }
    if (g_test == 13) glDisable(GL_DEPTH_TEST);
    if (g_test == 14) { glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 960, 544); glDisable(GL_SCISSOR_TEST); }
    if (g_test == 15 || g_test == 16 || g_test == 18 || g_test == 20) { glClearColor(1.0f, 0.0f, 0.0f, 1.0f); glClear(GL_COLOR_BUFFER_BIT); }
    if (g_test == 23 || g_test == 26) quad(1);   /* 23: own quad instead of the engine's; 26: then clear at the swap */
    return g_test == 16 || g_test == 20 || g_test == 23 || g_test == 26 || g_test == 28 ? 0 : g_test == 18 ? 3 : -1;   /* 16: clear only, 18: clear and half of the engine's quad */
}

/* TEST = 1: magenta clear before each swap; does anything reach the screen? */
void gltrace_before_swap(void) {
    static int told;
    if (g_test >= 10 && told < 3) { told++; l_info("gl: swap, thread %x", sceKernelGetThreadId()); }
    if (g_test == 28) { quad(1); sceKernelDelayThread(30000); }   /* 28: does time alone lose the picture? */
    if ((g_test >= 5 && g_test <= 8) || g_test == 20) quad(g_test >= 6);   /* 20: red at the engine's draw, quad at the swap */
    if (g_test == 21) glDisable(GL_SCISSOR_TEST);   /* 21: only this, at the swap */
    if (g_test == 22) glFinish();
    if (g_test == 27) { glClearColor(1, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); }   /* 27: red clear at the swap */
    if (g_test != 1) return;
    glDisable(GL_SCISSOR_TEST);
    glClearColor(1.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

/* TEST = 2: only that clear, right after vitaGL starts, for ten seconds. */
void gltrace_init_test(void) {
    gltrace_wrap("", 0);
    if (g_test == 4)
        for (int i = 0; i < 900; i++) {
            glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            quad(0);
            vglSwapBuffers(GL_FALSE);
        }
    if (g_test != 2) return;
    g_test = 1;
    l_info("gl: clear test");
    for (int i = 0; i < 600; i++) {
        gltrace_before_swap();
        vglSwapBuffers(GL_FALSE);
    }
    g_test = 0;
}

void gltrace_frame(unsigned frame) {
    g_on = g_first >= 0 && frame >= (unsigned) g_first && frame < (unsigned) (g_first + g_count);
    if (g_on) l_info("gl: ===== frame %u =====", frame);
}

void gltrace_shader(unsigned id, const char *src) {
    if (g_first < 0) return;
    char p[128];
    sceIoMkdir(DATA_PATH "glsl", 0777);
    snprintf(p, sizeof(p), DATA_PATH "glsl/%u.glsl", id);
    FILE *f = fopen(p, "w");
    if (f) { fputs(src, f); fclose(f); }
}

/* Experiments: glsl_override/<id>.glsl replaces shader <id>. */
char *gltrace_shader_override(unsigned id) {
    if (g_first < 0) return NULL;
    char p[128];
    snprintf(p, sizeof(p), DATA_PATH "glsl_override/%u.glsl", id);
    FILE *f = fopen(p, "r");
    if (!f) return NULL;
    char *b = calloc(1, 16384);
    fread(b, 1, 16383, f);
    fclose(f);
    l_warn("gl: shader %u replaced from %s", id, p);
    return b;
}
#endif
