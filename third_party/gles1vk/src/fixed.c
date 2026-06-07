#include "gles1vk_internal.h"

static GLfloat fx(GLfixed v) {
    return (GLfloat)v / 65536.0f;
}

G1VK_EXPORT void glClearColorx(GLclampx red, GLclampx green, GLclampx blue, GLclampx alpha) {
    glClearColor(fx(red), fx(green), fx(blue), fx(alpha));
}

G1VK_EXPORT void glClearDepthx(GLclampx depth) {
    glClearDepthf(fx(depth));
}

G1VK_EXPORT void glAlphaFuncx(GLenum func, GLclampx ref) {
    glAlphaFunc(func, fx(ref));
}

G1VK_EXPORT void glTexParameterx(GLenum target, GLenum pname, GLfixed param) {
    /* For the parameter names implemented in this drop, param is an enum token or boolean. */
    glTexParameteri(target, pname, (GLint)param);
}

G1VK_EXPORT void glTexParameterxv(GLenum target, GLenum pname, const GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (pname == GL_TEXTURE_CROP_RECT_OES) {
        GLint iv[4];
        for (uint32_t i = 0u; i < 4u; ++i) {
            iv[i] = (GLint)params[i];
        }
        glTexParameteriv(target, pname, iv);
        return;
    }
    glTexParameterx(target, pname, params[0]);
}

G1VK_EXPORT void glTexEnvx(GLenum target, GLenum pname, GLfixed param) {
    if (pname == GL_RGB_SCALE || pname == GL_ALPHA_SCALE) {
        glTexEnvf(target, pname, fx(param));
    } else {
        /* Enum-valued texture-env parameters are passed as tokens. */
        glTexEnvi(target, pname, (GLint)param);
    }
}

G1VK_EXPORT void glLoadMatrixx(const GLfixed *m) {
    if (!m) {
        G1VK_Context *ctx = g1vk_get_context();
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    GLfloat f[16];
    for (uint32_t i = 0; i < 16u; ++i) {
        f[i] = fx(m[i]);
    }
    glLoadMatrixf(f);
}

G1VK_EXPORT void glMultMatrixx(const GLfixed *m) {
    if (!m) {
        G1VK_Context *ctx = g1vk_get_context();
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    GLfloat f[16];
    for (uint32_t i = 0; i < 16u; ++i) {
        f[i] = fx(m[i]);
    }
    glMultMatrixf(f);
}

G1VK_EXPORT void glTranslatex(GLfixed x, GLfixed y, GLfixed z) {
    glTranslatef(fx(x), fx(y), fx(z));
}

G1VK_EXPORT void glScalex(GLfixed x, GLfixed y, GLfixed z) {
    glScalef(fx(x), fx(y), fx(z));
}

G1VK_EXPORT void glRotatex(GLfixed angle, GLfixed x, GLfixed y, GLfixed z) {
    glRotatef(fx(angle), fx(x), fx(y), fx(z));
}

G1VK_EXPORT void glOrthox(GLfixed left, GLfixed right, GLfixed bottom, GLfixed top, GLfixed zNear, GLfixed zFar) {
    glOrthof(fx(left), fx(right), fx(bottom), fx(top), fx(zNear), fx(zFar));
}

G1VK_EXPORT void glFrustumx(GLfixed left, GLfixed right, GLfixed bottom, GLfixed top, GLfixed zNear, GLfixed zFar) {
    glFrustumf(fx(left), fx(right), fx(bottom), fx(top), fx(zNear), fx(zFar));
}

G1VK_EXPORT void glColor4x(GLfixed red, GLfixed green, GLfixed blue, GLfixed alpha) {
    glColor4f(fx(red), fx(green), fx(blue), fx(alpha));
}

G1VK_EXPORT void glDepthRangex(GLclampx zNear, GLclampx zFar) {
    glDepthRangef(fx(zNear), fx(zFar));
}
