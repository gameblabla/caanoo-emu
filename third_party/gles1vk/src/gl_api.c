#include "gles1vk_internal.h"

#include <string.h>

bool g1vk_valid_array_type(GLenum type) {
    switch (type) {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
        case GL_FIXED:
        case GL_FLOAT:
            return true;
        default:
            return false;
    }
}

size_t g1vk_type_size(GLenum type) {
    switch (type) {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:
            return 1u;
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
            return 2u;
        case GL_FIXED:
        case GL_FLOAT:
            return 4u;
        default:
            return 0u;
    }
}

bool g1vk_validate_draw_mode(GLenum mode) {
    switch (mode) {
        case GL_POINTS:
        case GL_LINES:
        case GL_LINE_LOOP:
        case GL_LINE_STRIP:
        case GL_TRIANGLES:
        case GL_TRIANGLE_STRIP:
        case GL_TRIANGLE_FAN:
            return true;
        default:
            return false;
    }
}

bool g1vk_validate_index_type(GLenum type) {
    return type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_SHORT;
}

bool g1vk_validate_compare_func(GLenum func) {
    switch (func) {
        case GL_NEVER:
        case GL_LESS:
        case GL_EQUAL:
        case GL_LEQUAL:
        case GL_GREATER:
        case GL_NOTEQUAL:
        case GL_GEQUAL:
        case GL_ALWAYS:
            return true;
        default:
            return false;
    }
}

bool g1vk_validate_stencil_op(GLenum op) {
    switch (op) {
        case GL_KEEP:
        case GL_ZERO:
        case GL_REPLACE:
        case GL_INCR:
        case GL_DECR:
        case GL_INVERT:
            return true;
        default:
            return false;
    }
}

bool g1vk_validate_blend_factor(GLenum factor, bool source) {
    switch (factor) {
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
            return true;
        case GL_SRC_ALPHA_SATURATE:
            return source;
        default:
            return false;
    }
}

const char *g1vk_enum_name(GLenum value) {
    switch (value) {
        case GL_POINTS: return "GL_POINTS";
        case GL_LINES: return "GL_LINES";
        case GL_LINE_LOOP: return "GL_LINE_LOOP";
        case GL_LINE_STRIP: return "GL_LINE_STRIP";
        case GL_TRIANGLES: return "GL_TRIANGLES";
        case GL_TRIANGLE_STRIP: return "GL_TRIANGLE_STRIP";
        case GL_TRIANGLE_FAN: return "GL_TRIANGLE_FAN";
        case GL_ARRAY_BUFFER: return "GL_ARRAY_BUFFER";
        case GL_ELEMENT_ARRAY_BUFFER: return "GL_ELEMENT_ARRAY_BUFFER";
        case GL_VERTEX_ARRAY: return "GL_VERTEX_ARRAY";
        case GL_NORMAL_ARRAY: return "GL_NORMAL_ARRAY";
        case GL_COLOR_ARRAY: return "GL_COLOR_ARRAY";
        case GL_TEXTURE_COORD_ARRAY: return "GL_TEXTURE_COORD_ARRAY";
        default: return "UNKNOWN";
    }
}

static bool is_light_cap(GLenum cap, uint32_t *index) {
    if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + G1VK_MAX_LIGHTS) {
        if (index) {
            *index = (uint32_t)(cap - GL_LIGHT0);
        }
        return true;
    }
    return false;
}

static bool is_clip_plane_cap(GLenum cap, uint32_t *index) {
    if (cap >= GL_CLIP_PLANE0 && cap < GL_CLIP_PLANE0 + G1VK_MAX_CLIP_PLANES) {
        if (index) {
            *index = (uint32_t)(cap - GL_CLIP_PLANE0);
        }
        return true;
    }
    return false;
}

static bool cap_known(GLenum cap) {
    if (is_light_cap(cap, NULL) || is_clip_plane_cap(cap, NULL)) {
        return true;
    }
    switch (cap) {
        case GL_TEXTURE_2D:
        case GL_BLEND:
        case GL_CULL_FACE:
        case GL_DEPTH_TEST:
        case GL_STENCIL_TEST:
        case GL_SCISSOR_TEST:
        case GL_ALPHA_TEST:
        case GL_FOG:
        case GL_LIGHTING:
        case GL_DITHER:
        case GL_NORMALIZE:
        case GL_RESCALE_NORMAL:
        case GL_COLOR_MATERIAL:
        case GL_POLYGON_OFFSET_FILL:
        case GL_POINT_SPRITE_OES:
        case GL_POINT_SMOOTH:
        case GL_LINE_SMOOTH:
        case GL_MULTISAMPLE:
        case GL_SAMPLE_ALPHA_TO_COVERAGE:
        case GL_SAMPLE_ALPHA_TO_ONE:
        case GL_SAMPLE_COVERAGE:
        case GL_COLOR_LOGIC_OP:
            return true;
        default:
            return false;
    }
}

