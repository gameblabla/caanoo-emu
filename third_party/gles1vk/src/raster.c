#include "gles1vk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define G1VK_EPS 1.0e-6f

typedef struct G1VK_RasterVertex {
    GLfloat x;
    GLfloat y;
    GLfloat z;
    GLfloat inv_w;
    GLfloat fog_depth;
    GLfloat color[4];
    GLfloat texcoord[G1VK_MAX_TEXTURE_UNITS][2];
    GLfloat point_size;
    bool valid;
} G1VK_RasterVertex;

static GLfloat clamp01(GLfloat v) {
    if (v < 0.0f) {
        return 0.0f;
    }
    if (v > 1.0f) {
        return 1.0f;
    }
    return v;
}

static uint8_t float_to_unorm8(GLfloat v) {
    return (uint8_t)(clamp01(v) * 255.0f + 0.5f);
}

static void mat4_vec4_mul(const GLfloat m[16], const GLfloat v[4], GLfloat out[4]) {
    for (uint32_t row = 0u; row < 4u; ++row) {
        out[row] = m[0u * 4u + row] * v[0] +
                   m[1u * 4u + row] * v[1] +
                   m[2u * 4u + row] * v[2] +
                   m[3u * 4u + row] * v[3];
    }
}

static GLfloat vec3_dot(const GLfloat a[3], const GLfloat b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static GLfloat vec3_len(const GLfloat v[3]) {
    return sqrtf(vec3_dot(v, v));
}

static void vec3_normalize(GLfloat v[3]) {
    GLfloat len = vec3_len(v);
    if (len > G1VK_EPS) {
        v[0] /= len;
        v[1] /= len;
        v[2] /= len;
    }
}

static void apply_lighting(G1VK_Context *ctx, const G1VK_StageVertex *src, const GLfloat eye[4], GLfloat out[4]) {
    if ((ctx->enabled_caps & G1VK_CAP_LIGHTING) == 0u) {
        for (uint32_t i = 0u; i < 4u; ++i) {
            out[i] = clamp01(src->color[i]);
        }
        return;
    }

    const G1VK_Material *mat = &ctx->material_front;
    GLfloat n[3] = {src->normal[0], src->normal[1], src->normal[2]};
    if ((ctx->enabled_caps & (G1VK_CAP_NORMALIZE | G1VK_CAP_RESCALE_NORMAL)) != 0u) {
        vec3_normalize(n);
    }
    if (vec3_len(n) <= G1VK_EPS) {
        n[0] = 0.0f; n[1] = 0.0f; n[2] = 1.0f;
    }

    GLfloat accum[4] = {
        mat->emission[0] + ctx->light_model_ambient[0] * mat->ambient[0],
        mat->emission[1] + ctx->light_model_ambient[1] * mat->ambient[1],
        mat->emission[2] + ctx->light_model_ambient[2] * mat->ambient[2],
        mat->diffuse[3]
    };
    GLfloat eye_pos[3] = {eye[0], eye[1], eye[2]};
    GLfloat view[3] = {-eye_pos[0], -eye_pos[1], -eye_pos[2]};
    if (vec3_len(view) <= G1VK_EPS) {
        view[0] = 0.0f; view[1] = 0.0f; view[2] = 1.0f;
    } else {
        vec3_normalize(view);
    }

    for (uint32_t li = 0u; li < G1VK_MAX_LIGHTS; ++li) {
        const G1VK_Light *l = &ctx->lights[li];
        if (!l->enabled) {
            continue;
        }
        GLfloat lvec[3];
        GLfloat attenuation = 1.0f;
        if (fabsf(l->position[3]) <= G1VK_EPS) {
            lvec[0] = l->position[0];
            lvec[1] = l->position[1];
            lvec[2] = l->position[2];
            vec3_normalize(lvec);
        } else {
            GLfloat lw = l->position[3];
            GLfloat lp[3] = {l->position[0] / lw, l->position[1] / lw, l->position[2] / lw};
            lvec[0] = lp[0] - eye_pos[0];
            lvec[1] = lp[1] - eye_pos[1];
            lvec[2] = lp[2] - eye_pos[2];
            GLfloat dist = vec3_len(lvec);
            if (dist > G1VK_EPS) {
                lvec[0] /= dist; lvec[1] /= dist; lvec[2] /= dist;
                GLfloat denom = l->constant_attenuation + l->linear_attenuation * dist + l->quadratic_attenuation * dist * dist;
                attenuation = denom > G1VK_EPS ? 1.0f / denom : 1.0f;
            }
        }

        GLfloat spot = 1.0f;
        if (l->spot_cutoff != 180.0f) {
            GLfloat sd[3] = {l->spot_direction[0], l->spot_direction[1], l->spot_direction[2]};
            vec3_normalize(sd);
            GLfloat minus_l[3] = {-lvec[0], -lvec[1], -lvec[2]};
            GLfloat spot_cos = vec3_dot(minus_l, sd);
            GLfloat cutoff_cos = cosf(l->spot_cutoff * 0.017453292519943295f);
            if (spot_cos < cutoff_cos) {
                spot = 0.0f;
            } else if (l->spot_exponent > 0.0f) {
                spot = powf(fmaxf(spot_cos, 0.0f), l->spot_exponent);
            }
        }

        GLfloat scale = attenuation * spot;
        GLfloat ndotl = fmaxf(vec3_dot(n, lvec), 0.0f);
        for (uint32_t c = 0u; c < 3u; ++c) {
            accum[c] += l->ambient[c] * mat->ambient[c];
            accum[c] += scale * ndotl * l->diffuse[c] * mat->diffuse[c];
        }
        if (ndotl > 0.0f && mat->shininess > 0.0f) {
            GLfloat h[3] = {lvec[0] + view[0], lvec[1] + view[1], lvec[2] + view[2]};
            vec3_normalize(h);
            GLfloat spec = powf(fmaxf(vec3_dot(n, h), 0.0f), mat->shininess) * scale;
            for (uint32_t c = 0u; c < 3u; ++c) {
                accum[c] += spec * l->specular[c] * mat->specular[c];
            }
        }
    }
    out[0] = clamp01(accum[0]);
    out[1] = clamp01(accum[1]);
    out[2] = clamp01(accum[2]);
    out[3] = clamp01(accum[3]);
}

static void apply_fog(G1VK_Context *ctx, GLfloat color[4], GLfloat fog_depth) {
    if ((ctx->enabled_caps & G1VK_CAP_FOG) == 0u) {
        return;
    }
    GLfloat f = 1.0f;
    GLfloat z = fabsf(fog_depth);
    if (ctx->fog.mode == GL_EXP) {
        f = expf(-ctx->fog.density * z);
    } else if (ctx->fog.mode == GL_EXP2) {
        GLfloat d = ctx->fog.density * z;
        f = expf(-(d * d));
    } else {
        GLfloat denom = ctx->fog.end - ctx->fog.start;
        f = fabsf(denom) > G1VK_EPS ? (ctx->fog.end - z) / denom : (z <= ctx->fog.end ? 1.0f : 0.0f);
    }
    f = clamp01(f);
    color[0] = ctx->fog.color[0] * (1.0f - f) + color[0] * f;
    color[1] = ctx->fog.color[1] * (1.0f - f) + color[1] * f;
    color[2] = ctx->fog.color[2] * (1.0f - f) + color[2] * f;
}

static bool transform_vertex(G1VK_Context *ctx, const G1VK_StageVertex *src, const GLfloat mvp[16], const GLfloat modelview[16], G1VK_RasterVertex *dst) {
    GLfloat clip[4];
    GLfloat eye[4];
    mat4_vec4_mul(modelview, src->position, eye);
    mat4_vec4_mul(mvp, src->position, clip);
    memset(dst, 0, sizeof(*dst));
    for (uint32_t pi = 0u; pi < G1VK_MAX_CLIP_PLANES; ++pi) {
        const G1VK_ClipPlane *plane = &ctx->clip_planes[pi];
        if (!plane->enabled) {
            continue;
        }
        GLfloat d = plane->equation[0] * eye[0] +
                    plane->equation[1] * eye[1] +
                    plane->equation[2] * eye[2] +
                    plane->equation[3] * eye[3];
        if (d < 0.0f) {
            return false;
        }
    }
    if (fabsf(clip[3]) <= G1VK_EPS) {
        return false;
    }

    /* Do not reject x/y clip-space excursions here.  GLES clips primitives,
     * not individual vertices.  The older CPU path marked any off-screen
     * vertex invalid, which dropped large 2D quads such as menu backdrops and
     * glow layers instead of clipping them to the viewport.  The rasterizer
     * clamps the bounding box to the framebuffer, so partially visible quads
     * now render correctly.  Keep a coarse z reject for primitives entirely
     * outside the depth clip range; 2D Caanoo UI primitives remain inside it.
     */
    if (clip[2] < -clip[3] || clip[2] > clip[3]) {
        return false;
    }

    GLfloat inv_w = 1.0f / clip[3];
    GLfloat ndc_x = clip[0] * inv_w;
    GLfloat ndc_y = clip[1] * inv_w;
    GLfloat ndc_z = clip[2] * inv_w;

    dst->x = (GLfloat)ctx->viewport[0] + (ndc_x * 0.5f + 0.5f) * (GLfloat)ctx->viewport[2];
    dst->y = (GLfloat)ctx->viewport[1] + (ndc_y * 0.5f + 0.5f) * (GLfloat)ctx->viewport[3];
    GLfloat zw = ndc_z * 0.5f + 0.5f;
    dst->z = ctx->depth_range_near + (ctx->depth_range_far - ctx->depth_range_near) * zw;
    dst->inv_w = inv_w;
    dst->fog_depth = fabsf(eye[2]);
    dst->point_size = src->point_size;
    apply_lighting(ctx, src, eye, dst->color);
    for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
        dst->texcoord[unit][0] = src->texcoord[unit][0];
        dst->texcoord[unit][1] = src->texcoord[unit][1];
    }
    dst->valid = true;
    return true;
}

