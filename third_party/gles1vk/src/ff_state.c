#include "gles1vk_internal.h"

#include <math.h>
#include <string.h>

static GLfloat clamp01(GLfloat v) {
    if (v < 0.0f) { return 0.0f; }
    if (v > 1.0f) { return 1.0f; }
    return v;
}

static GLfloat fx(GLfixed v) {
    return (GLfloat)v / 65536.0f;
}

static bool light_index(GLenum light, uint32_t *idx) {
    if (light >= GL_LIGHT0 && light < GL_LIGHT0 + G1VK_MAX_LIGHTS) {
        *idx = (uint32_t)(light - GL_LIGHT0);
        return true;
    }
    return false;
}

static void copy4(GLfloat dst[4], const GLfloat *src) {
    dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = src[3];
}

G1VK_EXPORT void glColor4ub(GLubyte red, GLubyte green, GLubyte blue, GLubyte alpha) {
    glColor4f((GLfloat)red / 255.0f, (GLfloat)green / 255.0f, (GLfloat)blue / 255.0f, (GLfloat)alpha / 255.0f);
}

G1VK_EXPORT void glNormal3f(GLfloat nx, GLfloat ny, GLfloat nz) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    ctx->current_normal[0] = nx;
    ctx->current_normal[1] = ny;
    ctx->current_normal[2] = nz;
}

G1VK_EXPORT void glNormal3x(GLfixed nx, GLfixed ny, GLfixed nz) {
    glNormal3f(fx(nx), fx(ny), fx(nz));
}

G1VK_EXPORT void glPointSize(GLfloat size) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (size <= 0.0f || !isfinite(size)) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->point_size = size;
}

G1VK_EXPORT void glPointSizex(GLfixed size) {
    glPointSize(fx(size));
}

G1VK_EXPORT void glLineWidth(GLfloat width) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (width <= 0.0f || !isfinite(width)) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->line_width = width;
}

G1VK_EXPORT void glLineWidthx(GLfixed width) {
    glLineWidth(fx(width));
}