static uint32_t cap_bit(GLenum cap) {
    switch (cap) {
        case GL_TEXTURE_2D: return G1VK_CAP_TEXTURE_2D;
        case GL_BLEND: return G1VK_CAP_BLEND;
        case GL_CULL_FACE: return G1VK_CAP_CULL_FACE;
        case GL_DEPTH_TEST: return G1VK_CAP_DEPTH_TEST;
        case GL_STENCIL_TEST: return G1VK_CAP_STENCIL_TEST;
        case GL_SCISSOR_TEST: return G1VK_CAP_SCISSOR_TEST;
        case GL_ALPHA_TEST: return G1VK_CAP_ALPHA_TEST;
        case GL_FOG: return G1VK_CAP_FOG;
        case GL_LIGHTING: return G1VK_CAP_LIGHTING;
        case GL_DITHER: return G1VK_CAP_DITHER;
        case GL_NORMALIZE: return G1VK_CAP_NORMALIZE;
        case GL_RESCALE_NORMAL: return G1VK_CAP_RESCALE_NORMAL;
        case GL_COLOR_MATERIAL: return G1VK_CAP_COLOR_MATERIAL;
        case GL_POLYGON_OFFSET_FILL: return G1VK_CAP_POLYGON_OFFSET_FILL;
        case GL_POINT_SPRITE_OES: return G1VK_CAP_POINT_SPRITE;
        case GL_POINT_SMOOTH: return G1VK_CAP_POINT_SMOOTH;
        case GL_LINE_SMOOTH: return G1VK_CAP_LINE_SMOOTH;
        case GL_MULTISAMPLE: return G1VK_CAP_MULTISAMPLE;
        case GL_SAMPLE_ALPHA_TO_COVERAGE: return G1VK_CAP_SAMPLE_ALPHA_TO_COVERAGE;
        case GL_SAMPLE_ALPHA_TO_ONE: return G1VK_CAP_SAMPLE_ALPHA_TO_ONE;
        case GL_SAMPLE_COVERAGE: return G1VK_CAP_SAMPLE_COVERAGE;
        case GL_COLOR_LOGIC_OP: return G1VK_CAP_COLOR_LOGIC_OP;
        default: return 0u;
    }
}


void g1vk_recompute_texture_enable_mask(G1VK_Context *ctx) {
    if (!ctx) {
        return;
    }
    bool any = false;
    for (uint32_t i = 0u; i < G1VK_MAX_TEXTURE_UNITS; ++i) {
        if (ctx->texture_units[i].texture_2d_enabled) {
            any = true;
            break;
        }
    }
    if (any) {
        ctx->enabled_caps |= G1VK_CAP_TEXTURE_2D;
    } else {
        ctx->enabled_caps &= ~G1VK_CAP_TEXTURE_2D;
    }
}

static GLfloat clamp01(GLfloat v) {
    if (v < 0.0f) {
        return 0.0f;
    }
    if (v > 1.0f) {
        return 1.0f;
    }
    return v;
}

G1VK_EXPORT void glEnable(GLenum cap) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    uint32_t light_index = 0u;
    if (is_light_cap(cap, &light_index)) {
        ctx->lights[light_index].enabled = true;
        return;
    }
    uint32_t clip_index = 0u;
    if (is_clip_plane_cap(cap, &clip_index)) {
        ctx->clip_planes[clip_index].enabled = true;
        return;
    }
    if (!cap_known(cap)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (cap == GL_TEXTURE_2D) {
        ctx->texture_units[ctx->active_texture].texture_2d_enabled = true;
        g1vk_recompute_texture_enable_mask(ctx);
        return;
    }
    ctx->enabled_caps |= cap_bit(cap);
}

G1VK_EXPORT void glDisable(GLenum cap) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    uint32_t light_index = 0u;
    if (is_light_cap(cap, &light_index)) {
        ctx->lights[light_index].enabled = false;
        return;
    }
    uint32_t clip_index = 0u;
    if (is_clip_plane_cap(cap, &clip_index)) {
        ctx->clip_planes[clip_index].enabled = false;
        return;
    }
    if (!cap_known(cap)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (cap == GL_TEXTURE_2D) {
        ctx->texture_units[ctx->active_texture].texture_2d_enabled = false;
        g1vk_recompute_texture_enable_mask(ctx);
        return;
    }
    ctx->enabled_caps &= ~cap_bit(cap);
}

G1VK_EXPORT GLboolean glIsEnabled(GLenum cap) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return GL_FALSE;
    }
    uint32_t light_index = 0u;
    if (is_light_cap(cap, &light_index)) {
        return ctx->lights[light_index].enabled ? GL_TRUE : GL_FALSE;
    }
    uint32_t clip_index = 0u;
    if (is_clip_plane_cap(cap, &clip_index)) {
        return ctx->clip_planes[clip_index].enabled ? GL_TRUE : GL_FALSE;
    }
    if (!cap_known(cap)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return GL_FALSE;
    }
    if (cap == GL_TEXTURE_2D) {
        return ctx->texture_units[ctx->active_texture].texture_2d_enabled ? GL_TRUE : GL_FALSE;
    }
    return (ctx->enabled_caps & cap_bit(cap)) ? GL_TRUE : GL_FALSE;
}

static void set_array_pointer(G1VK_Array *array, GLint size, GLenum type, GLsizei stride, const GLvoid *pointer, GLuint binding) {
    array->size = size;
    array->type = type;
    array->stride = stride;
    array->pointer = pointer;
    array->buffer_binding = binding;
}