static bool in_scissor(G1VK_Context *ctx, int x, int y) {
    if ((ctx->enabled_caps & G1VK_CAP_SCISSOR_TEST) == 0u) {
        return true;
    }
    return x >= ctx->scissor[0] && y >= ctx->scissor[1] &&
           x < ctx->scissor[0] + ctx->scissor[2] &&
           y < ctx->scissor[1] + ctx->scissor[3];
}

static bool compare_func(GLenum func, GLfloat src, GLfloat dst) {
    switch (func) {
        case GL_NEVER: return false;
        case GL_LESS: return src < dst;
        case GL_EQUAL: return fabsf(src - dst) <= 1.0e-7f;
        case GL_LEQUAL: return src <= dst;
        case GL_GREATER: return src > dst;
        case GL_NOTEQUAL: return fabsf(src - dst) > 1.0e-7f;
        case GL_GEQUAL: return src >= dst;
        case GL_ALWAYS: return true;
        default: return true;
    }
}

static bool compare_uint_func(GLenum func, GLuint src, GLuint dst) {
    switch (func) {
        case GL_NEVER: return false;
        case GL_LESS: return src < dst;
        case GL_EQUAL: return src == dst;
        case GL_LEQUAL: return src <= dst;
        case GL_GREATER: return src > dst;
        case GL_NOTEQUAL: return src != dst;
        case GL_GEQUAL: return src >= dst;
        case GL_ALWAYS: return true;
        default: return true;
    }
}

static uint8_t apply_stencil_op(GLenum op, uint8_t cur, GLint ref) {
    switch (op) {
        case GL_KEEP: return cur;
        case GL_ZERO: return 0u;
        case GL_REPLACE: return (uint8_t)(ref & 0xff);
        case GL_INCR: return cur == 0xffu ? 0xffu : (uint8_t)(cur + 1u);
        case GL_DECR: return cur == 0u ? 0u : (uint8_t)(cur - 1u);
        case GL_INVERT: return (uint8_t)~cur;
        default: return cur;
    }
}

static void store_stencil_masked(G1VK_Context *ctx, G1VK_Framebuffer *fb, size_t pix, GLenum op) {
    if (!fb->stencil) {
        return;
    }
    uint8_t cur = fb->stencil[pix];
    uint8_t val = apply_stencil_op(op, cur, ctx->stencil_ref);
    uint8_t mask = (uint8_t)(ctx->stencil_write_mask & 0xffu);
    fb->stencil[pix] = (uint8_t)((cur & (uint8_t)~mask) | (val & mask));
}

static GLfloat blend_factor(GLenum factor, uint32_t component, const GLfloat src[4], const GLfloat dst[4]) {
    switch (factor) {
        case GL_ZERO: return 0.0f;
        case GL_ONE: return 1.0f;
        case GL_SRC_COLOR: return src[component];
        case GL_ONE_MINUS_SRC_COLOR: return 1.0f - src[component];
        case GL_DST_COLOR: return dst[component];
        case GL_ONE_MINUS_DST_COLOR: return 1.0f - dst[component];
        case GL_SRC_ALPHA: return src[3];
        case GL_ONE_MINUS_SRC_ALPHA: return 1.0f - src[3];
        case GL_DST_ALPHA: return dst[3];
        case GL_ONE_MINUS_DST_ALPHA: return 1.0f - dst[3];
        case GL_SRC_ALPHA_SATURATE:
            return component == 3u ? 1.0f : fminf(src[3], 1.0f - dst[3]);
        default:
            return 1.0f;
    }
}

static GLfloat wrap_coord(GLenum wrap, GLfloat v) {
    if (wrap == GL_CLAMP_TO_EDGE) {
        return clamp01(v);
    }
    v = v - floorf(v);
    if (v < 0.0f) {
        v += 1.0f;
    }
    return v;
}

static size_t raster_components_for_format(GLenum format) {
    switch (format) {
        case GL_ALPHA:
        case GL_LUMINANCE: return 1u;
        case GL_LUMINANCE_ALPHA: return 2u;
        case GL_RGB: return 3u;
        case GL_RGBA: return 4u;
        default: return 0u;
    }
}

