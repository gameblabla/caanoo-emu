#include "gles1vk_internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t array_stride_bytes(const G1VK_Array *array) {
    size_t elem = g1vk_type_size(array->type) * (size_t)array->size;
    return array->stride > 0 ? (size_t)array->stride : elem;
}

const void *g1vk_resolve_array_pointer(G1VK_Context *ctx, const G1VK_Array *array, GLint first, GLsizei count, size_t *available) {
    if (available) {
        *available = 0;
    }
    if (!ctx || !array || count <= 0) {
        return NULL;
    }
    size_t elem = g1vk_type_size(array->type) * (size_t)array->size;
    size_t stride = array_stride_bytes(array);
    size_t need = first > 0 ? (size_t)first * stride : 0u;
    if (count > 0) {
        need += (size_t)(count - 1) * stride + elem;
    }

    if (array->buffer_binding != 0u) {
        G1VK_Buffer *buf = g1vk_buffer_lookup_live(ctx, array->buffer_binding);
        if (!buf || !buf->shadow) {
            return NULL;
        }
        uintptr_t offset = (uintptr_t)array->pointer;
        if (offset + need > (uintptr_t)buf->size) {
            return NULL;
        }
        if (available) {
            *available = (size_t)buf->size - (size_t)offset;
        }
        return buf->shadow + offset;
    }

    if (!array->pointer) {
        return NULL;
    }
    if (available) {
        *available = need;
    }
    ctx->staged_client_bytes += need;
    return (const uint8_t *)array->pointer + (first > 0 ? (size_t)first * stride : 0u);
}

static GLfloat clamp01f(GLfloat v) {
    if (v < 0.0f) {
        return 0.0f;
    }
    if (v > 1.0f) {
        return 1.0f;
    }
    return v;
}

static GLfloat read_component(const void *base, GLenum type, bool normalized_color) {
    switch (type) {
        case GL_BYTE: {
            GLbyte v;
            memcpy(&v, base, sizeof(v));
            if (normalized_color) {
                return clamp01f(((GLfloat)v + 128.0f) / 255.0f);
            }
            return (GLfloat)v;
        }
        case GL_UNSIGNED_BYTE: {
            GLubyte v;
            memcpy(&v, base, sizeof(v));
            return normalized_color ? ((GLfloat)v / 255.0f) : (GLfloat)v;
        }
        case GL_SHORT: {
            GLshort v;
            memcpy(&v, base, sizeof(v));
            if (normalized_color) {
                return clamp01f(((GLfloat)v + 32768.0f) / 65535.0f);
            }
            return (GLfloat)v;
        }
        case GL_UNSIGNED_SHORT: {
            GLushort v;
            memcpy(&v, base, sizeof(v));
            return normalized_color ? ((GLfloat)v / 65535.0f) : (GLfloat)v;
        }
        case GL_FIXED: {
            GLfixed v;
            memcpy(&v, base, sizeof(v));
            return (GLfloat)v / 65536.0f;
        }
        case GL_FLOAT: {
            GLfloat v;
            memcpy(&v, base, sizeof(v));
            return normalized_color ? clamp01f(v) : v;
        }
        default:
            return 0.0f;
    }
}

static void fetch_array_vec(const G1VK_Array *array, const uint8_t *base, uint32_t idx, GLfloat *dst, uint32_t dst_count, const GLfloat *defaults, bool normalized_color) {
    size_t elem_size = g1vk_type_size(array->type);
    size_t stride = array_stride_bytes(array);
    const uint8_t *src = base + (size_t)idx * stride;
    for (uint32_t i = 0; i < dst_count; ++i) {
        dst[i] = defaults[i];
    }
    for (GLint c = 0; c < array->size && c < (GLint)dst_count; ++c) {
        dst[c] = read_component(src + (size_t)c * elem_size, array->type, normalized_color);
    }
}


static void transform_texcoord_for_unit(G1VK_Context *ctx, uint32_t unit, GLfloat tc[4]) {
    if (!ctx || unit >= G1VK_MAX_TEXTURE_UNITS) {
        return;
    }
    GLfloat out[4];
    const GLfloat *m = ctx->texture[unit].data[ctx->texture[unit].depth - 1u];
    for (uint32_t row = 0u; row < 4u; ++row) {
        out[row] = m[0u * 4u + row] * tc[0] +
                   m[1u * 4u + row] * tc[1] +
                   m[2u * 4u + row] * tc[2] +
                   m[3u * 4u + row] * tc[3];
    }
    memcpy(tc, out, sizeof(out));
}

static bool resolve_enabled_array(G1VK_Context *ctx, const G1VK_Array *array, GLint first, GLsizei count, const uint8_t **out) {
    size_t available = 0u;
    const void *ptr = g1vk_resolve_array_pointer(ctx, array, first, count, &available);
    (void)available;
    if (!ptr) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return false;
    }
    *out = (const uint8_t *)ptr;
    return true;
}

static uint32_t lowered_index_count(GLenum mode, uint32_t count) {
    switch (mode) {
        case GL_POINTS:
            return count;
        case GL_LINES:
            return (count / 2u) * 2u;
        case GL_LINE_STRIP:
            return count >= 2u ? (count - 1u) * 2u : 0u;
        case GL_LINE_LOOP:
            return count >= 2u ? count * 2u : 0u;
        case GL_TRIANGLES:
            return (count / 3u) * 3u;
        case GL_TRIANGLE_STRIP:
            return count >= 3u ? (count - 2u) * 3u : 0u;
        case GL_TRIANGLE_FAN:
            return count >= 3u ? (count - 2u) * 3u : 0u;
        default:
            return 0u;
    }
}

static GLenum lowered_mode(GLenum mode) {
    switch (mode) {
        case GL_LINE_LOOP:
        case GL_LINE_STRIP:
            return GL_LINES;
        case GL_TRIANGLE_STRIP:
        case GL_TRIANGLE_FAN:
            return GL_TRIANGLES;
        default:
            return mode;
    }
}

static bool lower_indices(GLenum mode, const uint32_t *src, uint32_t count, uint32_t *dst, uint32_t *out_count) {
    uint32_t n = 0u;
    switch (mode) {
        case GL_POINTS:
            for (uint32_t i = 0; i < count; ++i) {
                dst[n++] = src[i];
            }
            break;
        case GL_LINES:
            for (uint32_t i = 0; i + 1u < count; i += 2u) {
                dst[n++] = src[i];
                dst[n++] = src[i + 1u];
            }
            break;
        case GL_LINE_STRIP:
            for (uint32_t i = 0; i + 1u < count; ++i) {
                dst[n++] = src[i];
                dst[n++] = src[i + 1u];
            }
            break;
        case GL_LINE_LOOP:
            if (count >= 2u) {
                for (uint32_t i = 0; i + 1u < count; ++i) {
                    dst[n++] = src[i];
                    dst[n++] = src[i + 1u];
                }
                dst[n++] = src[count - 1u];
                dst[n++] = src[0];
            }
            break;
        case GL_TRIANGLES:
            for (uint32_t i = 0; i + 2u < count; i += 3u) {
                dst[n++] = src[i];
                dst[n++] = src[i + 1u];
                dst[n++] = src[i + 2u];
            }
            break;
        case GL_TRIANGLE_STRIP:
            for (uint32_t i = 0; i + 2u < count; ++i) {
                if ((i & 1u) == 0u) {
                    dst[n++] = src[i];
                    dst[n++] = src[i + 1u];
                    dst[n++] = src[i + 2u];
                } else {
                    dst[n++] = src[i + 1u];
                    dst[n++] = src[i];
                    dst[n++] = src[i + 2u];
                }
            }
            break;
        case GL_TRIANGLE_FAN:
            for (uint32_t i = 1u; i + 1u < count; ++i) {
                dst[n++] = src[0];
                dst[n++] = src[i];
                dst[n++] = src[i + 1u];
            }
            break;
        default:
            return false;
    }
    *out_count = n;
    return true;
}

static bool validate_common_draw(G1VK_Context *ctx, GLenum mode, GLsizei count) {
    if (!g1vk_validate_draw_mode(mode)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return false;
    }
    if (count < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return false;
    }
    if (count == 0) {
        return false;
    }
    if (!ctx->vertex_array.enabled) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return false;
    }
    return true;
}