G1VK_EXPORT void glEnableClientState(GLenum array) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    switch (array) {
        case GL_VERTEX_ARRAY:
            ctx->vertex_array.enabled = true;
            break;
        case GL_NORMAL_ARRAY:
            ctx->normal_array.enabled = true;
            break;
        case GL_COLOR_ARRAY:
            ctx->color_array.enabled = true;
            break;
        case GL_TEXTURE_COORD_ARRAY:
            ctx->texcoord_array[ctx->active_client_texture].enabled = true;
            break;
        case GL_POINT_SIZE_ARRAY_OES:
            ctx->point_size_array.enabled = true;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glDisableClientState(GLenum array) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    switch (array) {
        case GL_VERTEX_ARRAY:
            ctx->vertex_array.enabled = false;
            break;
        case GL_NORMAL_ARRAY:
            ctx->normal_array.enabled = false;
            break;
        case GL_COLOR_ARRAY:
            ctx->color_array.enabled = false;
            break;
        case GL_TEXTURE_COORD_ARRAY:
            ctx->texcoord_array[ctx->active_client_texture].enabled = false;
            break;
        case GL_POINT_SIZE_ARRAY_OES:
            ctx->point_size_array.enabled = false;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (size < 2 || size > 4 || !g1vk_valid_array_type(type) || stride < 0) {
        g1vk_set_error(ctx, (stride < 0) ? GL_INVALID_VALUE : GL_INVALID_ENUM);
        return;
    }
    set_array_pointer(&ctx->vertex_array, size, type, stride, pointer, ctx->bound_array_buffer);
}

G1VK_EXPORT void glNormalPointer(GLenum type, GLsizei stride, const GLvoid *pointer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!g1vk_valid_array_type(type) || stride < 0) {
        g1vk_set_error(ctx, (stride < 0) ? GL_INVALID_VALUE : GL_INVALID_ENUM);
        return;
    }
    set_array_pointer(&ctx->normal_array, 3, type, stride, pointer, ctx->bound_array_buffer);
}

G1VK_EXPORT void glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (size < 3 || size > 4 || !g1vk_valid_array_type(type) || stride < 0) {
        g1vk_set_error(ctx, (stride < 0) ? GL_INVALID_VALUE : GL_INVALID_ENUM);
        return;
    }
    set_array_pointer(&ctx->color_array, size, type, stride, pointer, ctx->bound_array_buffer);
}

G1VK_EXPORT void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (size < 1 || size > 4 || !g1vk_valid_array_type(type) || stride < 0) {
        g1vk_set_error(ctx, (stride < 0) ? GL_INVALID_VALUE : GL_INVALID_ENUM);
        return;
    }
    set_array_pointer(&ctx->texcoord_array[ctx->active_client_texture], size, type, stride, pointer, ctx->bound_array_buffer);
}

G1VK_EXPORT void glPointSizePointerOES(GLenum type, GLsizei stride, const GLvoid *pointer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!g1vk_valid_array_type(type) || stride < 0) {
        g1vk_set_error(ctx, (stride < 0) ? GL_INVALID_VALUE : GL_INVALID_ENUM);
        return;
    }
    set_array_pointer(&ctx->point_size_array, 1, type, stride, pointer, ctx->bound_array_buffer);
}

G1VK_EXPORT void glClientActiveTexture(GLenum texture) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (texture < GL_TEXTURE0 || texture >= GL_TEXTURE0 + G1VK_MAX_TEXTURE_UNITS) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->active_client_texture = (uint32_t)(texture - GL_TEXTURE0);
}

G1VK_EXPORT void glActiveTexture(GLenum texture) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (texture < GL_TEXTURE0 || texture >= GL_TEXTURE0 + G1VK_MAX_TEXTURE_UNITS) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->active_texture = (uint32_t)(texture - GL_TEXTURE0);
}

static void copy_matrix_out(const G1VK_MatrixStack *stack, GLfloat *params) {
    memcpy(params, stack->data[stack->depth - 1u], 16u * sizeof(GLfloat));
}