static void texel_at_rgba(const G1VK_TextureLevel *level, int x, int y, GLfloat out[4]) {
    out[0] = out[1] = out[2] = out[3] = 1.0f;
    if (!level || !level->pixels || level->width <= 0 || level->height <= 0 || level->type != GL_UNSIGNED_BYTE) {
        return;
    }
    if (x < 0) { x = 0; }
    if (y < 0) { y = 0; }
    if (x >= level->width) { x = level->width - 1; }
    if (y >= level->height) { y = level->height - 1; }
    size_t comps = raster_components_for_format(level->format);
    if (comps == 0u) { return; }
    const uint8_t *p = level->pixels + (((size_t)y * (size_t)level->width + (size_t)x) * comps);
    switch (level->format) {
        case GL_ALPHA:
            out[0] = out[1] = out[2] = 1.0f;
            out[3] = (GLfloat)p[0] / 255.0f;
            break;
        case GL_LUMINANCE:
            out[0] = out[1] = out[2] = (GLfloat)p[0] / 255.0f;
            out[3] = 1.0f;
            break;
        case GL_LUMINANCE_ALPHA:
            out[0] = out[1] = out[2] = (GLfloat)p[0] / 255.0f;
            out[3] = (GLfloat)p[1] / 255.0f;
            break;
        case GL_RGB:
            out[0] = (GLfloat)p[0] / 255.0f;
            out[1] = (GLfloat)p[1] / 255.0f;
            out[2] = (GLfloat)p[2] / 255.0f;
            out[3] = 1.0f;
            break;
        case GL_RGBA:
        default:
            out[0] = (GLfloat)p[0] / 255.0f;
            out[1] = (GLfloat)p[1] / 255.0f;
            out[2] = (GLfloat)p[2] / 255.0f;
            out[3] = (GLfloat)p[3] / 255.0f;
            break;
    }
}

static void level_sample_rgba(const G1VK_Texture *tex, GLfloat s, GLfloat t, GLfloat out[4]) {
    out[0] = out[1] = out[2] = out[3] = 1.0f;
    if (!tex) {
        return;
    }
    const G1VK_TextureLevel *level = &tex->levels[0];
    if (!level->defined || !level->pixels || level->width <= 0 || level->height <= 0 || level->type != GL_UNSIGNED_BYTE) {
        return;
    }
    s = wrap_coord(tex->wrap_s, s);
    t = wrap_coord(tex->wrap_t, t);
    GLfloat fx = s * (GLfloat)level->width - 0.5f;
    GLfloat fy = t * (GLfloat)level->height - 0.5f;
    bool linear = tex->mag_filter == GL_LINEAR || tex->min_filter == GL_LINEAR ||
                  tex->min_filter == GL_LINEAR_MIPMAP_NEAREST || tex->min_filter == GL_LINEAR_MIPMAP_LINEAR;
    if (!linear) {
        int x = (int)floorf(s * (GLfloat)level->width);
        int y = (int)floorf(t * (GLfloat)level->height);
        texel_at_rgba(level, x, y, out);
        return;
    }

    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    GLfloat ax = fx - (GLfloat)x0;
    GLfloat ay = fy - (GLfloat)y0;
    GLfloat c00[4], c10[4], c01[4], c11[4];
    texel_at_rgba(level, x0, y0, c00);
    texel_at_rgba(level, x0 + 1, y0, c10);
    texel_at_rgba(level, x0, y0 + 1, c01);
    texel_at_rgba(level, x0 + 1, y0 + 1, c11);
    for (uint32_t i = 0u; i < 4u; ++i) {
        GLfloat cx0 = c00[i] * (1.0f - ax) + c10[i] * ax;
        GLfloat cx1 = c01[i] * (1.0f - ax) + c11[i] * ax;
        out[i] = cx0 * (1.0f - ay) + cx1 * ay;
    }
}

static void texture_env_source(GLenum source, const GLfloat previous[4], const GLfloat primary[4], const GLfloat texel[4],
                               const GLfloat constant[4], GLfloat out[4]) {
    switch (source) {
        case GL_CONSTANT:
            memcpy(out, constant, 4u * sizeof(GLfloat));
            break;
        case GL_PRIMARY_COLOR:
            memcpy(out, primary, 4u * sizeof(GLfloat));
            break;
        case GL_TEXTURE:
            memcpy(out, texel, 4u * sizeof(GLfloat));
            break;
        case GL_PREVIOUS:
        default:
            memcpy(out, previous, 4u * sizeof(GLfloat));
            break;
    }
}

static void texture_env_arg_rgb(GLenum operand, const GLfloat source[4], GLfloat out[3]) {
    switch (operand) {
        case GL_ONE_MINUS_SRC_COLOR:
            out[0] = 1.0f - source[0];
            out[1] = 1.0f - source[1];
            out[2] = 1.0f - source[2];
            break;
        case GL_SRC_ALPHA:
            out[0] = out[1] = out[2] = source[3];
            break;
        case GL_ONE_MINUS_SRC_ALPHA:
            out[0] = out[1] = out[2] = 1.0f - source[3];
            break;
        case GL_SRC_COLOR:
        default:
            out[0] = source[0];
            out[1] = source[1];
            out[2] = source[2];
            break;
    }
}

static GLfloat texture_env_arg_alpha(GLenum operand, const GLfloat source[4]) {
    switch (operand) {
        case GL_ONE_MINUS_SRC_ALPHA:
            return 1.0f - source[3];
        case GL_SRC_ALPHA:
        default:
            return source[3];
    }
}

static void apply_combine_rgb(const G1VK_TextureUnit *unit, const GLfloat previous[4], const GLfloat primary[4],
                              const GLfloat texel[4], GLfloat out[4]) {
    GLfloat src[3][4];
    GLfloat arg[3][3];
    for (uint32_t i = 0u; i < 3u; ++i) {
        texture_env_source(unit->source_rgb[i], previous, primary, texel, unit->env_color, src[i]);
        texture_env_arg_rgb(unit->operand_rgb[i], src[i], arg[i]);
    }
    GLfloat rgb[3] = {0.0f, 0.0f, 0.0f};
    switch (unit->combine_rgb) {
        case GL_REPLACE:
            memcpy(rgb, arg[0], sizeof(rgb));
            break;
        case GL_ADD:
            for (uint32_t c = 0u; c < 3u; ++c) { rgb[c] = arg[0][c] + arg[1][c]; }
            break;
        case GL_ADD_SIGNED:
            for (uint32_t c = 0u; c < 3u; ++c) { rgb[c] = arg[0][c] + arg[1][c] - 0.5f; }
            break;
        case GL_INTERPOLATE:
            for (uint32_t c = 0u; c < 3u; ++c) { rgb[c] = arg[0][c] * arg[2][c] + arg[1][c] * (1.0f - arg[2][c]); }
            break;
        case GL_SUBTRACT:
            for (uint32_t c = 0u; c < 3u; ++c) { rgb[c] = arg[0][c] - arg[1][c]; }
            break;
        case GL_DOT3_RGB:
        case GL_DOT3_RGBA: {
            GLfloat dot = ((arg[0][0] - 0.5f) * (arg[1][0] - 0.5f) +
                           (arg[0][1] - 0.5f) * (arg[1][1] - 0.5f) +
                           (arg[0][2] - 0.5f) * (arg[1][2] - 0.5f)) * 4.0f;
            rgb[0] = rgb[1] = rgb[2] = dot;
            if (unit->combine_rgb == GL_DOT3_RGBA) {
                out[3] = dot;
            }
            break;
        }
        case GL_MODULATE:
        default:
            for (uint32_t c = 0u; c < 3u; ++c) { rgb[c] = arg[0][c] * arg[1][c]; }
            break;
    }
    for (uint32_t c = 0u; c < 3u; ++c) {
        out[c] = clamp01(rgb[c] * unit->rgb_scale);
    }
}