static bool stage_vertices(G1VK_Context *ctx, GLint first, GLsizei count, G1VK_StageVertex **out_vertices, uint32_t *out_count) {
    const uint8_t *position_base = NULL;
    const uint8_t *normal_base = NULL;
    const uint8_t *color_base = NULL;
    const uint8_t *point_size_base = NULL;
    const uint8_t *tex_base[G1VK_MAX_TEXTURE_UNITS] = {0};
    if (!resolve_enabled_array(ctx, &ctx->vertex_array, first, count, &position_base)) {
        return false;
    }
    if (ctx->normal_array.enabled && !resolve_enabled_array(ctx, &ctx->normal_array, first, count, &normal_base)) {
        return false;
    }
    if (ctx->color_array.enabled && !resolve_enabled_array(ctx, &ctx->color_array, first, count, &color_base)) {
        return false;
    }
    if (ctx->point_size_array.enabled && !resolve_enabled_array(ctx, &ctx->point_size_array, first, count, &point_size_base)) {
        return false;
    }
    for (uint32_t i = 0; i < G1VK_MAX_TEXTURE_UNITS; ++i) {
        if (ctx->texcoord_array[i].enabled && !resolve_enabled_array(ctx, &ctx->texcoord_array[i], first, count, &tex_base[i])) {
            return false;
        }
    }

    G1VK_StageVertex *vertices = (G1VK_StageVertex *)malloc((size_t)count * sizeof(*vertices));
    if (!vertices) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return false;
    }

    const GLfloat pos_default[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const GLfloat normal_default[3] = {ctx->current_normal[0], ctx->current_normal[1], ctx->current_normal[2]};
    for (GLsizei i = 0; i < count; ++i) {
        G1VK_StageVertex *v = &vertices[i];
        fetch_array_vec(&ctx->vertex_array, position_base, (uint32_t)i, v->position, 4u, pos_default, false);
        if (normal_base) {
            fetch_array_vec(&ctx->normal_array, normal_base, (uint32_t)i, v->normal, 3u, normal_default, false);
        } else {
            memcpy(v->normal, normal_default, sizeof(v->normal));
        }
        if (color_base) {
            fetch_array_vec(&ctx->color_array, color_base, (uint32_t)i, v->color, 4u, ctx->current_color, true);
        } else {
            memcpy(v->color, ctx->current_color, sizeof(v->color));
        }
        v->point_size = ctx->point_size;
        if (point_size_base) {
            GLfloat size_default[1] = {ctx->point_size};
            fetch_array_vec(&ctx->point_size_array, point_size_base, (uint32_t)i, &v->point_size, 1u, size_default, false);
            if (v->point_size < 1.0f) {
                v->point_size = 1.0f;
            }
        }
        for (uint32_t unit = 0; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
            if (tex_base[unit]) {
                fetch_array_vec(&ctx->texcoord_array[unit], tex_base[unit], (uint32_t)i, v->texcoord[unit], 4u, ctx->current_texcoord[unit], false);
            } else {
                memcpy(v->texcoord[unit], ctx->current_texcoord[unit], sizeof(v->texcoord[unit]));
            }
            transform_texcoord_for_unit(ctx, unit, v->texcoord[unit]);
        }
    }

    *out_vertices = vertices;
    *out_count = (uint32_t)count;
    return true;
}


static void draw_mat4_vec4_mul(const GLfloat m[16], const GLfloat v[4], GLfloat out[4]) {
    for (uint32_t row = 0u; row < 4u; ++row) {
        out[row] = m[0u * 4u + row] * v[0] +
                   m[1u * 4u + row] * v[1] +
                   m[2u * 4u + row] * v[2] +
                   m[3u * 4u + row] * v[3];
    }
}

static bool fastpath_log_enabled(void) {
    const char *v = getenv("G1VK_LOG_FASTPATH");
    return v && *v && strcmp(v, "0") != 0;
}

static void fastpath_log_skip(const G1VK_Context *ctx, const char *reason) {
    G1VK_Context *mut = (G1VK_Context *)ctx;
    if (mut) {
        snprintf(mut->vk_last_fastpath_skip_reason, sizeof(mut->vk_last_fastpath_skip_reason), "%s", reason ? reason : "unknown");
    }
    g1vk_profile_count_fastpath_skip(mut, reason);
    if (fastpath_log_enabled()) {
        uint64_t n = ctx ? ctx->draw_calls + 1u : 0u;
        fprintf(stderr, "gles1vk-fastpath: draw=%llu fallback reason=%s\n", (unsigned long long)n, reason ? reason : "unknown");
    }
}

typedef enum G1VK_FastAlphaResult {
    G1VK_FAST_ALPHA_DRAW,
    G1VK_FAST_ALPHA_SKIP,
    G1VK_FAST_ALPHA_UNSUPPORTED
} G1VK_FastAlphaResult;

typedef enum G1VK_FastTextureKind {
    G1VK_FAST_TEX_NONE,
    G1VK_FAST_TEX_REAL,
    G1VK_FAST_TEX_WHITE
} G1VK_FastTextureKind;

typedef struct G1VK_FastTexturePlan {
    G1VK_FastTextureKind kind;
    G1VK_Texture *tex;
    GLuint texture_name;
    uint32_t unit_index;
    G1VK_FastTexEnvOp env_op;
} G1VK_FastTexturePlan;

static bool texture_has_sampleable_level0(const G1VK_Texture *tex) {
    if (!tex) {
        return false;
    }
    const G1VK_TextureLevel *level = &tex->levels[0];
    return level->defined && level->pixels && level->width > 0 && level->height > 0 && level->type == GL_UNSIGNED_BYTE;
}

static bool texture_level0_has_implicit_opaque_alpha(const G1VK_Texture *tex) {
    if (!texture_has_sampleable_level0(tex)) {
        return false;
    }
    const G1VK_TextureLevel *level = &tex->levels[0];
    return level->format == GL_RGB || level->format == GL_LUMINANCE || level->format == GL_ETC1_RGB8_OES;
}


static bool texture_env_is_fast_add_alpha_modulate(const G1VK_TextureUnit *unit) {
    if (!unit || unit->env_mode != GL_COMBINE) {
        return false;
    }
    /* Hot Caanoo/Rhythmos transparency path.  Accept texture+X in either RGB
     * source order because GL_ADD is commutative for the supported SRC_COLOR
     * operands.  Accept texture*primary/previous alpha in either order.
     */
    bool rgb_t_x = unit->source_rgb[0] == GL_TEXTURE &&
                   (unit->source_rgb[1] == GL_CONSTANT ||
                    unit->source_rgb[1] == GL_PREVIOUS ||
                    unit->source_rgb[1] == GL_PRIMARY_COLOR);
    bool rgb_x_t = (unit->source_rgb[0] == GL_CONSTANT ||
                    unit->source_rgb[0] == GL_PREVIOUS ||
                    unit->source_rgb[0] == GL_PRIMARY_COLOR) &&
                   unit->source_rgb[1] == GL_TEXTURE;
    bool alpha_t_x = unit->source_alpha[0] == GL_TEXTURE &&
                     (unit->source_alpha[1] == GL_PREVIOUS ||
                      unit->source_alpha[1] == GL_PRIMARY_COLOR);
    bool alpha_x_t = (unit->source_alpha[0] == GL_PREVIOUS ||
                      unit->source_alpha[0] == GL_PRIMARY_COLOR) &&
                     unit->source_alpha[1] == GL_TEXTURE;
    return unit->combine_rgb == GL_ADD &&
           unit->combine_alpha == GL_MODULATE &&
           (rgb_t_x || rgb_x_t) &&
           unit->operand_rgb[0] == GL_SRC_COLOR &&
           unit->operand_rgb[1] == GL_SRC_COLOR &&
           (alpha_t_x || alpha_x_t) &&
           unit->operand_alpha[0] == GL_SRC_ALPHA &&
           unit->operand_alpha[1] == GL_SRC_ALPHA &&
           unit->rgb_scale > 0.999f && unit->rgb_scale < 1.001f &&
           unit->alpha_scale > 0.999f && unit->alpha_scale < 1.001f;
}


static bool texture_env_source_is_primary_or_previous(GLenum source) {
    return source == GL_PRIMARY_COLOR || source == GL_PREVIOUS;
}

static bool texture_env_source_is_texture(GLenum source) {
    return source == GL_TEXTURE;
}

static bool texture_env_operand_is_src_color(GLenum operand) {
    return operand == GL_SRC_COLOR;
}

static bool texture_env_operand_is_src_alpha(GLenum operand) {
    return operand == GL_SRC_ALPHA;
}

static bool texture_env_is_combine_modulate_texture_primary(const G1VK_TextureUnit *unit) {
    if (!unit || unit->env_mode != GL_COMBINE) { return false; }
    bool rgb_tp = texture_env_source_is_texture(unit->source_rgb[0]) &&
                  texture_env_source_is_primary_or_previous(unit->source_rgb[1]);
    bool rgb_pt = texture_env_source_is_primary_or_previous(unit->source_rgb[0]) &&
                  texture_env_source_is_texture(unit->source_rgb[1]);
    bool a_tp = texture_env_source_is_texture(unit->source_alpha[0]) &&
                texture_env_source_is_primary_or_previous(unit->source_alpha[1]);
    bool a_pt = texture_env_source_is_primary_or_previous(unit->source_alpha[0]) &&
                texture_env_source_is_texture(unit->source_alpha[1]);
    return unit->combine_rgb == GL_MODULATE &&
           unit->combine_alpha == GL_MODULATE &&
           (rgb_tp || rgb_pt) &&
           (a_tp || a_pt) &&
           texture_env_operand_is_src_color(unit->operand_rgb[0]) &&
           texture_env_operand_is_src_color(unit->operand_rgb[1]) &&
           texture_env_operand_is_src_alpha(unit->operand_alpha[0]) &&
           texture_env_operand_is_src_alpha(unit->operand_alpha[1]) &&
           unit->rgb_scale > 0.999f && unit->rgb_scale < 1.001f &&
           unit->alpha_scale > 0.999f && unit->alpha_scale < 1.001f;
}