G1VK_EXPORT void glGetIntegerv(GLenum pname, GLint *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    switch (pname) {
        case GL_ARRAY_BUFFER_BINDING:
            *params = (GLint)ctx->bound_array_buffer;
            break;
        case GL_ELEMENT_ARRAY_BUFFER_BINDING:
            *params = (GLint)ctx->bound_element_array_buffer;
            break;
        case GL_VERTEX_ARRAY_BUFFER_BINDING:
            *params = (GLint)ctx->vertex_array.buffer_binding;
            break;
        case GL_NORMAL_ARRAY_BUFFER_BINDING:
            *params = (GLint)ctx->normal_array.buffer_binding;
            break;
        case GL_COLOR_ARRAY_BUFFER_BINDING:
            *params = (GLint)ctx->color_array.buffer_binding;
            break;
        case GL_TEXTURE_COORD_ARRAY_BUFFER_BINDING:
            *params = (GLint)ctx->texcoord_array[ctx->active_client_texture].buffer_binding;
            break;
        case GL_VERTEX_ARRAY_SIZE:
            *params = ctx->vertex_array.size;
            break;
        case GL_VERTEX_ARRAY_TYPE:
            *params = (GLint)ctx->vertex_array.type;
            break;
        case GL_VERTEX_ARRAY_STRIDE:
            *params = ctx->vertex_array.stride;
            break;
        case GL_COLOR_ARRAY_SIZE:
            *params = ctx->color_array.size;
            break;
        case GL_COLOR_ARRAY_TYPE:
            *params = (GLint)ctx->color_array.type;
            break;
        case GL_COLOR_ARRAY_STRIDE:
            *params = ctx->color_array.stride;
            break;
        case GL_NORMAL_ARRAY_TYPE:
            *params = (GLint)ctx->normal_array.type;
            break;
        case GL_NORMAL_ARRAY_STRIDE:
            *params = ctx->normal_array.stride;
            break;
        case GL_TEXTURE_COORD_ARRAY_SIZE:
            *params = ctx->texcoord_array[ctx->active_client_texture].size;
            break;
        case GL_TEXTURE_COORD_ARRAY_TYPE:
            *params = (GLint)ctx->texcoord_array[ctx->active_client_texture].type;
            break;
        case GL_TEXTURE_COORD_ARRAY_STRIDE:
            *params = ctx->texcoord_array[ctx->active_client_texture].stride;
            break;
        case GL_TEXTURE_BINDING_2D:
            *params = (GLint)ctx->texture_units[ctx->active_texture].bound_texture_2d;
            break;
        case GL_ACTIVE_TEXTURE:
            *params = (GLint)(GL_TEXTURE0 + ctx->active_texture);
            break;
        case GL_CLIENT_ACTIVE_TEXTURE:
            *params = (GLint)(GL_TEXTURE0 + ctx->active_client_texture);
            break;
        case GL_MAX_TEXTURE_UNITS:
            *params = (GLint)G1VK_MAX_TEXTURE_UNITS;
            break;
        case GL_MAX_CLIP_PLANES:
            *params = (GLint)G1VK_MAX_CLIP_PLANES;
            break;
        case GL_MAX_TEXTURE_SIZE:
            *params = (GLint)G1VK_MAX_TEXTURE_SIZE_VALUE;
            break;
        case GL_NUM_COMPRESSED_TEXTURE_FORMATS:
            *params = 1;
            break;
        case GL_COMPRESSED_TEXTURE_FORMATS:
            params[0] = GL_ETC1_RGB8_OES;
            break;
        case GL_MAX_RENDERBUFFER_SIZE_OES:
            *params = (GLint)G1VK_MAX_TEXTURE_SIZE_VALUE;
            break;
        case GL_FRAMEBUFFER_BINDING_OES:
            *params = (GLint)ctx->bound_framebuffer;
            break;
        case GL_RENDERBUFFER_BINDING_OES:
            *params = (GLint)ctx->bound_renderbuffer;
            break;
        case GL_POINT_SIZE_ARRAY_TYPE_OES:
            *params = (GLint)ctx->point_size_array.type;
            break;
        case GL_POINT_SIZE_ARRAY_STRIDE_OES:
            *params = (GLint)ctx->point_size_array.stride;
            break;
        case GL_POINT_SIZE_ARRAY_BUFFER_BINDING_OES:
            *params = (GLint)ctx->point_size_array.buffer_binding;
            break;
        case GL_MATRIX_MODE:
            *params = (GLint)ctx->matrix_mode;
            break;
        case GL_VIEWPORT:
            memcpy(params, ctx->viewport, 4u * sizeof(GLint));
            break;
        case GL_SCISSOR_BOX:
            memcpy(params, ctx->scissor, 4u * sizeof(GLint));
            break;
        case GL_DEPTH_FUNC:
            *params = (GLint)ctx->depth_func;
            break;
        case GL_STENCIL_FUNC:
            *params = (GLint)ctx->stencil_func;
            break;
        case GL_STENCIL_REF:
            *params = ctx->stencil_ref;
            break;
        case GL_STENCIL_VALUE_MASK:
            *params = (GLint)ctx->stencil_value_mask;
            break;
        case GL_STENCIL_WRITEMASK:
            *params = (GLint)ctx->stencil_write_mask;
            break;
        case GL_STENCIL_FAIL:
            *params = (GLint)ctx->stencil_fail_op;
            break;
        case GL_STENCIL_PASS_DEPTH_FAIL:
            *params = (GLint)ctx->stencil_depth_fail_op;
            break;
        case GL_STENCIL_PASS_DEPTH_PASS:
            *params = (GLint)ctx->stencil_depth_pass_op;
            break;
        case GL_BLEND_SRC:
            *params = (GLint)ctx->blend_src;
            break;
        case GL_BLEND_DST:
            *params = (GLint)ctx->blend_dst;
            break;
        case GL_CULL_FACE_MODE:
            *params = (GLint)ctx->cull_face;
            break;
        case GL_FRONT_FACE:
            *params = (GLint)ctx->front_face;
            break;
        case GL_SHADE_MODEL:
            *params = (GLint)ctx->shade_model;
            break;
        case GL_ALPHA_FUNC:
            *params = (GLint)ctx->alpha_func;
            break;
        case GL_UNPACK_ALIGNMENT:
            *params = ctx->unpack_alignment;
            break;
        case GL_PACK_ALIGNMENT:
            *params = ctx->pack_alignment;
            break;
        case GL_STENCIL_CLEAR_VALUE:
            *params = ctx->clear_stencil;
            break;
        case GL_POLYGON_OFFSET_FACTOR:
            *params = (GLint)ctx->polygon_offset_factor;
            break;
        case GL_POLYGON_OFFSET_UNITS:
            *params = (GLint)ctx->polygon_offset_units;
            break;
        case GL_FOG_MODE:
            *params = (GLint)ctx->fog.mode;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glGetFloatv(GLenum pname, GLfloat *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    switch (pname) {
        case GL_COLOR_CLEAR_VALUE:
            memcpy(params, ctx->clear_color, 4u * sizeof(GLfloat));
            break;
        case GL_DEPTH_CLEAR_VALUE:
            *params = ctx->clear_depth;
            break;
        case GL_DEPTH_RANGE:
            params[0] = ctx->depth_range_near;
            params[1] = ctx->depth_range_far;
            break;
        case GL_CURRENT_COLOR:
            memcpy(params, ctx->current_color, 4u * sizeof(GLfloat));
            break;
        case GL_CURRENT_NORMAL:
            memcpy(params, ctx->current_normal, 3u * sizeof(GLfloat));
            break;
        case GL_POINT_SIZE:
            *params = ctx->point_size;
            break;
        case GL_LINE_WIDTH:
            *params = ctx->line_width;
            break;
        case GL_FOG_DENSITY:
            *params = ctx->fog.density;
            break;
        case GL_FOG_START:
            *params = ctx->fog.start;
            break;
        case GL_FOG_END:
            *params = ctx->fog.end;
            break;
        case GL_FOG_COLOR:
            memcpy(params, ctx->fog.color, 4u * sizeof(GLfloat));
            break;
        case GL_ALPHA_REF:
            *params = ctx->alpha_ref;
            break;
        case GL_POLYGON_OFFSET_FACTOR:
            *params = ctx->polygon_offset_factor;
            break;
        case GL_POLYGON_OFFSET_UNITS:
            *params = ctx->polygon_offset_units;
            break;
        case GL_MODELVIEW_MATRIX:
            copy_matrix_out(&ctx->modelview, params);
            break;
        case GL_PROJECTION_MATRIX:
            copy_matrix_out(&ctx->projection, params);
            break;
        case GL_TEXTURE_MATRIX:
            copy_matrix_out(&ctx->texture[ctx->active_texture], params);
            break;
        case GL_VIEWPORT:
            for (uint32_t i = 0; i < 4u; ++i) {
                params[i] = (GLfloat)ctx->viewport[i];
            }
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glGetBooleanv(GLenum pname, GLboolean *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    switch (pname) {
        case GL_DEPTH_WRITEMASK:
            *params = ctx->depth_mask;
            break;
        case GL_COLOR_WRITEMASK:
            memcpy(params, ctx->color_mask, 4u * sizeof(GLboolean));
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glGetPointerv(GLenum pname, GLvoid **params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    switch (pname) {
        case GL_VERTEX_ARRAY_POINTER:
            *params = (GLvoid *)ctx->vertex_array.pointer;
            break;
        case GL_NORMAL_ARRAY_POINTER:
            *params = (GLvoid *)ctx->normal_array.pointer;
            break;
        case GL_COLOR_ARRAY_POINTER:
            *params = (GLvoid *)ctx->color_array.pointer;
            break;
        case GL_TEXTURE_COORD_ARRAY_POINTER:
            *params = (GLvoid *)ctx->texcoord_array[ctx->active_client_texture].pointer;
            break;
        case GL_POINT_SIZE_ARRAY_POINTER_OES:
            *params = (GLvoid *)ctx->point_size_array.pointer;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}

G1VK_EXPORT void glClearColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    ctx->clear_color[0] = clamp01(red);
    ctx->clear_color[1] = clamp01(green);
    ctx->clear_color[2] = clamp01(blue);
    ctx->clear_color[3] = clamp01(alpha);
}

G1VK_EXPORT void glClearDepthf(GLclampf depth) {
    G1VK_Context *ctx = g1vk_get_context();
    if (ctx) {
        ctx->clear_depth = clamp01(depth);
    }
}

G1VK_EXPORT void glClearStencil(GLint s) {
    G1VK_Context *ctx = g1vk_get_context();
    if (ctx) {
        ctx->clear_stencil = s;
    }
}


G1VK_EXPORT void glClear(GLbitfield mask) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    const GLbitfield valid = GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT;
    if ((mask & ~valid) != 0u) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!g1vk_fbo_bound_complete(ctx)) {
        g1vk_set_error(ctx, GL_INVALID_FRAMEBUFFER_OPERATION_OES);
        return;
    }
    g1vk_framebuffer_clear(ctx, ctx->draw_framebuffer, mask);
    g1vk_fbo_mark_bound_attachments_dirty(ctx);
    if (ctx->draw_window_surface) {
        bool full_color_clear = (mask == GL_COLOR_BUFFER_BIT) &&
                                ((ctx->enabled_caps & G1VK_CAP_SCISSOR_TEST) == 0u) &&
                                ctx->color_mask[0] && ctx->color_mask[1] &&
                                ctx->color_mask[2] && ctx->color_mask[3];
        ctx->draw_window_surface->direct_frame_draw_count = 0u;
        ctx->draw_window_surface->direct_gpu_draw_pending = false;
        g1vk_vk_frame_reset(ctx);
        if (full_color_clear) {
            g1vk_vk_window_surface_set_clear(ctx->draw_window_surface, ctx->clear_color);
        } else {
            if (g1vk_cpu_fallbacks_disabled(ctx)) {
                g1vk_warn_unimplemented_cpu_fallback(ctx, "glClear", "partial/depth/stencil clear");
            } else {
                g1vk_vk_window_surface_note_cpu_fallback(ctx->draw_window_surface);
            }
        }
    }
}

G1VK_EXPORT void glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (width < 0 || height < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->viewport[0] = x;
    ctx->viewport[1] = y;
    ctx->viewport[2] = width;
    ctx->viewport[3] = height;
}

G1VK_EXPORT void glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (width < 0 || height < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->scissor[0] = x;
    ctx->scissor[1] = y;
    ctx->scissor[2] = width;
    ctx->scissor[3] = height;
}

G1VK_EXPORT void glDepthFunc(GLenum func) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!g1vk_validate_compare_func(func)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->depth_func = func;
}

G1VK_EXPORT void glDepthMask(GLboolean flag) {
    G1VK_Context *ctx = g1vk_get_context();
    if (ctx) {
        ctx->depth_mask = flag ? GL_TRUE : GL_FALSE;
    }
}

G1VK_EXPORT void glDepthRangef(GLclampf zNear, GLclampf zFar) {
    G1VK_Context *ctx = g1vk_get_context();
    if (ctx) {
        ctx->depth_range_near = clamp01(zNear);
        ctx->depth_range_far = clamp01(zFar);
    }
}

G1VK_EXPORT void glColorMask(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha) {
    G1VK_Context *ctx = g1vk_get_context();
    if (ctx) {
        ctx->color_mask[0] = red ? GL_TRUE : GL_FALSE;
        ctx->color_mask[1] = green ? GL_TRUE : GL_FALSE;
        ctx->color_mask[2] = blue ? GL_TRUE : GL_FALSE;
        ctx->color_mask[3] = alpha ? GL_TRUE : GL_FALSE;
    }
}

G1VK_EXPORT void glStencilFunc(GLenum func, GLint ref, GLuint mask) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!g1vk_validate_compare_func(func)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->stencil_func = func;
    ctx->stencil_ref = ref;
    ctx->stencil_value_mask = mask;
}

G1VK_EXPORT void glStencilMask(GLuint mask) {
    G1VK_Context *ctx = g1vk_get_context();
    if (ctx) {
        ctx->stencil_write_mask = mask;
    }
}

G1VK_EXPORT void glStencilOp(GLenum fail, GLenum zfail, GLenum zpass) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!g1vk_validate_stencil_op(fail) || !g1vk_validate_stencil_op(zfail) || !g1vk_validate_stencil_op(zpass)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->stencil_fail_op = fail;
    ctx->stencil_depth_fail_op = zfail;
    ctx->stencil_depth_pass_op = zpass;
}

G1VK_EXPORT void glPolygonOffset(GLfloat factor, GLfloat units) {
    G1VK_Context *ctx = g1vk_get_context();
    if (ctx) {
        ctx->polygon_offset_factor = factor;
        ctx->polygon_offset_units = units;
    }
}

G1VK_EXPORT void glBlendFunc(GLenum sfactor, GLenum dfactor) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!g1vk_validate_blend_factor(sfactor, true) || !g1vk_validate_blend_factor(dfactor, false)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->blend_src = sfactor;
    ctx->blend_dst = dfactor;
}

