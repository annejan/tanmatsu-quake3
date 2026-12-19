// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// GLimp_*, in place of code/sdl/sdl_glimp.c and sdl_gamma.c: the renderer's
// GL functions come from components/softgl.

#include "../ioq3/code/renderergl1/tr_local.h"
#include "softgl.h"

int qglMajorVersion = 1, qglMinorVersion = 1;
int qglesMajorVersion = 0, qglesMinorVersion = 0;

void (APIENTRYP qglActiveTextureARB)(GLenum texture);
void (APIENTRYP qglClientActiveTextureARB)(GLenum texture);
void (APIENTRYP qglMultiTexCoord2fARB)(GLenum target, GLfloat s, GLfloat t);
void (APIENTRYP qglLockArraysEXT)(GLint first, GLsizei count);
void (APIENTRYP qglUnlockArraysEXT)(void);

#define GLE(ret, name, ...) name##proc* qgl##name;
QGL_1_1_PROCS;
QGL_1_1_FIXED_FUNCTION_PROCS;
QGL_DESKTOP_1_1_PROCS;
QGL_DESKTOP_1_1_FIXED_FUNCTION_PROCS;
QGL_3_0_PROCS;
#undef GLE

// The platform's window for the input code, NULL on the badge.
void* q3_plat_window(void);

void GLimp_Init(qboolean fixedFunction) {
    const int w = SGL_MAX_W, h = SGL_MAX_H;
    (void)fixedFunction;
    if (!sgl_init(w, h)) {
        ri.Error(ERR_FATAL, "GLimp_Init: no memory for the software GL");
    }
#define GLE(ret, name, ...)                     \
    qgl##name = (name##proc*)sgl_proc("gl" #name);
    QGL_1_1_PROCS;
    QGL_1_1_FIXED_FUNCTION_PROCS;
    QGL_DESKTOP_1_1_PROCS;
    QGL_DESKTOP_1_1_FIXED_FUNCTION_PROCS;
#undef GLE
    qglGetStringi             = NULL;
    qglActiveTextureARB       = sgl_proc("glActiveTextureARB");
    qglClientActiveTextureARB = sgl_proc("glClientActiveTextureARB");
    qglMultiTexCoord2fARB     = sgl_proc("glMultiTexCoord2fARB");
    qglLockArraysEXT          = sgl_proc("glLockArraysEXT");
    qglUnlockArraysEXT        = sgl_proc("glUnlockArraysEXT");

    glConfig.vidWidth               = w;
    glConfig.vidHeight              = h;
    glConfig.windowAspect           = (float)w / h;
    glConfig.isFullscreen           = qtrue;
    glConfig.colorBits              = 16;
    glConfig.depthBits              = 16;
    glConfig.stencilBits            = 0;
    glConfig.displayFrequency       = 60;
    glConfig.driverType             = GLDRV_ICD;
    glConfig.hardwareType           = GLHW_GENERIC;
    glConfig.deviceSupportsGamma    = qfalse;
    glConfig.textureCompression     = TC_NONE;
    glConfig.textureEnvAddAvailable = qtrue;
    glConfig.numTextureUnits        = 2;
    Q_strncpyz(glConfig.vendor_string, (const char*)qglGetString(GL_VENDOR), sizeof(glConfig.vendor_string));
    Q_strncpyz(glConfig.renderer_string, (const char*)qglGetString(GL_RENDERER), sizeof(glConfig.renderer_string));
    Q_strncpyz(glConfig.version_string, (const char*)qglGetString(GL_VERSION), sizeof(glConfig.version_string));
    glConfig.extensions_string[0] = '\0';
    ri.Cvar_Get("r_availableModes", "", CVAR_ROM);
    ri.IN_Init(q3_plat_window());
}

void GLimp_Shutdown(void) {
    ri.IN_Shutdown();
    sgl_shutdown();
}
void GLimp_EndFrame(void) { sgl_swap(); }
void GLimp_LogComment(char* comment) { (void)comment; }
void GLimp_Minimize(void) {}
void GLimp_SetGamma(unsigned char red[256], unsigned char green[256], unsigned char blue[256]) {
    (void)red, (void)green, (void)blue;
}