static bool texture_env_is_combine_replace_texture(const G1VK_TextureUnit *unit) {
    if (!unit || unit->env_mode != GL_COMBINE) { return false; }
    return unit->combine_rgb == GL_REPLACE &&
           unit->combine_alpha == GL_REPLACE &&
           texture_env_source_is_texture(unit->source_rgb[0]) &&
           texture_env_source_is_texture(unit->source_alpha[0]) &&
           texture_env_operand_is_src_color(unit->operand_rgb[0]) &&
           texture_env_operand_is_src_alpha(unit->operand_alpha[0]) &&
           unit->rgb_scale > 0.999f && unit->rgb_scale < 1.001f &&
           unit->alpha_scale > 0.999f && unit->alpha_scale < 1.001f;
}

static bool texture_env_is_combine_replace_rgb_modulate_alpha(const G1VK_TextureUnit *unit) {
    if (!unit || unit->env_mode != GL_COMBINE) { return false; }
    bool a_tp = texture_env_source_is_texture(unit->source_alpha[0]) &&
                texture_env_source_is_primary_or_previous(unit->source_alpha[1]);
    bool a_pt = texture_env_source_is_primary_or_previous(unit->source_alpha[0]) &&
                texture_env_source_is_texture(unit->source_alpha[1]);
    return unit->combine_rgb == GL_REPLACE &&
           unit->combine_alpha == GL_MODULATE &&
           texture_env_source_is_texture(unit->source_rgb[0]) &&
           texture_env_operand_is_src_color(unit->operand_rgb[0]) &&
           (a_tp || a_pt) &&
           texture_env_operand_is_src_alpha(unit->operand_alpha[0]) &&
           texture_env_operand_is_src_alpha(unit->operand_alpha[1]) &&
           unit->rgb_scale > 0.999f && unit->rgb_scale < 1.001f &&
           unit->alpha_scale > 0.999f && unit->alpha_scale < 1.001f;
}

static bool texture_env_is_combine_modulate_rgb_replace_alpha_texture(const G1VK_TextureUnit *unit) {
    if (!unit || unit->env_mode != GL_COMBINE) { return false; }
    bool rgb_tp = texture_env_source_is_texture(unit->source_rgb[0]) &&
                  texture_env_source_is_primary_or_previous(unit->source_rgb[1]);
    bool rgb_pt = texture_env_source_is_primary_or_previous(unit->source_rgb[0]) &&
                  texture_env_source_is_texture(unit->source_rgb[1]);
    return unit->combine_rgb == GL_MODULATE &&
           unit->combine_alpha == GL_REPLACE &&
           (rgb_tp || rgb_pt) &&
           texture_env_operand_is_src_color(unit->operand_rgb[0]) &&
           texture_env_operand_is_src_color(unit->operand_rgb[1]) &&
           texture_env_source_is_texture(unit->source_alpha[0]) &&
           texture_env_operand_is_src_alpha(unit->operand_alpha[0]) &&
           unit->rgb_scale > 0.999f && unit->rgb_scale < 1.001f &&
           unit->alpha_scale > 0.999f && unit->alpha_scale < 1.001f;
}

static bool texture_env_is_combine_add_rgb_alpha_replace_texture(const G1VK_TextureUnit *unit) {
    if (!unit || unit->env_mode != GL_COMBINE) { return false; }
    bool rgb_t_x = texture_env_source_is_texture(unit->source_rgb[0]) &&
                   (unit->source_rgb[1] == GL_CONSTANT ||
                    texture_env_source_is_primary_or_previous(unit->source_rgb[1]));
    bool rgb_x_t = (unit->source_rgb[0] == GL_CONSTANT ||
                    texture_env_source_is_primary_or_previous(unit->source_rgb[0])) &&
                   texture_env_source_is_texture(unit->source_rgb[1]);
    return unit->combine_rgb == GL_ADD &&
           unit->combine_alpha == GL_REPLACE &&
           (rgb_t_x || rgb_x_t) &&
           texture_env_operand_is_src_color(unit->operand_rgb[0]) &&
           texture_env_operand_is_src_color(unit->operand_rgb[1]) &&
           texture_env_source_is_texture(unit->source_alpha[0]) &&
           texture_env_operand_is_src_alpha(unit->operand_alpha[0]) &&
           unit->rgb_scale > 0.999f && unit->rgb_scale < 1.001f &&
           unit->alpha_scale > 0.999f && unit->alpha_scale < 1.001f;
}

static bool texture_env_fast_op_for_real_texture(const G1VK_TextureUnit *unit, const G1VK_Texture *tex, G1VK_FastTexEnvOp *op) {
    if (!unit || !op) {
        return false;
    }
    switch (unit->env_mode) {
        case GL_MODULATE:
            *op = G1VK_FAST_TEXENV_MODULATE;
            return true;
        case GL_REPLACE:
            *op = G1VK_FAST_TEXENV_REPLACE;
            return true;
        case GL_DECAL:
            if (texture_level0_has_implicit_opaque_alpha(tex)) {
                *op = G1VK_FAST_TEXENV_DECAL_OPAQUE;
                return true;
            }
            return false;
        case GL_ADD:
            /* GLES1 GL_ADD: RGB = texture + primary, alpha = texture.a * primary.a. */
            *op = G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE;
            return true;
        case GL_COMBINE:
            if (texture_env_is_combine_modulate_texture_primary(unit)) {
                *op = G1VK_FAST_TEXENV_MODULATE;
                return true;
            }
            if (texture_env_is_combine_modulate_rgb_replace_alpha_texture(unit)) {
                *op = G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE;
                return true;
            }
            if (texture_env_is_combine_replace_texture(unit)) {
                *op = G1VK_FAST_TEXENV_REPLACE;
                return true;
            }
            if (texture_env_is_combine_replace_rgb_modulate_alpha(unit)) {
                *op = G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE;
                return true;
            }
            if (texture_env_is_fast_add_alpha_modulate(unit)) {
                *op = G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE;
                return true;
            }
            if (texture_env_is_combine_add_rgb_alpha_replace_texture(unit)) {
                *op = G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE;
                return true;
            }
            return false;
        default:
            return false;
    }
}

static bool texture_env_white_is_identity(const G1VK_TextureUnit *unit) {
    return unit && unit->env_mode == GL_MODULATE &&
           unit->rgb_scale > 0.999f && unit->rgb_scale < 1.001f &&
           unit->alpha_scale > 0.999f && unit->alpha_scale < 1.001f;
}