G1VK_EXPORT void glCullFace(GLenum mode) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (mode != GL_FRONT && mode != GL_BACK && mode != GL_FRONT_AND_BACK) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->cull_face = mode;
}

G1VK_EXPORT void glFrontFace(GLenum mode) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (mode != GL_CW && mode != GL_CCW) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->front_face = mode;
}

G1VK_EXPORT void glAlphaFunc(GLenum func, GLclampf ref) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!g1vk_validate_compare_func(func)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->alpha_func = func;
    ctx->alpha_ref = clamp01(ref);
}

G1VK_EXPORT void glShadeModel(GLenum mode) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (mode != GL_FLAT && mode != GL_SMOOTH) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->shade_model = mode;
}

G1VK_EXPORT void glPixelStorei(GLenum pname, GLint param) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (param != 1 && param != 2 && param != 4 && param != 8) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    switch (pname) {
        case GL_UNPACK_ALIGNMENT:
            ctx->unpack_alignment = param;
            break;
        case GL_PACK_ALIGNMENT:
            ctx->pack_alignment = param;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}


static size_t pack_components_for_format(GLenum format) {
    switch (format) {
        case GL_ALPHA:
        case GL_LUMINANCE:
            return 1u;
        case GL_RGB:
            return 3u;
        case GL_RGBA:
        case GL_LUMINANCE_ALPHA:
            return format == GL_LUMINANCE_ALPHA ? 2u : 4u;
        default:
            return 0u;
    }
}