static void apply_combine_alpha(const G1VK_TextureUnit *unit, const GLfloat previous[4], const GLfloat primary[4],
                                const GLfloat texel[4], GLfloat out[4]) {
    if (unit->combine_rgb == GL_DOT3_RGBA) {
        out[3] = clamp01(out[3] * unit->alpha_scale);
        return;
    }
    GLfloat src[3][4];
    GLfloat arg[3];
    for (uint32_t i = 0u; i < 3u; ++i) {
        texture_env_source(unit->source_alpha[i], previous, primary, texel, unit->env_color, src[i]);
        arg[i] = texture_env_arg_alpha(unit->operand_alpha[i], src[i]);
    }
    GLfloat a = 0.0f;
    switch (unit->combine_alpha) {
        case GL_REPLACE:
            a = arg[0];
            break;
        case GL_ADD:
            a = arg[0] + arg[1];
            break;
        case GL_ADD_SIGNED:
            a = arg[0] + arg[1] - 0.5f;
            break;
        case GL_INTERPOLATE:
            a = arg[0] * arg[2] + arg[1] * (1.0f - arg[2]);
            break;
        case GL_SUBTRACT:
            a = arg[0] - arg[1];
            break;
        case GL_MODULATE:
        default:
            a = arg[0] * arg[1];
            break;
    }
    out[3] = clamp01(a * unit->alpha_scale);
}

static void apply_texture_env(const G1VK_TextureUnit *unit, const GLfloat primary[4], GLfloat color[4], const GLfloat texel[4]) {
    GLfloat previous[4];
    memcpy(previous, color, sizeof(previous));
    switch (unit->env_mode) {
        case GL_REPLACE:
            memcpy(color, texel, 4u * sizeof(GLfloat));
            break;
        case GL_DECAL: {
            GLfloat a = texel[3];
            color[0] = color[0] * (1.0f - a) + texel[0] * a;
            color[1] = color[1] * (1.0f - a) + texel[1] * a;
            color[2] = color[2] * (1.0f - a) + texel[2] * a;
            break;
        }
        case GL_ADD:
            color[0] = clamp01(color[0] + texel[0]);
            color[1] = clamp01(color[1] + texel[1]);
            color[2] = clamp01(color[2] + texel[2]);
            color[3] = clamp01(color[3] * texel[3]);
            break;
        case GL_BLEND: {
            const GLfloat *ec = unit->env_color;
            color[0] = color[0] * (1.0f - texel[0]) + ec[0] * texel[0];
            color[1] = color[1] * (1.0f - texel[1]) + ec[1] * texel[1];
            color[2] = color[2] * (1.0f - texel[2]) + ec[2] * texel[2];
            color[3] = color[3] * texel[3];
            break;
        }
        case GL_COMBINE:
            apply_combine_rgb(unit, previous, primary, texel, color);
            apply_combine_alpha(unit, previous, primary, texel, color);
            break;
        case GL_MODULATE:
        default:
            color[0] *= texel[0];
            color[1] *= texel[1];
            color[2] *= texel[2];
            color[3] *= texel[3];
            break;
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        color[i] = clamp01(color[i]);
    }
}

static void apply_textures(G1VK_Context *ctx, GLfloat color[4], GLfloat (*texcoord)[2]) {
    GLfloat primary[4];
    memcpy(primary, color, sizeof(primary));
    for (uint32_t unit_index = 0u; unit_index < G1VK_MAX_TEXTURE_UNITS; ++unit_index) {
        const G1VK_TextureUnit *unit = &ctx->texture_units[unit_index];
        if (!unit->texture_2d_enabled) {
            continue;
        }
        G1VK_Texture *tex = g1vk_texture_lookup_bound_2d(ctx, unit->bound_texture_2d);
        if (!tex) {
            continue;
        }
        GLfloat texel[4];
        level_sample_rgba(tex, texcoord[unit_index][0], texcoord[unit_index][1], texel);
        apply_texture_env(unit, primary, color, texel);
    }
}


static void mark_dirty_i_rect(G1VK_Framebuffer *fb, int min_x, int min_y, int max_x, int max_y) {
    if (!fb || fb->width == 0u || fb->height == 0u || max_x < min_x || max_y < min_y) {
        return;
    }
    if (max_x < 0 || max_y < 0 || min_x >= (int)fb->width || min_y >= (int)fb->height) {
        return;
    }
    if (min_x < 0) { min_x = 0; }
    if (min_y < 0) { min_y = 0; }
    if (max_x >= (int)fb->width) { max_x = (int)fb->width - 1; }
    if (max_y >= (int)fb->height) { max_y = (int)fb->height - 1; }
    g1vk_framebuffer_mark_dirty_rect(fb, (uint32_t)min_x, (uint32_t)min_y, (uint32_t)max_x + 1u, (uint32_t)max_y + 1u);
}

static void put_pixel(G1VK_Context *ctx, G1VK_Framebuffer *fb, int x, int y, GLfloat depth, const GLfloat input_color[4]) {
    if (x < 0 || y < 0 || (uint32_t)x >= fb->width || (uint32_t)y >= fb->height) {
        return;
    }
    if (!in_scissor(ctx, x, y)) {
        return;
    }

    GLfloat color[4] = {
        clamp01(input_color[0]), clamp01(input_color[1]), clamp01(input_color[2]), clamp01(input_color[3])
    };
    if ((ctx->enabled_caps & G1VK_CAP_ALPHA_TEST) != 0u && !compare_func(ctx->alpha_func, color[3], ctx->alpha_ref)) {
        return;
    }

    size_t pix = (size_t)(uint32_t)y * fb->width + (uint32_t)x;
    if ((ctx->enabled_caps & G1VK_CAP_STENCIL_TEST) != 0u && fb->stencil) {
        GLuint mask = ctx->stencil_value_mask & 0xffu;
        GLuint ref = ((GLuint)ctx->stencil_ref) & 0xffu;
        GLuint cur = fb->stencil[pix];
        if (!compare_uint_func(ctx->stencil_func, ref & mask, cur & mask)) {
            store_stencil_masked(ctx, fb, pix, ctx->stencil_fail_op);
            return;
        }
    }

    bool depth_pass = true;
    if ((ctx->enabled_caps & G1VK_CAP_DEPTH_TEST) != 0u && fb->depth) {
        depth_pass = compare_func(ctx->depth_func, depth, fb->depth[pix]);
    }
    if (!depth_pass) {
        if ((ctx->enabled_caps & G1VK_CAP_STENCIL_TEST) != 0u && fb->stencil) {
            store_stencil_masked(ctx, fb, pix, ctx->stencil_depth_fail_op);
        }
        return;
    }
    if ((ctx->enabled_caps & G1VK_CAP_STENCIL_TEST) != 0u && fb->stencil) {
        store_stencil_masked(ctx, fb, pix, ctx->stencil_depth_pass_op);
    }
    if ((ctx->enabled_caps & G1VK_CAP_DEPTH_TEST) != 0u && fb->depth && ctx->depth_mask) {
        fb->depth[pix] = depth;
    }

    if (!fb->color_rgba8) {
        return;
    }
    uint8_t *dstp = fb->color_rgba8 + pix * 4u;
    GLfloat dst[4] = {
        (GLfloat)dstp[0] / 255.0f,
        (GLfloat)dstp[1] / 255.0f,
        (GLfloat)dstp[2] / 255.0f,
        (GLfloat)dstp[3] / 255.0f
    };
    GLfloat out[4];
    if ((ctx->enabled_caps & G1VK_CAP_BLEND) != 0u) {
        for (uint32_t c = 0u; c < 4u; ++c) {
            GLfloat sf = blend_factor(ctx->blend_src, c, color, dst);
            GLfloat df = blend_factor(ctx->blend_dst, c, color, dst);
            out[c] = clamp01(color[c] * sf + dst[c] * df);
        }
    } else {
        memcpy(out, color, sizeof(out));
    }

    if (ctx->color_mask[0]) { dstp[0] = float_to_unorm8(out[0]); }
    if (ctx->color_mask[1]) { dstp[1] = float_to_unorm8(out[1]); }
    if (ctx->color_mask[2]) { dstp[2] = float_to_unorm8(out[2]); }
    if (ctx->color_mask[3]) { dstp[3] = float_to_unorm8(out[3]); }
}

