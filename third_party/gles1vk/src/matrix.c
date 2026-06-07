#include "gles1vk_internal.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

void g1vk_matrix_identity(GLfloat m[16]) {
    memset(m, 0, 16u * sizeof(GLfloat));
    m[0] = 1.0f;
    m[5] = 1.0f;
    m[10] = 1.0f;
    m[15] = 1.0f;
}

void g1vk_matrix_multiply(GLfloat out[16], const GLfloat a[16], const GLfloat b[16]) {
    GLfloat r[16];
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    memcpy(out, r, sizeof(r));
}

void g1vk_matrix_translate(GLfloat out[16], GLfloat x, GLfloat y, GLfloat z) {
    g1vk_matrix_identity(out);
    out[12] = x;
    out[13] = y;
    out[14] = z;
}

void g1vk_matrix_scale(GLfloat out[16], GLfloat x, GLfloat y, GLfloat z) {
    g1vk_matrix_identity(out);
    out[0] = x;
    out[5] = y;
    out[10] = z;
}

void g1vk_matrix_rotate(GLfloat out[16], GLfloat angle_deg, GLfloat x, GLfloat y, GLfloat z) {
    GLfloat len = sqrtf(x * x + y * y + z * z);
    g1vk_matrix_identity(out);
    if (len <= 0.0f) {
        return;
    }
    x /= len;
    y /= len;
    z /= len;
    GLfloat rad = angle_deg * (GLfloat)(M_PI / 180.0);
    GLfloat c = cosf(rad);
    GLfloat s = sinf(rad);
    GLfloat omc = 1.0f - c;

    out[0] = x * x * omc + c;
    out[1] = y * x * omc + z * s;
    out[2] = x * z * omc - y * s;

    out[4] = x * y * omc - z * s;
    out[5] = y * y * omc + c;
    out[6] = y * z * omc + x * s;

    out[8] = x * z * omc + y * s;
    out[9] = y * z * omc - x * s;
    out[10] = z * z * omc + c;
}

void g1vk_matrix_ortho(GLfloat out[16], GLfloat left, GLfloat right, GLfloat bottom, GLfloat top, GLfloat z_near, GLfloat z_far) {
    g1vk_matrix_identity(out);
    out[0] = 2.0f / (right - left);
    out[5] = 2.0f / (top - bottom);
    out[10] = -2.0f / (z_far - z_near);
    out[12] = -(right + left) / (right - left);
    out[13] = -(top + bottom) / (top - bottom);
    out[14] = -(z_far + z_near) / (z_far - z_near);
}

void g1vk_matrix_frustum(GLfloat out[16], GLfloat left, GLfloat right, GLfloat bottom, GLfloat top, GLfloat z_near, GLfloat z_far) {
    memset(out, 0, 16u * sizeof(GLfloat));
    out[0] = (2.0f * z_near) / (right - left);
    out[5] = (2.0f * z_near) / (top - bottom);
    out[8] = (right + left) / (right - left);
    out[9] = (top + bottom) / (top - bottom);
    out[10] = -(z_far + z_near) / (z_far - z_near);
    out[11] = -1.0f;
    out[14] = -(2.0f * z_far * z_near) / (z_far - z_near);
}

G1VK_MatrixStack *g1vk_current_matrix_stack(G1VK_Context *ctx) {
    if (!ctx) {
        return NULL;
    }
    switch (ctx->matrix_mode) {
        case GL_MODELVIEW:
            return &ctx->modelview;
        case GL_PROJECTION:
            return &ctx->projection;
        case GL_TEXTURE:
            return &ctx->texture[ctx->active_texture];
        default:
            return NULL;
    }
}

static void multiply_current(GLfloat m[16]) {
    G1VK_Context *ctx = g1vk_get_context();
    G1VK_MatrixStack *stack = g1vk_current_matrix_stack(ctx);
    if (!ctx || !stack || stack->depth == 0) {
        return;
    }
    g1vk_matrix_multiply(stack->data[stack->depth - 1u], stack->data[stack->depth - 1u], m);
}

G1VK_EXPORT void glMatrixMode(GLenum mode) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (mode != GL_MODELVIEW && mode != GL_PROJECTION && mode != GL_TEXTURE) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->matrix_mode = mode;
}

G1VK_EXPORT void glLoadIdentity(void) {
    G1VK_Context *ctx = g1vk_get_context();
    G1VK_MatrixStack *stack = g1vk_current_matrix_stack(ctx);
    if (!ctx || !stack || stack->depth == 0) {
        return;
    }
    g1vk_matrix_identity(stack->data[stack->depth - 1u]);
}

G1VK_EXPORT void glPushMatrix(void) {
    G1VK_Context *ctx = g1vk_get_context();
    G1VK_MatrixStack *stack = g1vk_current_matrix_stack(ctx);
    if (!ctx || !stack) {
        return;
    }
    if (stack->depth >= G1VK_MATRIX_STACK_MAX) {
        g1vk_set_error(ctx, GL_STACK_OVERFLOW);
        return;
    }
    memcpy(stack->data[stack->depth], stack->data[stack->depth - 1u], 16u * sizeof(GLfloat));
    stack->depth++;
}

G1VK_EXPORT void glPopMatrix(void) {
    G1VK_Context *ctx = g1vk_get_context();
    G1VK_MatrixStack *stack = g1vk_current_matrix_stack(ctx);
    if (!ctx || !stack) {
        return;
    }
    if (stack->depth <= 1u) {
        g1vk_set_error(ctx, GL_STACK_UNDERFLOW);
        return;
    }
    stack->depth--;
}

G1VK_EXPORT void glLoadMatrixf(const GLfloat *m) {
    G1VK_Context *ctx = g1vk_get_context();
    G1VK_MatrixStack *stack = g1vk_current_matrix_stack(ctx);
    if (!ctx || !stack || stack->depth == 0) {
        return;
    }
    if (!m) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    memcpy(stack->data[stack->depth - 1u], m, 16u * sizeof(GLfloat));
}

G1VK_EXPORT void glMultMatrixf(const GLfloat *m) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!m) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    GLfloat tmp[16];
    memcpy(tmp, m, sizeof(tmp));
    multiply_current(tmp);
}

G1VK_EXPORT void glTranslatef(GLfloat x, GLfloat y, GLfloat z) {
    GLfloat m[16];
    g1vk_matrix_translate(m, x, y, z);
    multiply_current(m);
}

G1VK_EXPORT void glScalef(GLfloat x, GLfloat y, GLfloat z) {
    GLfloat m[16];
    g1vk_matrix_scale(m, x, y, z);
    multiply_current(m);
}

G1VK_EXPORT void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z) {
    GLfloat m[16];
    g1vk_matrix_rotate(m, angle, x, y, z);
    multiply_current(m);
}

G1VK_EXPORT void glOrthof(GLfloat left, GLfloat right, GLfloat bottom, GLfloat top, GLfloat zNear, GLfloat zFar) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (left == right || bottom == top || zNear == zFar) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    GLfloat m[16];
    g1vk_matrix_ortho(m, left, right, bottom, top, zNear, zFar);
    multiply_current(m);
}

G1VK_EXPORT void glFrustumf(GLfloat left, GLfloat right, GLfloat bottom, GLfloat top, GLfloat zNear, GLfloat zFar) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (left == right || bottom == top || zNear <= 0.0f || zFar <= 0.0f || zNear == zFar) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    GLfloat m[16];
    g1vk_matrix_frustum(m, left, right, bottom, top, zNear, zFar);
    multiply_current(m);
}