static size_t aligned_pack_row(size_t raw_row, GLint alignment) {
    size_t a = (alignment > 0) ? (size_t)alignment : 1u;
    return (raw_row + (a - 1u)) & ~(a - 1u);
}

G1VK_EXPORT void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *pixels) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (width < 0 || height < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (type != GL_UNSIGNED_BYTE || pack_components_for_format(format) == 0u) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!pixels || width == 0 || height == 0) {
        return;
    }
    G1VK_Framebuffer *fb = ctx->read_framebuffer ? ctx->read_framebuffer : ctx->draw_framebuffer;
    if (!fb || !fb->color_rgba8) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    size_t comps = pack_components_for_format(format);
    size_t raw_row = (size_t)width * comps;
    size_t dst_row = aligned_pack_row(raw_row, ctx->pack_alignment);
    uint8_t *dst = (uint8_t *)pixels;
    for (GLsizei row = 0; row < height; ++row) {
        uint8_t *out = dst + (size_t)row * dst_row;
        GLint sy = y + row;
        for (GLsizei col = 0; col < width; ++col) {
            GLint sx = x + col;
            uint8_t rgba[4] = {0u, 0u, 0u, 0u};
            if (sx >= 0 && sy >= 0 && (uint32_t)sx < fb->width && (uint32_t)sy < fb->height) {
                const uint8_t *src = fb->color_rgba8 + (((size_t)(uint32_t)sy * fb->width) + (uint32_t)sx) * 4u;
                memcpy(rgba, src, sizeof(rgba));
            }
            switch (format) {
                case GL_ALPHA:
                    out[(size_t)col] = rgba[3];
                    break;
                case GL_LUMINANCE:
                    out[(size_t)col] = (uint8_t)(((uint32_t)rgba[0] + (uint32_t)rgba[1] + (uint32_t)rgba[2]) / 3u);
                    break;
                case GL_LUMINANCE_ALPHA: {
                    size_t off = (size_t)col * 2u;
                    out[off] = (uint8_t)(((uint32_t)rgba[0] + (uint32_t)rgba[1] + (uint32_t)rgba[2]) / 3u);
                    out[off + 1u] = rgba[3];
                    break;
                }
                case GL_RGB: {
                    size_t off = (size_t)col * 3u;
                    out[off] = rgba[0];
                    out[off + 1u] = rgba[1];
                    out[off + 2u] = rgba[2];
                    break;
                }
                case GL_RGBA: {
                    size_t off = (size_t)col * 4u;
                    out[off] = rgba[0];
                    out[off + 1u] = rgba[1];
                    out[off + 2u] = rgba[2];
                    out[off + 3u] = rgba[3];
                    break;
                }
                default:
                    break;
            }
        }
    }
}