static void shade_vertex_color(G1VK_Context *ctx, const G1VK_RasterVertex *v, GLfloat out[4]) {
    memcpy(out, v->color, 4u * sizeof(GLfloat));
    GLfloat tex[G1VK_MAX_TEXTURE_UNITS][2];
    memcpy(tex, v->texcoord, sizeof(tex));
    apply_textures(ctx, out, tex);
    apply_fog(ctx, out, v->fog_depth);
}

static void draw_point(G1VK_Context *ctx, G1VK_Framebuffer *fb, const G1VK_RasterVertex *a) {
    int radius = (int)floorf(fmaxf(a->point_size, 1.0f) * 0.5f);
    int side = radius * 2 + 1;
    int cx = (int)floorf(a->x + 0.5f);
    int cy = (int)floorf(a->y + 0.5f);
    bool point_sprite = (ctx->enabled_caps & G1VK_CAP_POINT_SPRITE) != 0u;
    bool any_replace = false;
    if (point_sprite) {
        for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
            if (ctx->texture_units[unit].coord_replace) {
                any_replace = true;
                break;
            }
        }
    }
    if (!point_sprite || !any_replace) {
        GLfloat color[4];
        shade_vertex_color(ctx, a, color);
        for (int oy = -radius; oy <= radius; ++oy) {
            for (int ox = -radius; ox <= radius; ++ox) {
                put_pixel(ctx, fb, cx + ox, cy + oy, a->z, color);
            }
        }
        if (ctx->color_mask[0] || ctx->color_mask[1] || ctx->color_mask[2] || ctx->color_mask[3]) {
            mark_dirty_i_rect(fb, cx - radius, cy - radius, cx + radius, cy + radius);
        }
        return;
    }

    for (int oy = -radius; oy <= radius; ++oy) {
        for (int ox = -radius; ox <= radius; ++ox) {
            GLfloat color[4] = {a->color[0], a->color[1], a->color[2], a->color[3]};
            GLfloat tex[G1VK_MAX_TEXTURE_UNITS][2];
            memcpy(tex, a->texcoord, sizeof(tex));
            GLfloat s = ((GLfloat)(ox + radius) + 0.5f) / (GLfloat)side;
            GLfloat t = ((GLfloat)(oy + radius) + 0.5f) / (GLfloat)side;
            for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
                if (ctx->texture_units[unit].coord_replace) {
                    tex[unit][0] = s;
                    tex[unit][1] = t;
                }
            }
            apply_textures(ctx, color, tex);
            apply_fog(ctx, color, a->fog_depth);
            put_pixel(ctx, fb, cx + ox, cy + oy, a->z, color);
        }
    }
    if (ctx->color_mask[0] || ctx->color_mask[1] || ctx->color_mask[2] || ctx->color_mask[3]) {
        mark_dirty_i_rect(fb, cx - radius, cy - radius, cx + radius, cy + radius);
    }
}

static void draw_line(G1VK_Context *ctx, G1VK_Framebuffer *fb, const G1VK_RasterVertex *a, const G1VK_RasterVertex *b) {
    GLfloat dx = b->x - a->x;
    GLfloat dy = b->y - a->y;
    int steps = (int)ceilf(fmaxf(fabsf(dx), fabsf(dy)));
    if (steps < 1) {
        draw_point(ctx, fb, a);
        return;
    }
    for (int i = 0; i <= steps; ++i) {
        GLfloat t = (GLfloat)i / (GLfloat)steps;
        GLfloat color[4];
        GLfloat tex[G1VK_MAX_TEXTURE_UNITS][2];
        GLfloat depth = a->z + (b->z - a->z) * t;
        GLfloat fog_depth = a->fog_depth + (b->fog_depth - a->fog_depth) * t;
        for (uint32_t c = 0u; c < 4u; ++c) {
            color[c] = a->color[c] + (b->color[c] - a->color[c]) * t;
        }
        for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
            tex[unit][0] = a->texcoord[unit][0] + (b->texcoord[unit][0] - a->texcoord[unit][0]) * t;
            tex[unit][1] = a->texcoord[unit][1] + (b->texcoord[unit][1] - a->texcoord[unit][1]) * t;
        }
        apply_textures(ctx, color, tex);
        apply_fog(ctx, color, fog_depth);
        int radius = (int)floorf(fmaxf(ctx->line_width, 1.0f) * 0.5f);
        int px = (int)floorf(a->x + dx * t + 0.5f);
        int py = (int)floorf(a->y + dy * t + 0.5f);
        for (int oy = -radius; oy <= radius; ++oy) {
            for (int ox = -radius; ox <= radius; ++ox) {
                put_pixel(ctx, fb, px + ox, py + oy, depth, color);
            }
        }
    }
    if (ctx->color_mask[0] || ctx->color_mask[1] || ctx->color_mask[2] || ctx->color_mask[3]) {
        int radius = (int)floorf(fmaxf(ctx->line_width, 1.0f) * 0.5f);
        int min_x = (int)floorf(fminf(a->x, b->x)) - radius;
        int max_x = (int)ceilf(fmaxf(a->x, b->x)) + radius;
        int min_y = (int)floorf(fminf(a->y, b->y)) - radius;
        int max_y = (int)ceilf(fmaxf(a->y, b->y)) + radius;
        mark_dirty_i_rect(fb, min_x, min_y, max_x, max_y);
    }
}

static GLfloat edge_func(GLfloat ax, GLfloat ay, GLfloat bx, GLfloat by, GLfloat px, GLfloat py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

static bool any_texture_unit_enabled(const G1VK_Context *ctx) {
    for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
        if (ctx->texture_units[unit].texture_2d_enabled) {
            return true;
        }
    }
    return false;
}