G1VK_EXPORT void glLightfv(GLenum light, GLenum pname, const GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    uint32_t idx = 0u;
    if (!light_index(light, &idx)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    G1VK_Light *l = &ctx->lights[idx];
    switch (pname) {
        case GL_AMBIENT: copy4(l->ambient, params); break;
        case GL_DIFFUSE: copy4(l->diffuse, params); break;
        case GL_SPECULAR: copy4(l->specular, params); break;
        case GL_POSITION: copy4(l->position, params); break;
        case GL_SPOT_DIRECTION:
            l->spot_direction[0] = params[0];
            l->spot_direction[1] = params[1];
            l->spot_direction[2] = params[2];
            break;
        case GL_SPOT_EXPONENT:
            if (params[0] < 0.0f || params[0] > 128.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            l->spot_exponent = params[0];
            break;
        case GL_SPOT_CUTOFF:
            if ((params[0] < 0.0f || params[0] > 90.0f) && params[0] != 180.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            l->spot_cutoff = params[0];
            break;
        case GL_CONSTANT_ATTENUATION:
            if (params[0] < 0.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            l->constant_attenuation = params[0];
            break;
        case GL_LINEAR_ATTENUATION:
            if (params[0] < 0.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            l->linear_attenuation = params[0];
            break;
        case GL_QUADRATIC_ATTENUATION:
            if (params[0] < 0.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            l->quadratic_attenuation = params[0];
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glLightf(GLenum light, GLenum pname, GLfloat param) {
    GLfloat v[4] = {param, 0.0f, 0.0f, 1.0f};
    switch (pname) {
        case GL_SPOT_EXPONENT:
        case GL_SPOT_CUTOFF:
        case GL_CONSTANT_ATTENUATION:
        case GL_LINEAR_ATTENUATION:
        case GL_QUADRATIC_ATTENUATION:
            glLightfv(light, pname, v);
            break;
        default: {
            G1VK_Context *ctx = g1vk_get_context();
            if (ctx) { g1vk_set_error(ctx, GL_INVALID_ENUM); }
            break;
        }
    }
}

G1VK_EXPORT void glLightx(GLenum light, GLenum pname, GLfixed param) {
    glLightf(light, pname, fx(param));
}

G1VK_EXPORT void glLightxv(GLenum light, GLenum pname, const GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    uint32_t n = 1u;
    switch (pname) {
        case GL_AMBIENT:
        case GL_DIFFUSE:
        case GL_SPECULAR:
        case GL_POSITION: n = 4u; break;
        case GL_SPOT_DIRECTION: n = 3u; break;
        default: n = 1u; break;
    }
    for (uint32_t i = 0u; i < n; ++i) { f[i] = fx(params[i]); }
    glLightfv(light, pname, f);
}

G1VK_EXPORT void glLightModelfv(GLenum pname, const GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    switch (pname) {
        case GL_LIGHT_MODEL_AMBIENT:
            copy4(ctx->light_model_ambient, params);
            break;
        case GL_LIGHT_MODEL_TWO_SIDE:
            ctx->light_model_two_side = params[0] != 0.0f;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glLightModelf(GLenum pname, GLfloat param) {
    GLfloat v[4] = {param, 0.0f, 0.0f, 1.0f};
    glLightModelfv(pname, v);
}

G1VK_EXPORT void glLightModelx(GLenum pname, GLfixed param) {
    glLightModelf(pname, fx(param));
}

G1VK_EXPORT void glLightModelxv(GLenum pname, const GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    GLfloat f[4] = {fx(params[0]), 0.0f, 0.0f, 1.0f};
    if (pname == GL_LIGHT_MODEL_AMBIENT) {
        for (uint32_t i = 0u; i < 4u; ++i) { f[i] = fx(params[i]); }
    }
    glLightModelfv(pname, f);
}

static void set_material(G1VK_Material *mat, GLenum pname, const GLfloat *params, G1VK_Context *ctx) {
    switch (pname) {
        case GL_AMBIENT: copy4(mat->ambient, params); break;
        case GL_DIFFUSE: copy4(mat->diffuse, params); break;
        case GL_AMBIENT_AND_DIFFUSE:
            copy4(mat->ambient, params);
            copy4(mat->diffuse, params);
            break;
        case GL_SPECULAR: copy4(mat->specular, params); break;
        case GL_EMISSION: copy4(mat->emission, params); break;
        case GL_SHININESS:
            if (params[0] < 0.0f || params[0] > 128.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            mat->shininess = params[0];
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glMaterialfv(GLenum face, GLenum pname, const GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (face == GL_FRONT || face == GL_FRONT_AND_BACK) { set_material(&ctx->material_front, pname, params, ctx); }
    if (face == GL_BACK || face == GL_FRONT_AND_BACK) { set_material(&ctx->material_back, pname, params, ctx); }
}

G1VK_EXPORT void glMaterialf(GLenum face, GLenum pname, GLfloat param) {
    GLfloat v[4] = {param, 0.0f, 0.0f, 1.0f};
    if (pname == GL_SHININESS) {
        glMaterialfv(face, pname, v);
    } else {
        G1VK_Context *ctx = g1vk_get_context();
        if (ctx) { g1vk_set_error(ctx, GL_INVALID_ENUM); }
    }
}

G1VK_EXPORT void glMaterialx(GLenum face, GLenum pname, GLfixed param) {
    glMaterialf(face, pname, fx(param));
}

G1VK_EXPORT void glMaterialxv(GLenum face, GLenum pname, const GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    uint32_t n = (pname == GL_SHININESS) ? 1u : 4u;
    for (uint32_t i = 0u; i < n; ++i) { f[i] = fx(params[i]); }
    glMaterialfv(face, pname, f);
}

G1VK_EXPORT void glFogfv(GLenum pname, const GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    switch (pname) {
        case GL_FOG_MODE:
            if ((GLenum)((GLint)params[0]) != GL_LINEAR && (GLenum)((GLint)params[0]) != GL_EXP && (GLenum)((GLint)params[0]) != GL_EXP2) {
                g1vk_set_error(ctx, GL_INVALID_ENUM);
                return;
            }
            ctx->fog.mode = (GLenum)((GLint)params[0]);
            break;
        case GL_FOG_DENSITY:
            if (params[0] < 0.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            ctx->fog.density = params[0];
            break;
        case GL_FOG_START:
            ctx->fog.start = params[0];
            break;
        case GL_FOG_END:
            ctx->fog.end = params[0];
            break;
        case GL_FOG_COLOR:
            ctx->fog.color[0] = clamp01(params[0]);
            ctx->fog.color[1] = clamp01(params[1]);
            ctx->fog.color[2] = clamp01(params[2]);
            ctx->fog.color[3] = clamp01(params[3]);
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glFogf(GLenum pname, GLfloat param) {
    GLfloat v[4] = {param, 0.0f, 0.0f, 1.0f};
    glFogfv(pname, v);
}

G1VK_EXPORT void glFogx(GLenum pname, GLfixed param) {
    if (pname == GL_FOG_MODE) {
        glFogf(pname, (GLfloat)param);
    } else {
        glFogf(pname, fx(param));
    }
}

G1VK_EXPORT void glFogxv(GLenum pname, const GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    if (pname == GL_FOG_COLOR) {
        for (uint32_t i = 0u; i < 4u; ++i) { f[i] = fx(params[i]); }
    } else if (pname == GL_FOG_MODE) {
        f[0] = (GLfloat)params[0];
    } else {
        f[0] = fx(params[0]);
    }
    glFogfv(pname, f);
}

static bool clip_plane_index(GLenum plane, uint32_t *idx) {
    if (plane >= GL_CLIP_PLANE0 && plane < GL_CLIP_PLANE0 + G1VK_MAX_CLIP_PLANES) {
        if (idx) { *idx = (uint32_t)(plane - GL_CLIP_PLANE0); }
        return true;
    }
    return false;
}

static bool mat4_inverse(const GLfloat m[16], GLfloat inv_out[16]) {
    GLfloat inv[16];

    inv[0] = m[5]  * m[10] * m[15] -
             m[5]  * m[11] * m[14] -
             m[9]  * m[6]  * m[15] +
             m[9]  * m[7]  * m[14] +
             m[13] * m[6]  * m[11] -
             m[13] * m[7]  * m[10];

    inv[4] = -m[4]  * m[10] * m[15] +
              m[4]  * m[11] * m[14] +
              m[8]  * m[6]  * m[15] -
              m[8]  * m[7]  * m[14] -
              m[12] * m[6]  * m[11] +
              m[12] * m[7]  * m[10];

    inv[8] = m[4]  * m[9] * m[15] -
             m[4]  * m[11] * m[13] -
             m[8]  * m[5] * m[15] +
             m[8]  * m[7] * m[13] +
             m[12] * m[5] * m[11] -
             m[12] * m[7] * m[9];

    inv[12] = -m[4]  * m[9] * m[14] +
               m[4]  * m[10] * m[13] +
               m[8]  * m[5] * m[14] -
               m[8]  * m[6] * m[13] -
               m[12] * m[5] * m[10] +
               m[12] * m[6] * m[9];

    inv[1] = -m[1]  * m[10] * m[15] +
              m[1]  * m[11] * m[14] +
              m[9]  * m[2] * m[15] -
              m[9]  * m[3] * m[14] -
              m[13] * m[2] * m[11] +
              m[13] * m[3] * m[10];

    inv[5] = m[0]  * m[10] * m[15] -
             m[0]  * m[11] * m[14] -
             m[8]  * m[2] * m[15] +
             m[8]  * m[3] * m[14] +
             m[12] * m[2] * m[11] -
             m[12] * m[3] * m[10];

    inv[9] = -m[0]  * m[9] * m[15] +
              m[0]  * m[11] * m[13] +
              m[8]  * m[1] * m[15] -
              m[8]  * m[3] * m[13] -
              m[12] * m[1] * m[11] +
              m[12] * m[3] * m[9];

    inv[13] = m[0]  * m[9] * m[14] -
              m[0]  * m[10] * m[13] -
              m[8]  * m[1] * m[14] +
              m[8]  * m[2] * m[13] +
              m[12] * m[1] * m[10] -
              m[12] * m[2] * m[9];

    inv[2] = m[1]  * m[6] * m[15] -
             m[1]  * m[7] * m[14] -
             m[5]  * m[2] * m[15] +
             m[5]  * m[3] * m[14] +
             m[13] * m[2] * m[7] -
             m[13] * m[3] * m[6];

    inv[6] = -m[0]  * m[6] * m[15] +
              m[0]  * m[7] * m[14] +
              m[4]  * m[2] * m[15] -
              m[4]  * m[3] * m[14] -
              m[12] * m[2] * m[7] +
              m[12] * m[3] * m[6];

    inv[10] = m[0]  * m[5] * m[15] -
              m[0]  * m[7] * m[13] -
              m[4]  * m[1] * m[15] +
              m[4]  * m[3] * m[13] +
              m[12] * m[1] * m[7] -
              m[12] * m[3] * m[5];

    inv[14] = -m[0]  * m[5] * m[14] +
               m[0]  * m[6] * m[13] +
               m[4]  * m[1] * m[14] -
               m[4]  * m[2] * m[13] -
               m[12] * m[1] * m[6] +
               m[12] * m[2] * m[5];

    inv[3] = -m[1] * m[6] * m[11] +
              m[1] * m[7] * m[10] +
              m[5] * m[2] * m[11] -
              m[5] * m[3] * m[10] -
              m[9] * m[2] * m[7] +
              m[9] * m[3] * m[6];

    inv[7] = m[0] * m[6] * m[11] -
             m[0] * m[7] * m[10] -
             m[4] * m[2] * m[11] +
             m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] -
             m[8] * m[3] * m[6];

    inv[11] = -m[0] * m[5] * m[11] +
               m[0] * m[7] * m[9] +
               m[4] * m[1] * m[11] -
               m[4] * m[3] * m[9] -
               m[8] * m[1] * m[7] +
               m[8] * m[3] * m[5];

    inv[15] = m[0] * m[5] * m[10] -
              m[0] * m[6] * m[9] -
              m[4] * m[1] * m[10] +
              m[4] * m[2] * m[9] +
              m[8] * m[1] * m[6] -
              m[8] * m[2] * m[5];

    GLfloat det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (fabsf(det) <= 1.0e-20f || !isfinite(det)) {
        return false;
    }
    det = 1.0f / det;
    for (uint32_t i = 0u; i < 16u; ++i) {
        inv_out[i] = inv[i] * det;
    }
    return true;
}

G1VK_EXPORT void glClipPlanef(GLenum plane, const GLfloat *equation) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!equation) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    uint32_t idx = 0u;
    if (!clip_plane_index(plane, &idx)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }

    GLfloat inv_mv[16];
    const GLfloat *mv = ctx->modelview.data[ctx->modelview.depth - 1u];
    if (!mat4_inverse(mv, inv_mv)) {
        memcpy(ctx->clip_planes[idx].equation, equation, 4u * sizeof(GLfloat));
        return;
    }

    GLfloat transformed[4];
    for (uint32_t row = 0u; row < 4u; ++row) {
        transformed[row] = inv_mv[row * 4u + 0u] * equation[0] +
                           inv_mv[row * 4u + 1u] * equation[1] +
                           inv_mv[row * 4u + 2u] * equation[2] +
                           inv_mv[row * 4u + 3u] * equation[3];
    }
    memcpy(ctx->clip_planes[idx].equation, transformed, sizeof(transformed));
}

G1VK_EXPORT void glClipPlanex(GLenum plane, const GLfixed *equation) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!equation) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    GLfloat f[4];
    for (uint32_t i = 0u; i < 4u; ++i) { f[i] = fx(equation[i]); }
    glClipPlanef(plane, f);
}

G1VK_EXPORT void glGetClipPlanef(GLenum plane, GLfloat *equation) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!equation) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    uint32_t idx = 0u;
    if (!clip_plane_index(plane, &idx)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    memcpy(equation, ctx->clip_planes[idx].equation, 4u * sizeof(GLfloat));
}

G1VK_EXPORT void glGetClipPlanex(GLenum plane, GLfixed *equation) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!equation) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    GLfloat f[4];
    glGetClipPlanef(plane, f);
    for (uint32_t i = 0u; i < 4u; ++i) { equation[i] = (GLfixed)(f[i] * 65536.0f); }
}

static GLfixed float_to_fixed_get(GLfloat v) {
    if (v >= 32767.99998f) { return 0x7fffffff; }
    if (v <= -32768.0f) { return (GLfixed)0x80000000u; }
    return (GLfixed)(v * 65536.0f);
}

static uint32_t get_vector_count(GLenum pname) {
    switch (pname) {
        case GL_MODELVIEW_MATRIX:
        case GL_PROJECTION_MATRIX:
        case GL_TEXTURE_MATRIX:
            return 16u;
        case GL_VIEWPORT:
        case GL_SCISSOR_BOX:
        case GL_COLOR_CLEAR_VALUE:
        case GL_COLOR_WRITEMASK:
        case GL_CURRENT_COLOR:
        case GL_FOG_COLOR:
            return 4u;
        case GL_CURRENT_NORMAL:
            return 3u;
        case GL_DEPTH_RANGE:
            return 2u;
        default:
            return 1u;
    }
}

G1VK_EXPORT void glGetFixedv(GLenum pname, GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    uint32_t n = get_vector_count(pname);
    switch (pname) {
        case GL_COLOR_CLEAR_VALUE:
        case GL_DEPTH_CLEAR_VALUE:
        case GL_DEPTH_RANGE:
        case GL_CURRENT_COLOR:
        case GL_CURRENT_NORMAL:
        case GL_POINT_SIZE:
        case GL_LINE_WIDTH:
        case GL_FOG_DENSITY:
        case GL_FOG_START:
        case GL_FOG_END:
        case GL_FOG_COLOR:
        case GL_ALPHA_REF:
        case GL_POLYGON_OFFSET_FACTOR:
        case GL_POLYGON_OFFSET_UNITS:
        case GL_MODELVIEW_MATRIX:
        case GL_PROJECTION_MATRIX:
        case GL_TEXTURE_MATRIX:
        case GL_VIEWPORT: {
            GLfloat f[16];
            glGetFloatv(pname, f);
            for (uint32_t i = 0u; i < n; ++i) { params[i] = float_to_fixed_get(f[i]); }
            break;
        }
        case GL_DEPTH_WRITEMASK:
        case GL_COLOR_WRITEMASK: {
            GLboolean b[4];
            glGetBooleanv(pname, b);
            for (uint32_t i = 0u; i < n; ++i) { params[i] = b[i] ? 0x10000 : 0; }
            break;
        }
        default: {
            GLint i[16];
            glGetIntegerv(pname, i);
            for (uint32_t k = 0u; k < n; ++k) { params[k] = (GLfixed)(i[k] << 16); }
            break;
        }
    }
}

G1VK_EXPORT void glGetLightfv(GLenum light, GLenum pname, GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    uint32_t idx = 0u;
    if (!light_index(light, &idx)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    const G1VK_Light *l = &ctx->lights[idx];
    switch (pname) {
        case GL_AMBIENT: copy4(params, l->ambient); break;
        case GL_DIFFUSE: copy4(params, l->diffuse); break;
        case GL_SPECULAR: copy4(params, l->specular); break;
        case GL_POSITION: copy4(params, l->position); break;
        case GL_SPOT_DIRECTION:
            params[0] = l->spot_direction[0];
            params[1] = l->spot_direction[1];
            params[2] = l->spot_direction[2];
            break;
        case GL_SPOT_EXPONENT: params[0] = l->spot_exponent; break;
        case GL_SPOT_CUTOFF: params[0] = l->spot_cutoff; break;
        case GL_CONSTANT_ATTENUATION: params[0] = l->constant_attenuation; break;
        case GL_LINEAR_ATTENUATION: params[0] = l->linear_attenuation; break;
        case GL_QUADRATIC_ATTENUATION: params[0] = l->quadratic_attenuation; break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glGetLightxv(GLenum light, GLenum pname, GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    glGetLightfv(light, pname, f);
    uint32_t n = (pname == GL_AMBIENT || pname == GL_DIFFUSE || pname == GL_SPECULAR || pname == GL_POSITION) ? 4u :
                 (pname == GL_SPOT_DIRECTION ? 3u : 1u);
    for (uint32_t i = 0u; i < n; ++i) { params[i] = float_to_fixed_get(f[i]); }
}

G1VK_EXPORT void glGetMaterialfv(GLenum face, GLenum pname, GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    const G1VK_Material *mat = NULL;
    if (face == GL_FRONT || face == GL_FRONT_AND_BACK) {
        mat = &ctx->material_front;
    } else if (face == GL_BACK) {
        mat = &ctx->material_back;
    } else {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    switch (pname) {
        case GL_AMBIENT: copy4(params, mat->ambient); break;
        case GL_DIFFUSE: copy4(params, mat->diffuse); break;
        case GL_SPECULAR: copy4(params, mat->specular); break;
        case GL_EMISSION: copy4(params, mat->emission); break;
        case GL_SHININESS: params[0] = mat->shininess; break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glGetMaterialxv(GLenum face, GLenum pname, GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    glGetMaterialfv(face, pname, f);
    uint32_t n = (pname == GL_SHININESS) ? 1u : 4u;
    for (uint32_t i = 0u; i < n; ++i) { params[i] = float_to_fixed_get(f[i]); }
}