static bool fast_texture_plan_for_single_enabled_unit(G1VK_Context *ctx, G1VK_FastTexturePlan *out) {
    if (!ctx || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->kind = G1VK_FAST_TEX_NONE;
    out->unit_index = 0u;
    out->env_op = G1VK_FAST_TEXENV_MODULATE;

    uint32_t real_count = 0u;
    uint32_t white_count = 0u;
    G1VK_FastTexturePlan real_plan;
    G1VK_FastTexturePlan white_plan;
    memset(&real_plan, 0, sizeof(real_plan));
    memset(&white_plan, 0, sizeof(white_plan));

    for (uint32_t i = 0u; i < G1VK_MAX_TEXTURE_UNITS; ++i) {
        G1VK_TextureUnit *unit = &ctx->texture_units[i];
        if (!unit->texture_2d_enabled) {
            continue;
        }
        G1VK_Texture *tex = g1vk_texture_lookup_bound_2d(ctx, unit->bound_texture_2d);
        if (!tex) {
            /* Matches the CPU rasterizer compatibility behavior: a vanished
             * texture object is ignored.  This also lets stale higher texture
             * units stop poisoning otherwise fast UI draws.
             */
            continue;
        }
        if (texture_has_sampleable_level0(tex)) {
            G1VK_FastTexEnvOp op = G1VK_FAST_TEXENV_MODULATE;
            if (!texture_env_fast_op_for_real_texture(unit, tex, &op)) {
                return false;
            }
            if (white_count != 0u) {
                /* A prior non-identity white unit would have changed PREVIOUS
                 * before the real texture.  Do not reorder/approximate it.
                 */
                return false;
            }
            if (++real_count > 1u) {
                return false;
            }
            real_plan.kind = G1VK_FAST_TEX_REAL;
            real_plan.tex = tex;
            real_plan.texture_name = unit->bound_texture_2d;
            real_plan.unit_index = i;
            real_plan.env_op = op;
            continue;
        }

        /* Incomplete/default texture objects sample as white in the CPU path.
         * White GL_MODULATE is an identity operation, so ignore it even when
         * several stale texture units are left enabled.  Non-identity white
         * units are fast only when they are the sole meaningful texture unit.
         */
        if (texture_env_white_is_identity(unit)) {
            continue;
        }
        if (real_count != 0u || white_count != 0u) {
            return false;
        }
        white_count = 1u;
        white_plan.kind = G1VK_FAST_TEX_WHITE;
        white_plan.tex = tex;
        white_plan.texture_name = unit->bound_texture_2d;
        white_plan.unit_index = i;
        white_plan.env_op = G1VK_FAST_TEXENV_MODULATE;
    }

    if (real_count == 1u) {
        *out = real_plan;
        return true;
    }
    if (white_count == 1u) {
        *out = white_plan;
        return true;
    }
    out->kind = G1VK_FAST_TEX_NONE;
    out->unit_index = 0u;
    out->env_op = G1VK_FAST_TEXENV_MODULATE;
    return true;
}

static void copy_active_texcoord_to_shader_slot0(G1VK_StageVertex *vertices, uint32_t vertex_count, uint32_t unit_index) {
    if (!vertices || vertex_count == 0u || unit_index == 0u || unit_index >= G1VK_MAX_TEXTURE_UNITS) {
        return;
    }
    for (uint32_t i = 0u; i < vertex_count; ++i) {
        memcpy(vertices[i].texcoord[0], vertices[i].texcoord[unit_index], sizeof(vertices[i].texcoord[0]));
    }
}

static void draw_texture_env_source(GLenum source, const GLfloat previous[4], const GLfloat primary[4], const GLfloat texel[4],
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

static void draw_texture_env_arg_rgb(GLenum operand, const GLfloat source[4], GLfloat out[3]) {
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

static GLfloat draw_texture_env_arg_alpha(GLenum operand, const GLfloat source[4]) {
    switch (operand) {
        case GL_ONE_MINUS_SRC_ALPHA:
            return 1.0f - source[3];
        case GL_SRC_ALPHA:
        default:
            return source[3];
    }
}

static void draw_apply_combine_rgb_white(const G1VK_TextureUnit *unit, const GLfloat previous[4], const GLfloat primary[4], GLfloat out[4]) {
    const GLfloat texel[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    GLfloat src[3][4];
    GLfloat arg[3][3];
    for (uint32_t i = 0u; i < 3u; ++i) {
        draw_texture_env_source(unit->source_rgb[i], previous, primary, texel, unit->env_color, src[i]);
        draw_texture_env_arg_rgb(unit->operand_rgb[i], src[i], arg[i]);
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
        out[c] = clamp01f(rgb[c] * unit->rgb_scale);
    }
}

static void draw_apply_combine_alpha_white(const G1VK_TextureUnit *unit, const GLfloat previous[4], const GLfloat primary[4], GLfloat out[4]) {
    if (unit->combine_rgb == GL_DOT3_RGBA) {
        out[3] = clamp01f(out[3] * unit->alpha_scale);
        return;
    }
    const GLfloat texel[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    GLfloat src[3][4];
    GLfloat arg[3];
    for (uint32_t i = 0u; i < 3u; ++i) {
        draw_texture_env_source(unit->source_alpha[i], previous, primary, texel, unit->env_color, src[i]);
        arg[i] = draw_texture_env_arg_alpha(unit->operand_alpha[i], src[i]);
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
    out[3] = clamp01f(a * unit->alpha_scale);
}

static void apply_virtual_white_texture_env_to_vertex(const G1VK_TextureUnit *unit, G1VK_StageVertex *v) {
    if (!unit || !v) {
        return;
    }
    GLfloat primary[4];
    GLfloat previous[4];
    memcpy(primary, v->color, sizeof(primary));
    memcpy(previous, v->color, sizeof(previous));
    switch (unit->env_mode) {
        case GL_REPLACE:
            v->color[0] = 1.0f;
            v->color[1] = 1.0f;
            v->color[2] = 1.0f;
            v->color[3] = 1.0f;
            break;
        case GL_DECAL:
            v->color[0] = 1.0f;
            v->color[1] = 1.0f;
            v->color[2] = 1.0f;
            /* alpha remains previous */
            break;
        case GL_ADD:
            v->color[0] = 1.0f;
            v->color[1] = 1.0f;
            v->color[2] = 1.0f;
            v->color[3] = clamp01f(v->color[3]);
            break;
        case GL_BLEND:
            v->color[0] = clamp01f(unit->env_color[0]);
            v->color[1] = clamp01f(unit->env_color[1]);
            v->color[2] = clamp01f(unit->env_color[2]);
            v->color[3] = clamp01f(v->color[3]);
            break;
        case GL_COMBINE:
            draw_apply_combine_rgb_white(unit, previous, primary, v->color);
            draw_apply_combine_alpha_white(unit, previous, primary, v->color);
            break;
        case GL_MODULATE:
        default:
            for (uint32_t i = 0u; i < 4u; ++i) {
                v->color[i] = clamp01f(v->color[i]);
            }
            break;
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        v->color[i] = clamp01f(v->color[i]);
    }
}

static void apply_virtual_white_texture_env_to_vertices(const G1VK_Context *ctx, G1VK_StageVertex *vertices, uint32_t vertex_count, uint32_t unit_index) {
    if (!ctx || !vertices || vertex_count == 0u) {
        return;
    }
    if (unit_index >= G1VK_MAX_TEXTURE_UNITS) { unit_index = 0u; }
    const G1VK_TextureUnit *unit = &ctx->texture_units[unit_index];
    for (uint32_t i = 0u; i < vertex_count; ++i) {
        apply_virtual_white_texture_env_to_vertex(unit, &vertices[i]);
    }
}


static void apply_real_texture_env_preprocess_to_vertices(const G1VK_Context *ctx, G1VK_FastTexEnvOp op, G1VK_StageVertex *vertices, uint32_t vertex_count, uint32_t unit_index) {
    if (!ctx || !vertices || vertex_count == 0u) {
        return;
    }
    if (op == G1VK_FAST_TEXENV_REPLACE ||
        op == G1VK_FAST_TEXENV_REPLACE_ATEST_GT0) {
        for (uint32_t i = 0u; i < vertex_count; ++i) {
            vertices[i].color[0] = 1.0f;
            vertices[i].color[1] = 1.0f;
            vertices[i].color[2] = 1.0f;
            vertices[i].color[3] = 1.0f;
        }
        return;
    }
    if (op == G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE ||
        op == G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE_ATEST_GT0 ||
        op == G1VK_FAST_TEXENV_DECAL_OPAQUE ||
        op == G1VK_FAST_TEXENV_DECAL_OPAQUE_ATEST_GT0) {
        for (uint32_t i = 0u; i < vertex_count; ++i) {
            vertices[i].color[0] = 1.0f;
            vertices[i].color[1] = 1.0f;
            vertices[i].color[2] = 1.0f;
            vertices[i].color[3] = clamp01f(vertices[i].color[3]);
        }
        return;
    }
    if (op == G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE ||
        op == G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE_ATEST_GT0) {
        for (uint32_t i = 0u; i < vertex_count; ++i) {
            vertices[i].color[0] = clamp01f(vertices[i].color[0]);
            vertices[i].color[1] = clamp01f(vertices[i].color[1]);
            vertices[i].color[2] = clamp01f(vertices[i].color[2]);
            vertices[i].color[3] = 1.0f;
        }
        return;
    }
    if (op != G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE &&
        op != G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE_ATEST_GT0 &&
        op != G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE &&
        op != G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE_ATEST_GT0) {
        return;
    }
    if (unit_index >= G1VK_MAX_TEXTURE_UNITS) { unit_index = 0u; }
    const G1VK_TextureUnit *unit = &ctx->texture_units[unit_index];
    bool constant_addend = (unit->source_rgb[0] == GL_CONSTANT && unit->source_rgb[1] == GL_TEXTURE) ||
                           (unit->source_rgb[1] == GL_CONSTANT && unit->source_rgb[0] == GL_TEXTURE);
    bool alpha_replace_texture = (op == G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE ||
                                  op == G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE_ATEST_GT0);
    if (constant_addend) {
        GLfloat r = clamp01f(unit->env_color[0]);
        GLfloat g = clamp01f(unit->env_color[1]);
        GLfloat b = clamp01f(unit->env_color[2]);
        for (uint32_t i = 0u; i < vertex_count; ++i) {
            vertices[i].color[0] = r;
            vertices[i].color[1] = g;
            vertices[i].color[2] = b;
            vertices[i].color[3] = alpha_replace_texture ? 1.0f : clamp01f(vertices[i].color[3]);
        }
    } else {
        for (uint32_t i = 0u; i < vertex_count; ++i) {
            vertices[i].color[0] = clamp01f(vertices[i].color[0]);
            vertices[i].color[1] = clamp01f(vertices[i].color[1]);
            vertices[i].color[2] = clamp01f(vertices[i].color[2]);
            vertices[i].color[3] = alpha_replace_texture ? 1.0f : clamp01f(vertices[i].color[3]);
        }
    }
}


static bool alpha_test_gt_zero_shader_compatible(const G1VK_Context *ctx) {
    if (!ctx || (ctx->enabled_caps & G1VK_CAP_ALPHA_TEST) == 0u) {
        return false;
    }
    /* The shader variants implement the exact GL_ALPHA_TEST path for the common
     * GLES1 mask idiom glAlphaFunc(GL_GREATER, 0): discard fragments whose final
     * alpha is zero, keep everything else.  Do not use the discard shader for
     * GL_GEQUAL, because zero-alpha fragments are specified to pass when ref is
     * zero; that case may still be approximated only when blending makes the
     * difference invisible.
     */
    return ctx->alpha_func == GL_GREATER &&
           ctx->alpha_ref <= (1.0f / 255.0f + 0.0001f);
}

static bool fast_texenv_op_has_alpha_test_shader(G1VK_FastTexEnvOp op) {
    switch (op) {
        case G1VK_FAST_TEXENV_MODULATE_ATEST_GT0:
        case G1VK_FAST_TEXENV_REPLACE_ATEST_GT0:
        case G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE_ATEST_GT0:
        case G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE_ATEST_GT0:
        case G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE_ATEST_GT0:
        case G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE_ATEST_GT0:
        case G1VK_FAST_TEXENV_DECAL_OPAQUE_ATEST_GT0:
            return true;
        default:
            return false;
    }
}

static G1VK_FastTexEnvOp texture_env_op_with_alpha_test(const G1VK_Context *ctx, G1VK_FastTexEnvOp op) {
    if (!alpha_test_gt_zero_shader_compatible(ctx)) {
        return op;
    }
    switch (op) {
        case G1VK_FAST_TEXENV_MODULATE:
            return G1VK_FAST_TEXENV_MODULATE_ATEST_GT0;
        case G1VK_FAST_TEXENV_REPLACE:
            return G1VK_FAST_TEXENV_REPLACE_ATEST_GT0;
        case G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE:
            return G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_MODULATE_ATEST_GT0;
        case G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE:
            return G1VK_FAST_TEXENV_COMBINE_ADD_ALPHA_REPLACE_ATEST_GT0;
        case G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE:
            return G1VK_FAST_TEXENV_TEX_RGB_REPLACE_ALPHA_MODULATE_ATEST_GT0;
        case G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE:
            return G1VK_FAST_TEXENV_MODULATE_RGB_ALPHA_REPLACE_ATEST_GT0;
        case G1VK_FAST_TEXENV_DECAL_OPAQUE:
            return G1VK_FAST_TEXENV_DECAL_OPAQUE_ATEST_GT0;
        default:
            return op;
    }
}

static bool alpha_compare(GLenum func, GLfloat a, GLfloat ref) {
    switch (func) {
        case GL_NEVER: return false;
        case GL_LESS: return a < ref;
        case GL_EQUAL: return (a >= ref - (1.0f / 255.0f)) && (a <= ref + (1.0f / 255.0f));
        case GL_LEQUAL: return a <= ref;
        case GL_GREATER: return a > ref;
        case GL_NOTEQUAL: return (a < ref - (1.0f / 255.0f)) || (a > ref + (1.0f / 255.0f));
        case GL_GEQUAL: return a >= ref;
        case GL_ALWAYS: return true;
        default: return true;
    }
}

static bool alpha_test_sprite_blend_compatible(const G1VK_Context *ctx, bool real_textured) {
    if (!ctx || !real_textured) {
        return false;
    }
    bool blended = (ctx->enabled_caps & G1VK_CAP_BLEND) != 0u;
    if (!blended) {
        return false;
    }
    if (!((ctx->alpha_func == GL_GREATER || ctx->alpha_func == GL_GEQUAL) && ctx->alpha_ref <= (1.0f / 255.0f + 0.0001f))) {
        return false;
    }
    /* Common GLES1 sprite idiom: alpha-test > 0 plus SRC_ALPHA blending.
     * In that case alpha-zero texels are invisible through blending anyway, so
     * the Vulkan fast path can skip an explicit discard without visible cost.
     */
    return (ctx->blend_src == GL_SRC_ALPHA || ctx->blend_src == GL_SRC_ALPHA_SATURATE) &&
           (ctx->blend_dst == GL_ONE_MINUS_SRC_ALPHA || ctx->blend_dst == GL_ONE);
}

static G1VK_FastAlphaResult fast_alpha_decision(const G1VK_Context *ctx,
                                                const G1VK_StageVertex *vertices,
                                                uint32_t vertex_count,
                                                bool real_textured,
                                                G1VK_FastTexEnvOp env_op) {
    if (!ctx || (ctx->enabled_caps & G1VK_CAP_ALPHA_TEST) == 0u || ctx->alpha_func == GL_ALWAYS) {
        return G1VK_FAST_ALPHA_DRAW;
    }
    if (ctx->alpha_func == GL_NEVER) {
        return G1VK_FAST_ALPHA_SKIP;
    }
    if (alpha_test_sprite_blend_compatible(ctx, real_textured)) {
        return G1VK_FAST_ALPHA_DRAW;
    }
    if (real_textured && fast_texenv_op_has_alpha_test_shader(env_op)) {
        return G1VK_FAST_ALPHA_DRAW;
    }
    if (real_textured || !vertices || vertex_count == 0u) {
        return G1VK_FAST_ALPHA_UNSUPPORTED;
    }
    GLfloat a0 = clamp01f(vertices[0].color[3]);
    for (uint32_t i = 1u; i < vertex_count; ++i) {
        GLfloat ai = clamp01f(vertices[i].color[3]);
        if (ai < a0 - (1.0f / 255.0f) || ai > a0 + (1.0f / 255.0f)) {
            return G1VK_FAST_ALPHA_UNSUPPORTED;
        }
    }
    return alpha_compare(ctx->alpha_func, a0, clamp01f(ctx->alpha_ref)) ? G1VK_FAST_ALPHA_DRAW : G1VK_FAST_ALPHA_SKIP;
}

static bool draw_blend_factor_supported(GLenum f) {
    switch (f) {
        case GL_ZERO:
        case GL_ONE:
        case GL_SRC_COLOR:
        case GL_ONE_MINUS_SRC_COLOR:
        case GL_DST_COLOR:
        case GL_ONE_MINUS_DST_COLOR:
        case GL_SRC_ALPHA:
        case GL_ONE_MINUS_SRC_ALPHA:
        case GL_DST_ALPHA:
        case GL_ONE_MINUS_DST_ALPHA:
        case GL_SRC_ALPHA_SATURATE:
            return true;
        default:
            return false;
    }
}

static bool draw_is_simple_vulkan_candidate(const G1VK_Context *ctx, GLenum base_mode) {
    if (!ctx || !ctx->draw_window_surface) {
        fastpath_log_skip(ctx, "no-window-surface");
        return false;
    }
    if (base_mode != GL_TRIANGLES && base_mode != GL_LINES && base_mode != GL_POINTS) {
        fastpath_log_skip(ctx, "unsupported-topology");
        return false;
    }
    if ((ctx->enabled_caps & G1VK_CAP_BLEND) != 0u &&
        (!draw_blend_factor_supported(ctx->blend_src) || !draw_blend_factor_supported(ctx->blend_dst))) {
        fastpath_log_skip(ctx, "unsupported-blend-factor");
        return false;
    }
    /* Accept fixed-function caps that are provably no-ops for the submitted
     * primitive/state.  These are exact Vulkan replacements because no extra
     * per-fragment work is required.
     */
    GLbitfield unsupported_caps = ctx->enabled_caps & (G1VK_CAP_FOG | G1VK_CAP_LIGHTING);
    if ((ctx->enabled_caps & G1VK_CAP_CULL_FACE) && base_mode == GL_TRIANGLES) {
        unsupported_caps |= G1VK_CAP_CULL_FACE;
    }
    if ((ctx->enabled_caps & G1VK_CAP_POINT_SPRITE) && base_mode == GL_POINTS) {
        unsupported_caps |= G1VK_CAP_POINT_SPRITE;
    }
    if (ctx->enabled_caps & G1VK_CAP_DEPTH_TEST) {
        if (!(ctx->depth_func == GL_ALWAYS && ctx->depth_mask == GL_FALSE)) {
            unsupported_caps |= G1VK_CAP_DEPTH_TEST;
        }
    }
    if (ctx->enabled_caps & G1VK_CAP_STENCIL_TEST) {
        bool stencil_noop = ctx->stencil_func == GL_ALWAYS &&
                            ctx->stencil_fail_op == GL_KEEP &&
                            ctx->stencil_depth_fail_op == GL_KEEP &&
                            ctx->stencil_depth_pass_op == GL_KEEP;
        if (!stencil_noop) {
            unsupported_caps |= G1VK_CAP_STENCIL_TEST;
        }
    }
    if (unsupported_caps) {
        fastpath_log_skip(ctx, "unsupported-fixed-function-state");
        return false;
    }
    for (uint32_t i = 0u; i < G1VK_MAX_CLIP_PLANES; ++i) {
        if (ctx->clip_planes[i].enabled) {
            fastpath_log_skip(ctx, "clip-plane");
            return false;
        }
    }
    uint32_t enabled_texture_units = 0u;
    for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
        if (ctx->texture_units[unit].texture_2d_enabled) {
            enabled_texture_units++;
        }
    }
    G1VK_FastTexturePlan plan;
    if (!fast_texture_plan_for_single_enabled_unit((G1VK_Context *)ctx, &plan)) {
        fastpath_log_skip(ctx, enabled_texture_units > 1u ? "multi-texture" : "texture-env-or-missing-texture");
        return false;
    }
    /* Vulkan colorWriteMask is exact and already part of the pipeline cache key,
     * so non-full glColorMask is no longer a CPU fallback reason.
     */
    if (base_mode == GL_LINES && (ctx->line_width < 0.999f || ctx->line_width > 1.001f)) {
        fastpath_log_skip(ctx, "wide-line");
        return false;
    }
    if (base_mode == GL_POINTS && (ctx->point_size_array.enabled || ctx->point_size < 0.999f || ctx->point_size > 1.001f)) {
        fastpath_log_skip(ctx, "point-size");
        return false;
    }
    return true;
}

static bool make_vulkan_clip_vertices(const G1VK_Context *ctx, const G1VK_StageVertex *src, uint32_t count, G1VK_StageVertex **out) {
    G1VK_StageVertex *dst = (G1VK_StageVertex *)malloc((size_t)count * sizeof(*dst));
    if (!dst) {
        return false;
    }
    GLfloat mv[16];
    GLfloat mvp[16];
    memcpy(mv, ctx->modelview.data[ctx->modelview.depth - 1u], sizeof(mv));
    g1vk_matrix_multiply(mvp, ctx->projection.data[ctx->projection.depth - 1u], mv);
    for (uint32_t i = 0u; i < count; ++i) {
        dst[i] = src[i];
        GLfloat clip[4];
        draw_mat4_vec4_mul(mvp, src[i].position, clip);
        /* Vulkan clips/depth-tests in a zero-to-one depth range. GLES uses
         * minus-one-to-one clip Z. Convert in clip space so perspective W is
         * preserved: z_vk = 0.5 * (z_gl + w).
         */
        clip[2] = 0.5f * (clip[2] + clip[3]);
        memcpy(dst[i].position, clip, sizeof(clip));
    }
    *out = dst;
    return true;
}


G1VK_EXPORT void g1vk_vk_frame_reset(G1VK_Context *ctx) {
    if (!ctx) {
        return;
    }
    ctx->vk_frame_vertex_count = 0u;
    ctx->vk_frame_index_count = 0u;
    ctx->vk_frame_draw_count = 0u;
    ctx->vk_frame_cpu_fallback = false;
    ctx->vk_last_fastpath_skip_reason[0] = '\0';
}

static bool grow_array(void **ptr, uint32_t elem_size, uint32_t *capacity, uint32_t needed) {
    if (needed <= *capacity) {
        return true;
    }
    uint32_t new_cap = *capacity ? *capacity : 256u;
    while (new_cap < needed) {
        if (new_cap > (UINT32_MAX / 2u)) {
            return false;
        }
        new_cap *= 2u;
    }
    void *np = realloc(*ptr, (size_t)new_cap * (size_t)elem_size);
    if (!np) {
        return false;
    }
    *ptr = np;
    *capacity = new_cap;
    return true;
}

static bool window_vulkan_fast_enabled(void) {
    const char *v = getenv("G1VK_DISABLE_VULKAN_DRAWS");
    if (v && *v && strcmp(v, "0") != 0) {
        return false;
    }
    return true;
}

G1VK_EXPORT bool g1vk_vk_frame_append_draw(G1VK_Context *ctx, GLenum lowered_mode, const G1VK_StageVertex *vertices, uint32_t vertex_count, const uint32_t *indices, uint32_t index_count) {
    if (!ctx || !ctx->draw_window_surface || !vertices || !indices || vertex_count == 0u || index_count == 0u || ctx->vk_frame_cpu_fallback) {
        return false;
    }
    if (!window_vulkan_fast_enabled() || !ctx->vk.ready) {
        return false;
    }
    G1VK_FastTexturePlan tex_plan;
    if (!fast_texture_plan_for_single_enabled_unit(ctx, &tex_plan)) {
        fastpath_log_skip(ctx, "texture-env-or-missing-texture");
        return false;
    }
    tex_plan.env_op = texture_env_op_with_alpha_test(ctx, tex_plan.env_op);
    bool textured = tex_plan.kind == G1VK_FAST_TEX_REAL;
    GLuint tex_name = textured ? tex_plan.texture_name : 0u;
    if (textured) {
        /* The Vulkan window path must not discover/upload textures while a
         * swapchain image is already acquired or while the render-pass command
         * buffer is being recorded. That was the 2.9 hang with SDL2 when the
         * game first drew logos.png: g1vk_vk_texture_ensure() records a
         * one-shot transfer on the shared command buffer, so doing it from the
         * present path nested command-buffer usage and could leave an acquired
         * swapchain image unpresented. Pre-upload here; if it fails, the caller
         * falls back immediately to the CPU correctness renderer.
         */
        if (!g1vk_vk_texture_ensure(ctx, tex_plan.tex)) {
            return false;
        }
    }
    G1VK_StageVertex *vk_vertices = NULL;
    if (!make_vulkan_clip_vertices(ctx, vertices, vertex_count, &vk_vertices)) {
        return false;
    }
    if (textured) {
        copy_active_texcoord_to_shader_slot0(vk_vertices, vertex_count, tex_plan.unit_index);
        apply_real_texture_env_preprocess_to_vertices(ctx, tex_plan.env_op, vk_vertices, vertex_count, tex_plan.unit_index);
    } else if (tex_plan.kind == G1VK_FAST_TEX_WHITE) {
        copy_active_texcoord_to_shader_slot0(vk_vertices, vertex_count, tex_plan.unit_index);
        apply_virtual_white_texture_env_to_vertices(ctx, vk_vertices, vertex_count, tex_plan.unit_index);
    }
    G1VK_FastAlphaResult alpha = fast_alpha_decision(ctx, vk_vertices, vertex_count, textured, tex_plan.env_op);
    if (alpha == G1VK_FAST_ALPHA_UNSUPPORTED) {
        free(vk_vertices);
        fastpath_log_skip(ctx, "alpha-test");
        return false;
    }
    if (alpha == G1VK_FAST_ALPHA_SKIP) {
        free(vk_vertices);
        return true;
    }
    bool alpha_approx = alpha_test_sprite_blend_compatible(ctx, textured);
    uint32_t first_vertex = ctx->vk_frame_vertex_count;
    uint32_t first_index = ctx->vk_frame_index_count;
    if (!grow_array((void **)&ctx->vk_frame_vertices, (uint32_t)sizeof(ctx->vk_frame_vertices[0]), &ctx->vk_frame_vertex_capacity, first_vertex + vertex_count) ||
        !grow_array((void **)&ctx->vk_frame_indices, (uint32_t)sizeof(ctx->vk_frame_indices[0]), &ctx->vk_frame_index_capacity, first_index + index_count) ||
        !grow_array((void **)&ctx->vk_frame_draws, (uint32_t)sizeof(ctx->vk_frame_draws[0]), &ctx->vk_frame_draw_capacity, ctx->vk_frame_draw_count + 1u)) {
        free(vk_vertices);
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return false;
    }
    memcpy(&ctx->vk_frame_vertices[first_vertex], vk_vertices, (size_t)vertex_count * sizeof(vk_vertices[0]));
    free(vk_vertices);
    for (uint32_t i = 0u; i < index_count; ++i) {
        if (indices[i] >= vertex_count) {
            ctx->vk_frame_vertex_count = first_vertex;
            ctx->vk_frame_index_count = first_index;
            return false;
        }
        ctx->vk_frame_indices[first_index + i] = first_vertex + indices[i];
    }
    G1VK_VkQueuedDraw *cmd = &ctx->vk_frame_draws[ctx->vk_frame_draw_count++];
    memset(cmd, 0, sizeof(*cmd));
    cmd->lowered_mode = lowered_mode;
    cmd->first_index = first_index;
    cmd->index_count = index_count;
    cmd->textured = textured;
    cmd->texture_name = tex_name;
    cmd->texture_env_op = tex_plan.env_op;
    cmd->blend_enable = (ctx->enabled_caps & G1VK_CAP_BLEND) != 0u;
    cmd->blend_src = ctx->blend_src;
    cmd->blend_dst = ctx->blend_dst;
    for (uint32_t i = 0u; i < 4u; ++i) {
        cmd->color_mask[i] = ctx->color_mask[i];
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        cmd->viewport[i] = ctx->viewport[i];
        cmd->scissor[i] = ctx->scissor[i];
    }
    cmd->scissor_enable = (ctx->enabled_caps & G1VK_CAP_SCISSOR_TEST) != 0u;
    cmd->alpha_test_approx = alpha_approx;
    if (cmd->alpha_test_approx) {
        ctx->vk_fastpath_alpha_approx_draws++;
    }
    ctx->vk_frame_vertex_count = first_vertex + vertex_count;
    ctx->vk_frame_index_count = first_index + index_count;
    ctx->draw_window_surface->direct_gpu_draw_pending = true;
    ctx->vk_fastpath_queued_draws++;
    g1vk_profile_note_gpu_queued_draw(ctx, vertex_count, index_count);
    return true;
}


G1VK_EXPORT bool g1vk_vk_frame_append_pretransformed_draw(G1VK_Context *ctx, GLenum lowered_mode, const G1VK_StageVertex *vertices, uint32_t vertex_count, const uint32_t *indices, uint32_t index_count) {
    if (!ctx || !ctx->draw_window_surface || !vertices || !indices || vertex_count == 0u || index_count == 0u || ctx->vk_frame_cpu_fallback) {
        return false;
    }
    if (!window_vulkan_fast_enabled() || !ctx->vk.ready) {
        return false;
    }
    G1VK_FastTexturePlan tex_plan;
    if (!fast_texture_plan_for_single_enabled_unit(ctx, &tex_plan)) {
        fastpath_log_skip(ctx, "texture-env-or-missing-texture");
        return false;
    }
    tex_plan.env_op = texture_env_op_with_alpha_test(ctx, tex_plan.env_op);
    bool textured = tex_plan.kind == G1VK_FAST_TEX_REAL;
    GLuint tex_name = textured ? tex_plan.texture_name : 0u;
    if (textured) {
        /* Same rule as the normal staged draw path: upload/descriptor creation
         * must happen before eglSwapBuffers acquires a swapchain image.
         */
        if (!g1vk_vk_texture_ensure(ctx, tex_plan.tex)) {
            return false;
        }
    }
    G1VK_StageVertex *vk_vertices = (G1VK_StageVertex *)malloc((size_t)vertex_count * sizeof(vertices[0]));
    if (!vk_vertices) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return false;
    }
    memcpy(vk_vertices, vertices, (size_t)vertex_count * sizeof(vertices[0]));
    if (textured) {
        copy_active_texcoord_to_shader_slot0(vk_vertices, vertex_count, tex_plan.unit_index);
        apply_real_texture_env_preprocess_to_vertices(ctx, tex_plan.env_op, vk_vertices, vertex_count, tex_plan.unit_index);
    } else if (tex_plan.kind == G1VK_FAST_TEX_WHITE) {
        copy_active_texcoord_to_shader_slot0(vk_vertices, vertex_count, tex_plan.unit_index);
        apply_virtual_white_texture_env_to_vertices(ctx, vk_vertices, vertex_count, tex_plan.unit_index);
    }
    G1VK_FastAlphaResult alpha = fast_alpha_decision(ctx, vk_vertices, vertex_count, textured, tex_plan.env_op);
    if (alpha == G1VK_FAST_ALPHA_UNSUPPORTED) {
        free(vk_vertices);
        fastpath_log_skip(ctx, "alpha-test");
        return false;
    }
    if (alpha == G1VK_FAST_ALPHA_SKIP) {
        free(vk_vertices);
        return true;
    }
    bool alpha_approx = alpha_test_sprite_blend_compatible(ctx, textured);
    uint32_t first_vertex = ctx->vk_frame_vertex_count;
    uint32_t first_index = ctx->vk_frame_index_count;
    if (!grow_array((void **)&ctx->vk_frame_vertices, (uint32_t)sizeof(ctx->vk_frame_vertices[0]), &ctx->vk_frame_vertex_capacity, first_vertex + vertex_count) ||
        !grow_array((void **)&ctx->vk_frame_indices, (uint32_t)sizeof(ctx->vk_frame_indices[0]), &ctx->vk_frame_index_capacity, first_index + index_count) ||
        !grow_array((void **)&ctx->vk_frame_draws, (uint32_t)sizeof(ctx->vk_frame_draws[0]), &ctx->vk_frame_draw_capacity, ctx->vk_frame_draw_count + 1u)) {
        free(vk_vertices);
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return false;
    }
    memcpy(&ctx->vk_frame_vertices[first_vertex], vk_vertices, (size_t)vertex_count * sizeof(vk_vertices[0]));
    free(vk_vertices);
    for (uint32_t i = 0u; i < index_count; ++i) {
        if (indices[i] >= vertex_count) {
            ctx->vk_frame_vertex_count = first_vertex;
            ctx->vk_frame_index_count = first_index;
            return false;
        }
        ctx->vk_frame_indices[first_index + i] = first_vertex + indices[i];
    }
    G1VK_VkQueuedDraw *cmd = &ctx->vk_frame_draws[ctx->vk_frame_draw_count++];
    memset(cmd, 0, sizeof(*cmd));
    cmd->lowered_mode = lowered_mode;
    cmd->first_index = first_index;
    cmd->index_count = index_count;
    cmd->textured = textured;
    cmd->texture_name = tex_name;
    cmd->texture_env_op = tex_plan.env_op;
    cmd->blend_enable = (ctx->enabled_caps & G1VK_CAP_BLEND) != 0u;
    cmd->blend_src = ctx->blend_src;
    cmd->blend_dst = ctx->blend_dst;
    for (uint32_t i = 0u; i < 4u; ++i) { cmd->color_mask[i] = ctx->color_mask[i]; }
    for (uint32_t i = 0u; i < 4u; ++i) { cmd->viewport[i] = ctx->viewport[i]; cmd->scissor[i] = ctx->scissor[i]; }
    cmd->scissor_enable = (ctx->enabled_caps & G1VK_CAP_SCISSOR_TEST) != 0u;
    cmd->alpha_test_approx = alpha_approx;
    if (cmd->alpha_test_approx) { ctx->vk_fastpath_alpha_approx_draws++; }
    ctx->vk_frame_vertex_count = first_vertex + vertex_count;
    ctx->vk_frame_index_count = first_index + index_count;
    ctx->draw_window_surface->direct_gpu_draw_pending = true;
    ctx->vk_fastpath_queued_draws++;
    g1vk_profile_note_gpu_queued_draw(ctx, vertex_count, index_count);
    return true;
}

static bool upload_staged(G1VK_Context *ctx, GLenum original_mode, GLenum base_mode, const G1VK_StageVertex *vertices, uint32_t vertex_count, const uint32_t *indices, uint32_t index_count) {
    size_t vertex_bytes = (size_t)vertex_count * sizeof(vertices[0]);
    size_t index_bytes = (size_t)index_count * sizeof(indices[0]);
    bool direct_candidate = draw_is_simple_vulkan_candidate(ctx, base_mode);
    bool queued_window_gpu_draw = false;
    bool need_gpu_staging = direct_candidate && ctx->draw_window_surface == NULL;
    if (direct_candidate && ctx->draw_window_surface) {
        uint64_t q_begin = g1vk_profile_now_ns();
        queued_window_gpu_draw = g1vk_vk_frame_append_draw(ctx, base_mode, vertices, vertex_count, indices, index_count);
        g1vk_profile_add_ns(ctx, &ctx->profile.vk_queue_build_ns, q_begin);
    }
    G1VK_StageVertex *vk_vertices = NULL;
    const G1VK_StageVertex *upload_vertices = vertices;
    if (need_gpu_staging && vertex_bytes > 0u) {
        if (make_vulkan_clip_vertices(ctx, vertices, vertex_count, &vk_vertices)) {
            upload_vertices = vk_vertices;
        } else {
            direct_candidate = false;
        }
    }
    if (need_gpu_staging && vertex_bytes > 0u) {
        (void)g1vk_gpu_buffer_upload(ctx, &ctx->transient_vertices,
                                     VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     upload_vertices, vertex_bytes);
    }
    if (need_gpu_staging && index_bytes > 0u) {
        (void)g1vk_gpu_buffer_upload(ctx, &ctx->transient_indices,
                                     VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     indices, index_bytes);
    }
    free(vk_vertices);
    ctx->last_draw.serial = ctx->draw_calls + 1u;
    ctx->last_draw.original_mode = original_mode;
    ctx->last_draw.lowered_mode = base_mode;
    ctx->last_draw.vertex_count = vertex_count;
    ctx->last_draw.index_count = index_count;
    ctx->last_draw.indexed = index_count > 0u;
    ctx->last_draw.vertex_bytes = vertex_bytes;
    ctx->last_draw.index_bytes = index_bytes;

    if (!queued_window_gpu_draw) {
        if (g1vk_cpu_fallbacks_disabled(ctx)) {
            const char *reason = g1vk_last_fastpath_skip_reason(ctx);
            if (!reason || strcmp(reason, "unimplemented") == 0) {
                if (!ctx || !ctx->draw_window_surface) { reason = "no-window-surface"; }
                else if (!ctx->vk.ready) { reason = "vulkan-not-ready"; }
                else { reason = "unimplemented-draw"; }
            }
            g1vk_warn_unimplemented_cpu_fallback(ctx, "glDrawArrays/glDrawElements", reason);
            if (ctx && ctx->draw_window_surface) {
                ctx->vk_fastpath_fallback_draws++;
            }
            return true;
        }
        uint64_t raster_begin = g1vk_profile_now_ns();
        g1vk_raster_draw(ctx, base_mode, vertices, vertex_count, indices, index_count);
        g1vk_profile_add_ns(ctx, &ctx->profile.draw_raster_ns, raster_begin);
        g1vk_profile_note_cpu_fallback_draw(ctx, vertex_count, index_count);
        if (ctx->draw_window_surface) {
            ctx->vk_fastpath_fallback_draws++;
            g1vk_vk_frame_reset(ctx);
            ctx->vk_frame_cpu_fallback = true;
            g1vk_vk_window_surface_note_cpu_fallback(ctx->draw_window_surface);
        }
    }
    return true;
}

bool g1vk_stage_draw_arrays(G1VK_Context *ctx, GLenum mode, GLint first, GLsizei count) {
    uint64_t staged_before = ctx ? ctx->staged_client_bytes : 0u;
    G1VK_StageVertex *vertices = NULL;
    uint32_t vertex_count = 0u;
    uint64_t stage_begin = g1vk_profile_now_ns();
    if (!stage_vertices(ctx, first, count, &vertices, &vertex_count)) {
        return false;
    }
    g1vk_profile_add_ns(ctx, &ctx->profile.draw_stage_ns, stage_begin);
    if (ctx && ctx->profile_enabled && ctx->staged_client_bytes >= staged_before) {
        ctx->profile.staged_client_bytes += ctx->staged_client_bytes - staged_before;
    }

    uint64_t lower_begin = g1vk_profile_now_ns();
    uint32_t input_count = (uint32_t)count;
    uint32_t output_count = lowered_index_count(mode, input_count);
    uint32_t *src = (uint32_t *)malloc((size_t)input_count * sizeof(*src));
    uint32_t *lowered = output_count ? (uint32_t *)malloc((size_t)output_count * sizeof(*lowered)) : NULL;
    if (!src || (output_count && !lowered)) {
        free(vertices);
        free(src);
        free(lowered);
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return false;
    }
    for (uint32_t i = 0; i < input_count; ++i) {
        src[i] = i;
    }
    uint32_t actual_index_count = 0u;
    if (!lower_indices(mode, src, input_count, lowered, &actual_index_count)) {
        free(vertices);
        free(src);
        free(lowered);
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return false;
    }
    g1vk_profile_add_ns(ctx, &ctx->profile.draw_lower_ns, lower_begin);
    bool ok = upload_staged(ctx, mode, lowered_mode(mode), vertices, vertex_count, lowered, actual_index_count);
    free(vertices);
    free(src);
    free(lowered);
    return ok;
}

static bool read_element_indices(G1VK_Context *ctx, GLsizei count, GLenum type, const GLvoid *indices, uint32_t **out_indices, uint32_t *out_max_index) {
    size_t index_size = g1vk_type_size(type);
    const uint8_t *index_data = NULL;
    if (ctx->bound_element_array_buffer != 0u) {
        G1VK_Buffer *buf = g1vk_buffer_lookup_live(ctx, ctx->bound_element_array_buffer);
        uintptr_t offset = (uintptr_t)indices;
        size_t need = (size_t)count * index_size;
        if (!buf || !buf->shadow || offset + need > (uintptr_t)buf->size) {
            g1vk_set_error(ctx, GL_INVALID_OPERATION);
            return false;
        }
        index_data = buf->shadow + offset;
    } else {
        if (!indices) {
            g1vk_set_error(ctx, GL_INVALID_OPERATION);
            return false;
        }
        index_data = (const uint8_t *)indices;
        ctx->staged_client_bytes += (size_t)count * index_size;
    }

    uint32_t *decoded = (uint32_t *)malloc((size_t)count * sizeof(*decoded));
    if (!decoded) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return false;
    }

    uint32_t max_index = 0u;
    if (type == GL_UNSIGNED_BYTE) {
        for (GLsizei i = 0; i < count; ++i) {
            decoded[i] = index_data[i];
            if (decoded[i] > max_index) {
                max_index = decoded[i];
            }
        }
    } else {
        for (GLsizei i = 0; i < count; ++i) {
            GLushort v;
            memcpy(&v, index_data + (size_t)i * sizeof(v), sizeof(v));
            decoded[i] = v;
            if (decoded[i] > max_index) {
                max_index = decoded[i];
            }
        }
    }
    *out_indices = decoded;
    *out_max_index = max_index;
    return true;
}

bool g1vk_stage_draw_elements(G1VK_Context *ctx, GLenum mode, GLsizei count, GLenum type, const GLvoid *indices) {
    uint64_t staged_before = ctx ? ctx->staged_client_bytes : 0u;
    uint64_t lower_begin = g1vk_profile_now_ns();
    uint32_t *decoded = NULL;
    uint32_t max_index = 0u;
    if (!read_element_indices(ctx, count, type, indices, &decoded, &max_index)) {
        return false;
    }
    if (max_index > (uint32_t)INT_MAX - 1u) {
        free(decoded);
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return false;
    }
    G1VK_StageVertex *vertices = NULL;
    uint32_t vertex_count = 0u;
    uint64_t stage_begin = g1vk_profile_now_ns();
    if (!stage_vertices(ctx, 0, (GLsizei)max_index + 1, &vertices, &vertex_count)) {
        free(decoded);
        return false;
    }
    g1vk_profile_add_ns(ctx, &ctx->profile.draw_stage_ns, stage_begin);
    if (ctx && ctx->profile_enabled && ctx->staged_client_bytes >= staged_before) {
        ctx->profile.staged_client_bytes += ctx->staged_client_bytes - staged_before;
    }

    uint32_t output_count = lowered_index_count(mode, (uint32_t)count);
    uint32_t *lowered = output_count ? (uint32_t *)malloc((size_t)output_count * sizeof(*lowered)) : NULL;
    if (output_count && !lowered) {
        free(decoded);
        free(vertices);
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return false;
    }
    uint32_t actual_index_count = 0u;
    if (!lower_indices(mode, decoded, (uint32_t)count, lowered, &actual_index_count)) {
        free(decoded);
        free(vertices);
        free(lowered);
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return false;
    }
    g1vk_profile_add_ns(ctx, &ctx->profile.draw_lower_ns, lower_begin);
    bool ok = upload_staged(ctx, mode, lowered_mode(mode), vertices, vertex_count, lowered, actual_index_count);
    free(decoded);
    free(vertices);
    free(lowered);
    return ok;
}

void g1vk_draw_arrays_impl(G1VK_Context *ctx, GLenum mode, GLint first, GLsizei count) {
    if (!ctx) {
        return;
    }
    if (first < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!validate_common_draw(ctx, mode, count)) {
        return;
    }
    if (!g1vk_fbo_bound_complete(ctx)) {
        g1vk_set_error(ctx, GL_INVALID_FRAMEBUFFER_OPERATION_OES);
        return;
    }
    if (!g1vk_stage_draw_arrays(ctx, mode, first, count)) {
        return;
    }
    g1vk_context_note_draw(ctx);
    g1vk_fbo_mark_bound_attachments_dirty(ctx);

    ctx->draw_calls++;
    g1vk_profile_note_draw_call(ctx, false, ctx->last_draw.vertex_count, ctx->last_draw.index_count);
    if (ctx->log_draws) {
        fprintf(stderr,
                "gles1vk: draw_arrays mode=%s first=%d count=%d lowered=%s v=%u i=%u vk=%s draws=%llu staged_client=%llu\n",
                g1vk_enum_name(mode), first, count, g1vk_enum_name(ctx->last_draw.lowered_mode),
                ctx->last_draw.vertex_count, ctx->last_draw.index_count,
                ctx->vk.ready ? "ready" : "unavailable",
                (unsigned long long)ctx->draw_calls,
                (unsigned long long)ctx->staged_client_bytes);
    }
    /* The staged buffers are now in canonical fixed-function input format.
     * Pipeline/shader command emission can consume ctx->transient_vertices and
     * ctx->transient_indices once an EGL surface/render pass exists.
     */
}

void g1vk_draw_elements_impl(G1VK_Context *ctx, GLenum mode, GLsizei count, GLenum type, const GLvoid *indices) {
    if (!ctx) {
        return;
    }
    if (!validate_common_draw(ctx, mode, count)) {
        return;
    }
    if (!g1vk_fbo_bound_complete(ctx)) {
        g1vk_set_error(ctx, GL_INVALID_FRAMEBUFFER_OPERATION_OES);
        return;
    }
    if (!g1vk_validate_index_type(type)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!g1vk_stage_draw_elements(ctx, mode, count, type, indices)) {
        return;
    }
    g1vk_context_note_draw(ctx);
    g1vk_fbo_mark_bound_attachments_dirty(ctx);

    ctx->draw_calls++;
    g1vk_profile_note_draw_call(ctx, true, ctx->last_draw.vertex_count, ctx->last_draw.index_count);
    if (ctx->log_draws) {
        fprintf(stderr,
                "gles1vk: draw_elements mode=%s count=%d type=0x%x lowered=%s v=%u i=%u vk=%s draws=%llu staged_client=%llu\n",
                g1vk_enum_name(mode), count, type, g1vk_enum_name(ctx->last_draw.lowered_mode),
                ctx->last_draw.vertex_count, ctx->last_draw.index_count,
                ctx->vk.ready ? "ready" : "unavailable",
                (unsigned long long)ctx->draw_calls,
                (unsigned long long)ctx->staged_client_bytes);
    }
}

G1VK_EXPORT void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    g1vk_draw_arrays_impl(g1vk_get_context(), mode, first, count);
}

G1VK_EXPORT void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices) {
    g1vk_draw_elements_impl(g1vk_get_context(), mode, count, type, indices);
}