static bool simple_color_triangle_path(const G1VK_Context *ctx, const G1VK_Framebuffer *fb) {
    const uint32_t slow_caps = G1VK_CAP_BLEND | G1VK_CAP_DEPTH_TEST | G1VK_CAP_STENCIL_TEST |
                               G1VK_CAP_SCISSOR_TEST | G1VK_CAP_ALPHA_TEST | G1VK_CAP_FOG |
                               G1VK_CAP_POLYGON_OFFSET_FILL | G1VK_CAP_POINT_SPRITE;
    return ctx && fb && fb->color_rgba8 &&
           (ctx->enabled_caps & slow_caps) == 0u &&
           !any_texture_unit_enabled(ctx) &&
           ctx->color_mask[0] && ctx->color_mask[1] && ctx->color_mask[2] && ctx->color_mask[3];
}

static bool triangle_culled(G1VK_Context *ctx, GLfloat area) {
    if ((ctx->enabled_caps & G1VK_CAP_CULL_FACE) == 0u) {
        return false;
    }
    if (ctx->cull_face == GL_FRONT_AND_BACK) {
        return true;
    }
    bool ccw = area < 0.0f;
    bool front = ctx->front_face == GL_CCW ? ccw : !ccw;
    return (front && ctx->cull_face == GL_FRONT) || (!front && ctx->cull_face == GL_BACK);
}

static bool try_draw_axis_aligned_quad(G1VK_Context *ctx, G1VK_Framebuffer *fb,
                                       const G1VK_RasterVertex *rv, uint32_t vertex_count,
                                       const uint32_t *indices, uint32_t index_count) {
    if (!ctx || !fb || !rv || !indices || index_count != 6u || vertex_count == 0u) {
        return false;
    }
    if ((ctx->enabled_caps & G1VK_CAP_CULL_FACE) != 0u) {
        return false;
    }

    uint32_t unique[4];
    uint32_t unique_count = 0u;
    for (uint32_t i = 0u; i < index_count; ++i) {
        uint32_t idx = indices[i];
        if (idx >= vertex_count || !rv[idx].valid) {
            return false;
        }
        bool seen = false;
        for (uint32_t j = 0u; j < unique_count; ++j) {
            if (unique[j] == idx) { seen = true; break; }
        }
        if (!seen) {
            if (unique_count >= 4u) { return false; }
            unique[unique_count++] = idx;
        }
    }
    if (unique_count != 4u) {
        return false;
    }

    GLfloat min_x = rv[unique[0]].x, max_x = rv[unique[0]].x;
    GLfloat min_y = rv[unique[0]].y, max_y = rv[unique[0]].y;
    for (uint32_t i = 1u; i < 4u; ++i) {
        const G1VK_RasterVertex *v = &rv[unique[i]];
        if (v->x < min_x) { min_x = v->x; }
        if (v->x > max_x) { max_x = v->x; }
        if (v->y < min_y) { min_y = v->y; }
        if (v->y > max_y) { max_y = v->y; }
    }
    GLfloat w = max_x - min_x;
    GLfloat h = max_y - min_y;
    if (w <= G1VK_EPS || h <= G1VK_EPS) {
        return false;
    }

    const G1VK_RasterVertex *corner[2][2] = {{NULL, NULL}, {NULL, NULL}};
    for (uint32_t i = 0u; i < 4u; ++i) {
        const G1VK_RasterVertex *v = &rv[unique[i]];
        GLfloat dl = fabsf(v->x - min_x);
        GLfloat dr = fabsf(v->x - max_x);
        GLfloat dt = fabsf(v->y - min_y);
        GLfloat db = fabsf(v->y - max_y);
        bool left = dl <= dr;
        bool top = dt <= db;
        GLfloat xerr = left ? dl : dr;
        GLfloat yerr = top ? dt : db;
        /* Require an actual screen-aligned rectangle.  The tolerance allows
         * fixed-point matrix rounding but prevents this fast path from taking
         * rotated/skewed sprites that need triangle interpolation.
         */
        if (xerr > 0.75f || yerr > 0.75f) {
            return false;
        }
        uint32_t xi = left ? 0u : 1u;
        uint32_t yi = top ? 0u : 1u;
        if (corner[xi][yi]) {
            return false;
        }
        corner[xi][yi] = v;
    }
    if (!corner[0][0] || !corner[1][0] || !corner[0][1] || !corner[1][1]) {
        return false;
    }

    int ix0 = (int)floorf(min_x);
    int iy0 = (int)floorf(min_y);
    int ix1 = (int)ceilf(max_x) - 1;
    int iy1 = (int)ceilf(max_y) - 1;
    if (ix1 < 0 || iy1 < 0 || ix0 >= (int)fb->width || iy0 >= (int)fb->height) {
        return true;
    }
    if (ix0 < 0) { ix0 = 0; }
    if (iy0 < 0) { iy0 = 0; }
    if (ix1 >= (int)fb->width) { ix1 = (int)fb->width - 1; }
    if (iy1 >= (int)fb->height) { iy1 = (int)fb->height - 1; }

    for (int y = iy0; y <= iy1; ++y) {
        GLfloat ty = (((GLfloat)y + 0.5f) - min_y) / h;
        if (ty < 0.0f) { ty = 0.0f; }
        if (ty > 1.0f) { ty = 1.0f; }
        for (int x = ix0; x <= ix1; ++x) {
            GLfloat tx = (((GLfloat)x + 0.5f) - min_x) / w;
            if (tx < 0.0f) { tx = 0.0f; }
            if (tx > 1.0f) { tx = 1.0f; }
            const G1VK_RasterVertex *v00 = corner[0][0];
            const G1VK_RasterVertex *v10 = corner[1][0];
            const G1VK_RasterVertex *v01 = corner[0][1];
            const G1VK_RasterVertex *v11 = corner[1][1];
            GLfloat wx00 = (1.0f - tx) * (1.0f - ty);
            GLfloat wx10 = tx * (1.0f - ty);
            GLfloat wx01 = (1.0f - tx) * ty;
            GLfloat wx11 = tx * ty;
            GLfloat color[4];
            for (uint32_t c = 0u; c < 4u; ++c) {
                color[c] = v00->color[c] * wx00 + v10->color[c] * wx10 + v01->color[c] * wx01 + v11->color[c] * wx11;
            }
            GLfloat tex[G1VK_MAX_TEXTURE_UNITS][2];
            for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
                tex[unit][0] = v00->texcoord[unit][0] * wx00 + v10->texcoord[unit][0] * wx10 +
                               v01->texcoord[unit][0] * wx01 + v11->texcoord[unit][0] * wx11;
                tex[unit][1] = v00->texcoord[unit][1] * wx00 + v10->texcoord[unit][1] * wx10 +
                               v01->texcoord[unit][1] * wx01 + v11->texcoord[unit][1] * wx11;
            }
            GLfloat depth = v00->z * wx00 + v10->z * wx10 + v01->z * wx01 + v11->z * wx11;
            GLfloat fog_depth = v00->fog_depth * wx00 + v10->fog_depth * wx10 + v01->fog_depth * wx01 + v11->fog_depth * wx11;
            apply_textures(ctx, color, tex);
            apply_fog(ctx, color, fog_depth);
            put_pixel(ctx, fb, x, y, depth, color);
        }
    }
    if (ctx->color_mask[0] || ctx->color_mask[1] || ctx->color_mask[2] || ctx->color_mask[3]) {
        mark_dirty_i_rect(fb, ix0, iy0, ix1, iy1);
    }
    return true;
}

