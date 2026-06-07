#include "gles1vk_internal.h"

#include <string.h>

static GLfloat fx(GLfixed v) {
    return (GLfloat)v / 65536.0f;
}

static GLfixed to_fx(GLfloat v) {
    if (v > 32767.0f) {
        return 0x7fffffff;
    }
    if (v < -32768.0f) {
        return (GLfixed)0x80000000u;
    }
    return (GLfixed)(v * 65536.0f);
}

static GLfloat clamp01_local(GLfloat v) {
    if (v < 0.0f) { return 0.0f; }
    if (v > 1.0f) { return 1.0f; }
    return v;
}

static bool valid_hint_mode(GLenum mode) {
    return mode == GL_DONT_CARE || mode == GL_FASTEST || mode == GL_NICEST;
}

G1VK_EXPORT void glHint(GLenum target, GLenum mode) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!valid_hint_mode(mode)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    switch (target) {
        case GL_PERSPECTIVE_CORRECTION_HINT: ctx->hint_perspective_correction = mode; break;
        case GL_POINT_SMOOTH_HINT: ctx->hint_point_smooth = mode; break;
        case GL_LINE_SMOOTH_HINT: ctx->hint_line_smooth = mode; break;
        case GL_FOG_HINT: ctx->hint_fog = mode; break;
        case GL_GENERATE_MIPMAP_HINT: ctx->hint_generate_mipmap = mode; break;
        default: g1vk_set_error(ctx, GL_INVALID_ENUM); break;
    }
}

static bool valid_logic_op(GLenum op) {
    switch (op) {
        case GL_CLEAR: case GL_SET: case GL_COPY: case GL_COPY_INVERTED:
        case GL_NOOP: case GL_AND: case GL_NAND: case GL_OR: case GL_NOR:
        case GL_XOR: case GL_EQUIV: case GL_AND_REVERSE: case GL_AND_INVERTED:
        case GL_OR_REVERSE: case GL_OR_INVERTED:
            return true;
        default:
            return false;
    }
}

G1VK_EXPORT void glLogicOp(GLenum opcode) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!valid_logic_op(opcode)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->logic_op_mode = opcode;
}

G1VK_EXPORT void glSampleCoverage(GLclampf value, GLboolean invert) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    ctx->sample_coverage_value = clamp01_local(value);
    ctx->sample_coverage_invert = invert ? GL_TRUE : GL_FALSE;
}

G1VK_EXPORT void glSampleCoveragex(GLclampx value, GLboolean invert) {
    glSampleCoverage(fx(value), invert);
}

G1VK_EXPORT void glPolygonOffsetx(GLfixed factor, GLfixed units) {
    glPolygonOffset(fx(factor), fx(units));
}

G1VK_EXPORT void glPointParameterf(GLenum pname, GLfloat param) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    switch (pname) {
        case GL_POINT_SIZE_MIN:
            if (param < 0.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            ctx->point_size_min = param;
            break;
        case GL_POINT_SIZE_MAX:
            if (param < 0.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            ctx->point_size_max = param;
            break;
        case GL_POINT_FADE_THRESHOLD_SIZE:
            if (param < 0.0f) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
            ctx->point_fade_threshold_size = param;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glPointParameterfv(GLenum pname, const GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_POINT_DISTANCE_ATTENUATION) {
        if (!ctx) { return; }
        if (params[0] < 0.0f || params[1] < 0.0f || params[2] < 0.0f) {
            g1vk_set_error(ctx, GL_INVALID_VALUE);
            return;
        }
        memcpy(ctx->point_distance_attenuation, params, 3u * sizeof(GLfloat));
        return;
    }
    glPointParameterf(pname, params[0]);
}

G1VK_EXPORT void glPointParameterx(GLenum pname, GLfixed param) {
    glPointParameterf(pname, fx(param));
}

G1VK_EXPORT void glPointParameterxv(GLenum pname, const GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_POINT_DISTANCE_ATTENUATION) {
        GLfloat f[3] = {fx(params[0]), fx(params[1]), fx(params[2])};
        glPointParameterfv(pname, f);
        return;
    }
    glPointParameterf(pname, fx(params[0]));
}

G1VK_EXPORT void glMultiTexCoord4f(GLenum target, GLfloat s, GLfloat t, GLfloat r, GLfloat q) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (target < GL_TEXTURE0 || target >= GL_TEXTURE0 + G1VK_MAX_TEXTURE_UNITS) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    uint32_t unit = (uint32_t)(target - GL_TEXTURE0);
    ctx->current_texcoord[unit][0] = s;
    ctx->current_texcoord[unit][1] = t;
    ctx->current_texcoord[unit][2] = r;
    ctx->current_texcoord[unit][3] = q;
}

G1VK_EXPORT void glMultiTexCoord4x(GLenum target, GLfixed s, GLfixed t, GLfixed r, GLfixed q) {
    glMultiTexCoord4f(target, fx(s), fx(t), fx(r), fx(q));
}

G1VK_EXPORT void glGetTexParameterxv(GLenum target, GLenum pname, GLfixed *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_TEXTURE_CROP_RECT_OES) {
        GLint iv[4] = {0, 0, 0, 0};
        glGetTexParameteriv(target, pname, iv);
        if (g1vk_peek_context() == ctx) {
            for (uint32_t i = 0u; i < 4u; ++i) { params[i] = (GLfixed)iv[i]; }
        }
        return;
    }
    if (pname == GL_TEXTURE_MIN_FILTER || pname == GL_TEXTURE_MAG_FILTER ||
        pname == GL_TEXTURE_WRAP_S || pname == GL_TEXTURE_WRAP_T ||
        pname == GL_GENERATE_MIPMAP || pname == GL_TEXTURE_COMPRESSED ||
        pname == GL_TEXTURE_COMPRESSED_IMAGE_SIZE) {
        GLint iv = 0;
        glGetTexParameteriv(target, pname, &iv);
        params[0] = (GLfixed)iv;
        return;
    }
    GLfloat fv[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    glGetTexParameterfv(target, pname, fv);
    params[0] = to_fx(fv[0]);
}