G1VK_EXPORT void glColor4f(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    ctx->current_color[0] = clamp01(red);
    ctx->current_color[1] = clamp01(green);
    ctx->current_color[2] = clamp01(blue);
    ctx->current_color[3] = clamp01(alpha);
    if ((ctx->enabled_caps & G1VK_CAP_COLOR_MATERIAL) != 0u) {
        memcpy(ctx->material_front.ambient, ctx->current_color, 4u * sizeof(GLfloat));
        memcpy(ctx->material_front.diffuse, ctx->current_color, 4u * sizeof(GLfloat));
        memcpy(ctx->material_back.ambient, ctx->current_color, 4u * sizeof(GLfloat));
        memcpy(ctx->material_back.diffuse, ctx->current_color, 4u * sizeof(GLfloat));
    }
}

G1VK_EXPORT void glFlush(void) {
    (void)g1vk_get_context();
}

G1VK_EXPORT void glFinish(void) {
    G1VK_Context *ctx = g1vk_get_context();
    if (ctx && ctx->vk.ready && ctx->vk.DeviceWaitIdle) {
        (void)ctx->vk.DeviceWaitIdle(ctx->vk.device);
    }
}

static GLfloat g1vk_fixed_to_float_local(GLfixed v) {
    return (GLfloat)v / 65536.0f;
}


static bool drawtex_fast_state_ok(G1VK_Context *ctx) {
    if (!ctx || !ctx->draw_window_surface || !ctx->vk.ready) { return false; }
    if ((ctx->enabled_caps & (G1VK_CAP_CULL_FACE | G1VK_CAP_DEPTH_TEST | G1VK_CAP_STENCIL_TEST | G1VK_CAP_SCISSOR_TEST |
                              G1VK_CAP_ALPHA_TEST | G1VK_CAP_FOG | G1VK_CAP_LIGHTING | G1VK_CAP_POINT_SPRITE)) != 0u) {
        return false;
    }
    uint32_t enabled = 0u;
    for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
        if (ctx->texture_units[unit].texture_2d_enabled) { enabled++; }
    }
    if (enabled != 1u || !ctx->texture_units[0].texture_2d_enabled ||
        (ctx->texture_units[0].env_mode != GL_MODULATE && ctx->texture_units[0].env_mode != GL_REPLACE)) {
        return false;
    }
    if ((ctx->enabled_caps & G1VK_CAP_BLEND) != 0u &&
        (!g1vk_validate_blend_factor(ctx->blend_src, true) || !g1vk_validate_blend_factor(ctx->blend_dst, false))) {
        return false;
    }
    if (!ctx->color_mask[0] || !ctx->color_mask[1] || !ctx->color_mask[2] || !ctx->color_mask[3]) {
        return false;
    }
    for (uint32_t i = 0u; i < G1VK_MAX_CLIP_PLANES; ++i) {
        if (ctx->clip_planes[i].enabled) { return false; }
    }
    G1VK_Texture *tex = g1vk_texture_lookup_bound_2d(ctx, ctx->texture_units[0].bound_texture_2d);
    return tex && tex->levels[0].defined;
}