static void draw_triangle(G1VK_Context *ctx, G1VK_Framebuffer *fb, const G1VK_RasterVertex *a, const G1VK_RasterVertex *b, const G1VK_RasterVertex *c) {
    GLfloat area = edge_func(a->x, a->y, b->x, b->y, c->x, c->y);
    if (fabsf(area) <= G1VK_EPS || triangle_culled(ctx, area)) {
        return;
    }

    int min_x = (int)floorf(fminf(a->x, fminf(b->x, c->x)));
    int max_x = (int)ceilf(fmaxf(a->x, fmaxf(b->x, c->x)));
    int min_y = (int)floorf(fminf(a->y, fminf(b->y, c->y)));
    int max_y = (int)ceilf(fmaxf(a->y, fmaxf(b->y, c->y)));

    if (max_x < 0 || max_y < 0 || min_x >= (int)fb->width || min_y >= (int)fb->height) {
        return;
    }
    if (min_x < 0) { min_x = 0; }
    if (min_y < 0) { min_y = 0; }
    if (max_x >= (int)fb->width) { max_x = (int)fb->width - 1; }
    if (max_y >= (int)fb->height) { max_y = (int)fb->height - 1; }

    if (simple_color_triangle_path(ctx, fb)) {
        const GLfloat dx0 = c->y - b->y;
        const GLfloat dy0 = b->x - c->x;
        const GLfloat dx1 = a->y - c->y;
        const GLfloat dy1 = c->x - a->x;
        const GLfloat dx2 = b->y - a->y;
        const GLfloat dy2 = a->x - b->x;
        GLfloat row_w0 = edge_func(b->x, b->y, c->x, c->y, (GLfloat)min_x + 0.5f, (GLfloat)min_y + 0.5f);
        GLfloat row_w1 = edge_func(c->x, c->y, a->x, a->y, (GLfloat)min_x + 0.5f, (GLfloat)min_y + 0.5f);
        GLfloat row_w2 = edge_func(a->x, a->y, b->x, b->y, (GLfloat)min_x + 0.5f, (GLfloat)min_y + 0.5f);
        const GLfloat inv_area = 1.0f / area;
        const bool neg_area = area < 0.0f;
        uint8_t flat_color[4] = {0u, 0u, 0u, 0u};
        if (ctx->shade_model == GL_FLAT) {
            flat_color[0] = float_to_unorm8(c->color[0]);
            flat_color[1] = float_to_unorm8(c->color[1]);
            flat_color[2] = float_to_unorm8(c->color[2]);
            flat_color[3] = float_to_unorm8(c->color[3]);
        }
        for (int y = min_y; y <= max_y; ++y) {
            GLfloat w0 = row_w0;
            GLfloat w1 = row_w1;
            GLfloat w2 = row_w2;
            uint8_t *row = fb->color_rgba8 + ((size_t)(uint32_t)y * fb->width + (uint32_t)min_x) * 4u;
            for (int x = min_x; x <= max_x; ++x) {
                bool inside = neg_area ? (w0 <= 0.0f && w1 <= 0.0f && w2 <= 0.0f) : (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f);
                if (inside) {
                    uint8_t *dstp = row + (size_t)(x - min_x) * 4u;
                    if (ctx->shade_model == GL_FLAT) {
                        dstp[0] = flat_color[0];
                        dstp[1] = flat_color[1];
                        dstp[2] = flat_color[2];
                        dstp[3] = flat_color[3];
                    } else {
                        GLfloat a0 = w0 * inv_area;
                        GLfloat a1 = w1 * inv_area;
                        GLfloat a2 = w2 * inv_area;
                        dstp[0] = float_to_unorm8(a->color[0] * a0 + b->color[0] * a1 + c->color[0] * a2);
                        dstp[1] = float_to_unorm8(a->color[1] * a0 + b->color[1] * a1 + c->color[1] * a2);
                        dstp[2] = float_to_unorm8(a->color[2] * a0 + b->color[2] * a1 + c->color[2] * a2);
                        dstp[3] = float_to_unorm8(a->color[3] * a0 + b->color[3] * a1 + c->color[3] * a2);
                    }
                }
                w0 += dx0;
                w1 += dx1;
                w2 += dx2;
            }
            row_w0 += dy0;
            row_w1 += dy1;
            row_w2 += dy2;
        }
        mark_dirty_i_rect(fb, min_x, min_y, max_x, max_y);
        return;
    }

    for (int y = min_y; y <= max_y; ++y) {
        for (int x = min_x; x <= max_x; ++x) {
            GLfloat px = (GLfloat)x + 0.5f;
            GLfloat py = (GLfloat)y + 0.5f;
            GLfloat w0 = edge_func(b->x, b->y, c->x, c->y, px, py);
            GLfloat w1 = edge_func(c->x, c->y, a->x, a->y, px, py);
            GLfloat w2 = edge_func(a->x, a->y, b->x, b->y, px, py);
            bool inside = area < 0.0f ? (w0 <= 0.0f && w1 <= 0.0f && w2 <= 0.0f) : (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f);
            if (!inside) {
                continue;
            }
            w0 /= area;
            w1 /= area;
            w2 /= area;
            GLfloat depth = a->z * w0 + b->z * w1 + c->z * w2;
            if ((ctx->enabled_caps & G1VK_CAP_POLYGON_OFFSET_FILL) != 0u) {
                GLfloat dzdx = 0.0f;
                GLfloat dzdy = 0.0f;
                GLfloat denom = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
                if (fabsf(denom) > G1VK_EPS) {
                    dzdx = ((b->z - a->z) * (c->y - a->y) - (c->z - a->z) * (b->y - a->y)) / denom;
                    dzdy = ((c->z - a->z) * (b->x - a->x) - (b->z - a->z) * (c->x - a->x)) / denom;
                }
                GLfloat slope = fmaxf(fabsf(dzdx), fabsf(dzdy));
                depth += ctx->polygon_offset_factor * slope + ctx->polygon_offset_units * (1.0f / 65535.0f);
            }
            GLfloat fog_depth = a->fog_depth * w0 + b->fog_depth * w1 + c->fog_depth * w2;
            GLfloat color[4];
            GLfloat tex[G1VK_MAX_TEXTURE_UNITS][2];
            if (ctx->shade_model == GL_FLAT) {
                memcpy(color, c->color, 4u * sizeof(GLfloat));
                for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
                    tex[unit][0] = c->texcoord[unit][0];
                    tex[unit][1] = c->texcoord[unit][1];
                }
                fog_depth = c->fog_depth;
            } else {
                for (uint32_t k = 0u; k < 4u; ++k) {
                    color[k] = a->color[k] * w0 + b->color[k] * w1 + c->color[k] * w2;
                }
                for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
                    tex[unit][0] = a->texcoord[unit][0] * w0 + b->texcoord[unit][0] * w1 + c->texcoord[unit][0] * w2;
                    tex[unit][1] = a->texcoord[unit][1] * w0 + b->texcoord[unit][1] * w1 + c->texcoord[unit][1] * w2;
                }
            }
            apply_textures(ctx, color, tex);
            apply_fog(ctx, color, fog_depth);
            put_pixel(ctx, fb, x, y, depth, color);
        }
    }
    if (ctx->color_mask[0] || ctx->color_mask[1] || ctx->color_mask[2] || ctx->color_mask[3]) {
        mark_dirty_i_rect(fb, min_x, min_y, max_x, max_y);
    }
}