static bool try_drawtex_vulkan(G1VK_Context *ctx, GLfloat x, GLfloat y, GLfloat z, GLfloat width, GLfloat height) {
    if (!drawtex_fast_state_ok(ctx) || !ctx->draw_framebuffer || ctx->draw_framebuffer->width == 0u || ctx->draw_framebuffer->height == 0u) {
        return false;
    }
    G1VK_Texture *tex = g1vk_texture_lookup_bound_2d(ctx, ctx->texture_units[0].bound_texture_2d);
    if (!tex || !tex->levels[0].defined) { return false; }
    GLfloat fbw = (GLfloat)ctx->draw_framebuffer->width;
    GLfloat fbh = (GLfloat)ctx->draw_framebuffer->height;
    GLfloat x0 = (2.0f * x / fbw) - 1.0f;
    GLfloat x1 = (2.0f * (x + width) / fbw) - 1.0f;
    GLfloat y0 = (2.0f * y / fbh) - 1.0f;
    GLfloat y1 = (2.0f * (y + height) / fbh) - 1.0f;
    GLfloat zc = z;
    if (zc < 0.0f) { zc = 0.0f; }
    if (zc > 1.0f) { zc = 1.0f; }
    GLint cx = tex->crop_rect[0];
    GLint cy = tex->crop_rect[1];
    GLint cw = tex->crop_rect[2] ? tex->crop_rect[2] : tex->levels[0].width;
    GLint ch = tex->crop_rect[3] ? tex->crop_rect[3] : tex->levels[0].height;
    GLfloat tw = (GLfloat)tex->levels[0].width;
    GLfloat th = (GLfloat)tex->levels[0].height;
    GLfloat u0 = (GLfloat)cx / tw;
    GLfloat v0 = (GLfloat)cy / th;
    GLfloat u1 = (GLfloat)(cx + cw) / tw;
    GLfloat v1 = (GLfloat)(cy + ch) / th;
    G1VK_StageVertex v[4];
    memset(v, 0, sizeof(v));
    const GLfloat pos[4][4] = {{x0,y0,zc,1.0f},{x1,y0,zc,1.0f},{x1,y1,zc,1.0f},{x0,y1,zc,1.0f}};
    const GLfloat tc[4][2] = {{u0,v0},{u1,v0},{u1,v1},{u0,v1}};
    for (uint32_t i = 0u; i < 4u; ++i) {
        memcpy(v[i].position, pos[i], sizeof(v[i].position));
        if (ctx->texture_units[0].env_mode == GL_REPLACE) {
            v[i].color[0] = 1.0f;
            v[i].color[1] = 1.0f;
            v[i].color[2] = 1.0f;
            v[i].color[3] = 1.0f;
        } else {
            memcpy(v[i].color, ctx->current_color, sizeof(v[i].color));
        }
        v[i].normal[2] = 1.0f;
        for (uint32_t unit = 0u; unit < G1VK_MAX_TEXTURE_UNITS; ++unit) {
            v[i].texcoord[unit][0] = tc[i][0];
            v[i].texcoord[unit][1] = tc[i][1];
            v[i].texcoord[unit][2] = 0.0f;
            v[i].texcoord[unit][3] = 1.0f;
        }
        v[i].point_size = ctx->point_size;
    }
    const uint32_t idx[6] = {0u,1u,2u,0u,2u,3u};
    return g1vk_vk_frame_append_pretransformed_draw(ctx, GL_TRIANGLES, v, 4u, idx, 6u);
}

static void g1vk_draw_tex_impl(GLfloat x, GLfloat y, GLfloat z, GLfloat width, GLfloat height) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (width < 0.0f || height < 0.0f) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (width == 0.0f || height == 0.0f) {
        return;
    }
    if (!g1vk_fbo_bound_complete(ctx)) {
        g1vk_set_error(ctx, GL_INVALID_FRAMEBUFFER_OPERATION_OES);
        return;
    }
    bool queued = try_drawtex_vulkan(ctx, x, y, z, width, height);
    if (!queued) {
        if (g1vk_cpu_fallbacks_disabled(ctx)) {
            const char *reason = g1vk_last_fastpath_skip_reason(ctx);
            if (!reason || strcmp(reason, "unimplemented") == 0) {
                reason = ctx->draw_window_surface ? "unimplemented-glDrawTexOES" : "no-window-surface";
            }
            g1vk_warn_unimplemented_cpu_fallback(ctx, "glDrawTexOES", reason);
            if (ctx->draw_window_surface) {
                ctx->vk_fastpath_fallback_draws++;
            }
        } else {
            g1vk_raster_draw_texture_rect(ctx, x, y, z, width, height);
            if (ctx->draw_window_surface) {
                g1vk_vk_frame_reset(ctx);
                ctx->vk_frame_cpu_fallback = true;
                g1vk_vk_window_surface_note_cpu_fallback(ctx->draw_window_surface);
            }
        }
    }
    g1vk_context_note_draw(ctx);
    g1vk_fbo_mark_bound_attachments_dirty(ctx);
    ctx->draw_calls++;
}

G1VK_EXPORT void glDrawTexsOES(GLshort x, GLshort y, GLshort z, GLshort width, GLshort height) {
    g1vk_draw_tex_impl((GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)width, (GLfloat)height);
}

G1VK_EXPORT void glDrawTexiOES(GLint x, GLint y, GLint z, GLint width, GLint height) {
    g1vk_draw_tex_impl((GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)width, (GLfloat)height);
}

G1VK_EXPORT void glDrawTexfOES(GLfloat x, GLfloat y, GLfloat z, GLfloat width, GLfloat height) {
    g1vk_draw_tex_impl(x, y, z, width, height);
}

G1VK_EXPORT void glDrawTexxOES(GLfixed x, GLfixed y, GLfixed z, GLfixed width, GLfixed height) {
    g1vk_draw_tex_impl(g1vk_fixed_to_float_local(x), g1vk_fixed_to_float_local(y), g1vk_fixed_to_float_local(z),
                       g1vk_fixed_to_float_local(width), g1vk_fixed_to_float_local(height));
}

G1VK_EXPORT void glDrawTexsvOES(const GLshort *coords) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!coords) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    glDrawTexsOES(coords[0], coords[1], coords[2], coords[3], coords[4]);
}

G1VK_EXPORT void glDrawTexivOES(const GLint *coords) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!coords) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    glDrawTexiOES(coords[0], coords[1], coords[2], coords[3], coords[4]);
}

G1VK_EXPORT void glDrawTexfvOES(const GLfloat *coords) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!coords) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    glDrawTexfOES(coords[0], coords[1], coords[2], coords[3], coords[4]);
}

G1VK_EXPORT void glDrawTexxvOES(const GLfixed *coords) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!coords) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    glDrawTexxOES(coords[0], coords[1], coords[2], coords[3], coords[4]);
}