void g1vk_raster_draw(G1VK_Context *ctx, GLenum lowered_mode, const G1VK_StageVertex *vertices, uint32_t vertex_count, const uint32_t *indices, uint32_t index_count) {
    if (!ctx || !vertices || vertex_count == 0u || !indices || index_count == 0u) {
        return;
    }
    G1VK_Framebuffer *fb = ctx->draw_framebuffer;
    if (!fb || fb->width == 0u || fb->height == 0u || !fb->color_rgba8) {
        return;
    }
    if (ctx->viewport[2] <= 0 || ctx->viewport[3] <= 0) {
        return;
    }

    GLfloat mvp[16];
    g1vk_matrix_multiply(mvp, ctx->projection.data[ctx->projection.depth - 1u], ctx->modelview.data[ctx->modelview.depth - 1u]);

    G1VK_RasterVertex *rv = (G1VK_RasterVertex *)malloc((size_t)vertex_count * sizeof(*rv));
    if (!rv) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }
    for (uint32_t i = 0u; i < vertex_count; ++i) {
        (void)transform_vertex(ctx, &vertices[i], mvp, ctx->modelview.data[ctx->modelview.depth - 1u], &rv[i]);
    }

    if (lowered_mode == GL_TRIANGLES && try_draw_axis_aligned_quad(ctx, fb, rv, vertex_count, indices, index_count)) {
        free(rv);
        return;
    }

    if (lowered_mode == GL_POINTS) {
        for (uint32_t i = 0u; i < index_count; ++i) {
            uint32_t ia = indices[i];
            if (ia < vertex_count && rv[ia].valid) {
                draw_point(ctx, fb, &rv[ia]);
            }
        }
    } else if (lowered_mode == GL_LINES) {
        for (uint32_t i = 0u; i + 1u < index_count; i += 2u) {
            uint32_t ia = indices[i];
            uint32_t ib = indices[i + 1u];
            if (ia < vertex_count && ib < vertex_count && rv[ia].valid && rv[ib].valid) {
                draw_line(ctx, fb, &rv[ia], &rv[ib]);
            }
        }
    } else if (lowered_mode == GL_TRIANGLES) {
        for (uint32_t i = 0u; i + 2u < index_count; i += 3u) {
            uint32_t ia = indices[i];
            uint32_t ib = indices[i + 1u];
            uint32_t ic = indices[i + 2u];
            if (ia < vertex_count && ib < vertex_count && ic < vertex_count && rv[ia].valid && rv[ib].valid && rv[ic].valid) {
                draw_triangle(ctx, fb, &rv[ia], &rv[ib], &rv[ic]);
            }
        }
    }
    free(rv);
}
void g1vk_raster_draw_texture_rect(G1VK_Context *ctx, GLfloat x, GLfloat y, GLfloat z, GLfloat width, GLfloat height) {
    if (!ctx) {
        return;
    }
    G1VK_Framebuffer *fb = ctx->draw_framebuffer;
    if (!fb || fb->width == 0u || fb->height == 0u || !fb->color_rgba8) {
        return;
    }
    if (width <= 0.0f || height <= 0.0f) {
        return;
    }

    int min_x = (int)floorf(x);
    int min_y = (int)floorf(y);
    int max_x = (int)ceilf(x + width) - 1;
    int max_y = (int)ceilf(y + height) - 1;
    if (max_x < 0 || max_y < 0 || min_x >= (int)fb->width || min_y >= (int)fb->height) {
        return;
    }
    if (min_x < 0) { min_x = 0; }
    if (min_y < 0) { min_y = 0; }
    if (max_x >= (int)fb->width) { max_x = (int)fb->width - 1; }
    if (max_y >= (int)fb->height) { max_y = (int)fb->height - 1; }

    GLfloat crop[G1VK_MAX_TEXTURE_UNITS][4];
    for (uint32_t unit_index = 0u; unit_index < G1VK_MAX_TEXTURE_UNITS; ++unit_index) {
        crop[unit_index][0] = 0.0f;
        crop[unit_index][1] = 0.0f;
        crop[unit_index][2] = 1.0f;
        crop[unit_index][3] = 1.0f;
        const G1VK_TextureUnit *unit = &ctx->texture_units[unit_index];
        G1VK_Texture *tex = g1vk_texture_lookup_bound_2d(ctx, unit->bound_texture_2d);
        if (tex && tex->levels[0].defined && tex->levels[0].width > 0 && tex->levels[0].height > 0) {
            GLint cw = tex->crop_rect[2];
            GLint ch = tex->crop_rect[3];
            if (cw == 0 && ch == 0) {
                crop[unit_index][0] = 0.0f;
                crop[unit_index][1] = 0.0f;
                crop[unit_index][2] = (GLfloat)tex->levels[0].width;
                crop[unit_index][3] = (GLfloat)tex->levels[0].height;
            } else {
                crop[unit_index][0] = (GLfloat)tex->crop_rect[0];
                crop[unit_index][1] = (GLfloat)tex->crop_rect[1];
                crop[unit_index][2] = (GLfloat)tex->crop_rect[2];
                crop[unit_index][3] = (GLfloat)tex->crop_rect[3];
            }
        }
    }

    GLfloat depth = clamp01(z);
    for (int py = min_y; py <= max_y; ++py) {
        for (int px = min_x; px <= max_x; ++px) {
            GLfloat u = (((GLfloat)px + 0.5f) - x) / width;
            GLfloat v = (((GLfloat)py + 0.5f) - y) / height;
            GLfloat texcoord[G1VK_MAX_TEXTURE_UNITS][2];
            for (uint32_t unit_index = 0u; unit_index < G1VK_MAX_TEXTURE_UNITS; ++unit_index) {
                const G1VK_TextureUnit *unit = &ctx->texture_units[unit_index];
                G1VK_Texture *tex = g1vk_texture_lookup_bound_2d(ctx, unit->bound_texture_2d);
                if (tex && tex->levels[0].defined && tex->levels[0].width > 0 && tex->levels[0].height > 0) {
                    GLfloat sx = crop[unit_index][0] + u * crop[unit_index][2];
                    GLfloat sy = crop[unit_index][1] + v * crop[unit_index][3];
                    texcoord[unit_index][0] = sx / (GLfloat)tex->levels[0].width;
                    texcoord[unit_index][1] = sy / (GLfloat)tex->levels[0].height;
                } else {
                    texcoord[unit_index][0] = u;
                    texcoord[unit_index][1] = v;
                }
            }
            GLfloat color[4] = {ctx->current_color[0], ctx->current_color[1], ctx->current_color[2], ctx->current_color[3]};
            apply_textures(ctx, color, texcoord);
            apply_fog(ctx, color, depth);
            put_pixel(ctx, fb, px, py, depth, color);
        }
    }
    if (ctx->color_mask[0] || ctx->color_mask[1] || ctx->color_mask[2] || ctx->color_mask[3]) {
        mark_dirty_i_rect(fb, min_x, min_y, max_x, max_y);
    }
}

