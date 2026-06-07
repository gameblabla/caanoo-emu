#include "gles1vk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define G1VK_THREAD_LOCAL _Thread_local
#else
#define G1VK_THREAD_LOCAL __thread
#endif

static G1VK_THREAD_LOCAL G1VK_Context *g_tls_context;

#ifndef G1VK_BUILD_REVISION
#define G1VK_BUILD_REVISION "3.1-perf17"
#endif

static bool g1vk_banner_printed = false;

static void g1vk_print_startup_banner(void) {
    if (g1vk_banner_printed) {
        return;
    }
    g1vk_banner_printed = true;
    fprintf(stderr,
            "\033[1;36mgles1vk\033[0m: revision \033[1;33m%s\033[0m built \033[1;32m%s %s\033[0m\n",
            G1VK_BUILD_REVISION, __DATE__, __TIME__);
}


static bool env_enabled(const char *name) {
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0;
}

G1VK_EXPORT bool g1vk_cpu_fallbacks_disabled(const G1VK_Context *ctx) {
    return ctx ? ctx->disable_cpu_fallbacks : env_enabled("G1VK_DISABLE_CPU_FALLBACKS");
}

G1VK_EXPORT const char *g1vk_last_fastpath_skip_reason(const G1VK_Context *ctx) {
    return (ctx && ctx->vk_last_fastpath_skip_reason[0]) ? ctx->vk_last_fastpath_skip_reason : "unimplemented";
}

G1VK_EXPORT void g1vk_warn_unimplemented_cpu_fallback(G1VK_Context *ctx, const char *where, const char *reason) {
    if (!g1vk_cpu_fallbacks_disabled(ctx)) {
        return;
    }
    uint64_t n = ctx ? ++ctx->unimplemented_warning_count : 0u;
    uint64_t draw = ctx ? (ctx->draw_calls + 1u) : 0u;
    fprintf(stderr,
            "gles1vk-unimplemented: CPU fallback disabled; skipped %s reason=%s draw=%llu warning=%llu\n",
            where ? where : "operation",
            reason ? reason : g1vk_last_fastpath_skip_reason(ctx),
            (unsigned long long)draw,
            (unsigned long long)n);
}

static void stack_init(G1VK_MatrixStack *stack) {
    memset(stack, 0, sizeof(*stack));
    stack->depth = 1;
    g1vk_matrix_identity(stack->data[0]);
}

static void texture_unit_init(G1VK_TextureUnit *unit) {
    unit->bound_texture_2d = 0u;
    unit->texture_2d_enabled = false;
    unit->env_mode = GL_MODULATE;
    unit->env_color[0] = 0.0f;
    unit->env_color[1] = 0.0f;
    unit->env_color[2] = 0.0f;
    unit->env_color[3] = 0.0f;
    unit->combine_rgb = GL_MODULATE;
    unit->combine_alpha = GL_MODULATE;
    unit->source_rgb[0] = GL_TEXTURE;
    unit->source_rgb[1] = GL_PREVIOUS;
    unit->source_rgb[2] = GL_CONSTANT;
    unit->source_alpha[0] = GL_TEXTURE;
    unit->source_alpha[1] = GL_PREVIOUS;
    unit->source_alpha[2] = GL_CONSTANT;
    unit->operand_rgb[0] = GL_SRC_COLOR;
    unit->operand_rgb[1] = GL_SRC_COLOR;
    unit->operand_rgb[2] = GL_SRC_ALPHA;
    unit->operand_alpha[0] = GL_SRC_ALPHA;
    unit->operand_alpha[1] = GL_SRC_ALPHA;
    unit->operand_alpha[2] = GL_SRC_ALPHA;
    unit->rgb_scale = 1.0f;
    unit->alpha_scale = 1.0f;
    unit->coord_replace = false;
}

static void material_init(G1VK_Material *mat) {
    mat->ambient[0] = 0.2f; mat->ambient[1] = 0.2f; mat->ambient[2] = 0.2f; mat->ambient[3] = 1.0f;
    mat->diffuse[0] = 0.8f; mat->diffuse[1] = 0.8f; mat->diffuse[2] = 0.8f; mat->diffuse[3] = 1.0f;
    mat->specular[0] = 0.0f; mat->specular[1] = 0.0f; mat->specular[2] = 0.0f; mat->specular[3] = 1.0f;
    mat->emission[0] = 0.0f; mat->emission[1] = 0.0f; mat->emission[2] = 0.0f; mat->emission[3] = 1.0f;
    mat->shininess = 0.0f;
}

static void light_init(G1VK_Light *light, uint32_t index) {
    memset(light, 0, sizeof(*light));
    light->ambient[3] = 1.0f;
    light->diffuse[3] = 1.0f;
    light->specular[3] = 1.0f;
    if (index == 0u) {
        light->diffuse[0] = 1.0f; light->diffuse[1] = 1.0f; light->diffuse[2] = 1.0f;
        light->specular[0] = 1.0f; light->specular[1] = 1.0f; light->specular[2] = 1.0f;
    }
    light->position[0] = 0.0f;
    light->position[1] = 0.0f;
    light->position[2] = 1.0f;
    light->position[3] = 0.0f;
    light->spot_direction[0] = 0.0f;
    light->spot_direction[1] = 0.0f;
    light->spot_direction[2] = -1.0f;
    light->spot_exponent = 0.0f;
    light->spot_cutoff = 180.0f;
    light->constant_attenuation = 1.0f;
    light->linear_attenuation = 0.0f;
    light->quadratic_attenuation = 0.0f;
}

G1VK_EXPORT G1VK_Context *g1vk_context_create(void) {
    g1vk_print_startup_banner();
    G1VK_Context *ctx = (G1VK_Context *)calloc(1, sizeof(*ctx));
    if (!ctx) {
        return NULL;
    }

    ctx->buffer_capacity = 256u;
    ctx->buffers = (G1VK_Buffer **)calloc(ctx->buffer_capacity, sizeof(ctx->buffers[0]));
    if (!ctx->buffers) {
        free(ctx);
        return NULL;
    }

    ctx->texture_capacity = 256u;
    ctx->textures = (G1VK_Texture **)calloc(ctx->texture_capacity, sizeof(ctx->textures[0]));
    if (!ctx->textures) {
        free(ctx->buffers);
        free(ctx);
        return NULL;
    }
    ctx->framebuffer_capacity = 64u;
    ctx->framebuffer_objects = (G1VK_FramebufferObject **)calloc(ctx->framebuffer_capacity, sizeof(ctx->framebuffer_objects[0]));
    if (!ctx->framebuffer_objects) {
        free(ctx->textures);
        free(ctx->buffers);
        free(ctx);
        return NULL;
    }
    ctx->renderbuffer_capacity = 64u;
    ctx->renderbuffers = (G1VK_Renderbuffer **)calloc(ctx->renderbuffer_capacity, sizeof(ctx->renderbuffers[0]));
    if (!ctx->renderbuffers) {
        free(ctx->framebuffer_objects);
        free(ctx->textures);
        free(ctx->buffers);
        free(ctx);
        return NULL;
    }

    ctx->next_buffer_name = 1u;
    ctx->next_texture_name = 1u;
    ctx->next_framebuffer_name = 1u;
    ctx->next_renderbuffer_name = 1u;
    ctx->vertex_array.size = 4;
    ctx->vertex_array.type = GL_FLOAT;
    ctx->normal_array.size = 3;
    ctx->normal_array.type = GL_FLOAT;
    ctx->color_array.size = 4;
    ctx->color_array.type = GL_FLOAT;
    ctx->point_size_array.size = 1;
    ctx->point_size_array.type = GL_FLOAT;
    for (uint32_t i = 0; i < G1VK_MAX_TEXTURE_UNITS; ++i) {
        ctx->texcoord_array[i].size = 4;
        ctx->texcoord_array[i].type = GL_FLOAT;
        texture_unit_init(&ctx->texture_units[i]);
    }

    ctx->clear_color[0] = 0.0f;
    ctx->clear_color[1] = 0.0f;
    ctx->clear_color[2] = 0.0f;
    ctx->clear_color[3] = 0.0f;
    ctx->clear_depth = 1.0f;
    ctx->clear_stencil = 0;
    ctx->viewport[0] = 0;
    ctx->viewport[1] = 0;
    ctx->viewport[2] = 640;
    ctx->viewport[3] = 480;
    ctx->scissor[0] = 0;
    ctx->scissor[1] = 0;
    ctx->scissor[2] = 640;
    ctx->scissor[3] = 480;
    ctx->color_mask[0] = GL_TRUE;
    ctx->color_mask[1] = GL_TRUE;
    ctx->color_mask[2] = GL_TRUE;
    ctx->color_mask[3] = GL_TRUE;
    ctx->depth_mask = GL_TRUE;
    ctx->depth_func = GL_LESS;
    ctx->depth_range_near = 0.0f;
    ctx->depth_range_far = 1.0f;
    ctx->stencil_func = GL_ALWAYS;
    ctx->stencil_ref = 0;
    ctx->stencil_value_mask = 0xffffffffu;
    ctx->stencil_write_mask = 0xffffffffu;
    ctx->stencil_fail_op = GL_KEEP;
    ctx->stencil_depth_fail_op = GL_KEEP;
    ctx->stencil_depth_pass_op = GL_KEEP;
    ctx->polygon_offset_factor = 0.0f;
    ctx->polygon_offset_units = 0.0f;
    ctx->blend_src = GL_ONE;
    ctx->blend_dst = GL_ZERO;
    ctx->cull_face = GL_BACK;
    ctx->front_face = GL_CCW;
    ctx->shade_model = GL_SMOOTH;
    ctx->alpha_func = GL_ALWAYS;
    ctx->alpha_ref = 0.0f;
    ctx->unpack_alignment = 4;
    ctx->pack_alignment = 4;
    ctx->current_color[0] = 1.0f;
    ctx->current_color[1] = 1.0f;
    ctx->current_color[2] = 1.0f;
    ctx->current_color[3] = 1.0f;
    ctx->current_normal[0] = 0.0f;
    ctx->current_normal[1] = 0.0f;
    ctx->current_normal[2] = 1.0f;
    for (uint32_t i = 0u; i < G1VK_MAX_TEXTURE_UNITS; ++i) {
        ctx->current_texcoord[i][0] = 0.0f;
        ctx->current_texcoord[i][1] = 0.0f;
        ctx->current_texcoord[i][2] = 0.0f;
        ctx->current_texcoord[i][3] = 1.0f;
    }
    ctx->point_size = 1.0f;
    ctx->line_width = 1.0f;
    ctx->point_distance_attenuation[0] = 1.0f;
    ctx->point_distance_attenuation[1] = 0.0f;
    ctx->point_distance_attenuation[2] = 0.0f;
    ctx->point_size_min = 0.0f;
    ctx->point_size_max = 1.0e30f;
    ctx->point_fade_threshold_size = 1.0f;
    ctx->sample_coverage_value = 1.0f;
    ctx->sample_coverage_invert = GL_FALSE;
    ctx->logic_op_mode = GL_COPY;
    ctx->hint_perspective_correction = GL_DONT_CARE;
    ctx->hint_point_smooth = GL_DONT_CARE;
    ctx->hint_line_smooth = GL_DONT_CARE;
    ctx->hint_fog = GL_DONT_CARE;
    ctx->hint_generate_mipmap = GL_DONT_CARE;
    material_init(&ctx->material_front);
    material_init(&ctx->material_back);
    ctx->light_model_ambient[0] = 0.2f;
    ctx->light_model_ambient[1] = 0.2f;
    ctx->light_model_ambient[2] = 0.2f;
    ctx->light_model_ambient[3] = 1.0f;
    ctx->light_model_two_side = false;
    for (uint32_t i = 0u; i < G1VK_MAX_LIGHTS; ++i) {
        light_init(&ctx->lights[i], i);
    }
    ctx->fog.mode = GL_EXP;
    ctx->fog.density = 1.0f;
    ctx->fog.start = 0.0f;
    ctx->fog.end = 1.0f;
    ctx->fog.color[0] = 0.0f;
    ctx->fog.color[1] = 0.0f;
    ctx->fog.color[2] = 0.0f;
    ctx->fog.color[3] = 0.0f;
    for (uint32_t i = 0u; i < G1VK_MAX_CLIP_PLANES; ++i) {
        ctx->clip_planes[i].enabled = false;
        ctx->clip_planes[i].equation[0] = 0.0f;
        ctx->clip_planes[i].equation[1] = 0.0f;
        ctx->clip_planes[i].equation[2] = 0.0f;
        ctx->clip_planes[i].equation[3] = 0.0f;
    }

    ctx->matrix_mode = GL_MODELVIEW;
    stack_init(&ctx->modelview);
    stack_init(&ctx->projection);
    for (uint32_t i = 0; i < G1VK_MAX_TEXTURE_UNITS; ++i) {
        stack_init(&ctx->texture[i]);
    }

    const char *log_draws = getenv("G1VK_LOG_DRAWS");
    ctx->log_draws = log_draws && log_draws[0] && strcmp(log_draws, "0") != 0;
    ctx->disable_cpu_fallbacks = env_enabled("G1VK_DISABLE_CPU_FALLBACKS");
    ctx->vk_last_fastpath_skip_reason[0] = '\0';
    g1vk_profile_context_init(ctx);

    return ctx;
}


G1VK_EXPORT void g1vk_context_make_current(G1VK_Context *ctx) {
    g_tls_context = ctx;
}

G1VK_EXPORT G1VK_Context *g1vk_context_current(void) {
    return g_tls_context;
}

G1VK_EXPORT void g1vk_context_set_framebuffers(G1VK_Context *ctx, G1VK_Framebuffer *draw, G1VK_Framebuffer *read) {
    if (!ctx) {
        return;
    }
    ctx->default_draw_framebuffer = draw;
    ctx->default_read_framebuffer = read ? read : draw;
    if (ctx->bound_framebuffer == 0u) {
        ctx->draw_framebuffer = ctx->default_draw_framebuffer;
        ctx->read_framebuffer = ctx->default_read_framebuffer;
    } else {
        g1vk_fbo_update_binding(ctx);
    }
    if (!draw) {
        ctx->draw_window_surface = NULL;
    }
    if (draw && draw->width > 0u && draw->height > 0u) {
        g1vk_context_set_default_size(ctx, draw->width, draw->height);
    }
}


G1VK_EXPORT void g1vk_context_set_window_surface(G1VK_Context *ctx, G1VK_VkWindowSurface *surface) {
    if (!ctx) {
        return;
    }
    ctx->draw_window_surface = surface;
}

void g1vk_context_note_draw(G1VK_Context *ctx) {
    if (!ctx || !ctx->draw_window_surface) {
        return;
    }
    ctx->draw_window_surface->direct_clear_pending = false;
    ctx->draw_window_surface->direct_frame_draw_count++;
}

G1VK_EXPORT void g1vk_context_set_default_size(G1VK_Context *ctx, uint32_t width, uint32_t height) {
    if (!ctx || width == 0u || height == 0u) {
        return;
    }
    if (ctx->viewport[2] == 640 && ctx->viewport[3] == 480 && ctx->viewport[0] == 0 && ctx->viewport[1] == 0) {
        ctx->viewport[2] = (GLint)width;
        ctx->viewport[3] = (GLint)height;
    }
    if (ctx->scissor[2] == 640 && ctx->scissor[3] == 480 && ctx->scissor[0] == 0 && ctx->scissor[1] == 0) {
        ctx->scissor[2] = (GLint)width;
        ctx->scissor[3] = (GLint)height;
    }
}

G1VK_Context *g1vk_get_context(void) {
    if (!g_tls_context) {
        g_tls_context = g1vk_context_create();
    }
    return g_tls_context;
}

G1VK_Context *g1vk_peek_context(void) {
    return g_tls_context;
}

G1VK_EXPORT void g1vk_destroy_context(G1VK_Context *ctx) {
    if (!ctx) {
        return;
    }
    g1vk_profile_flush(ctx, "destroy-context");
    if (ctx->vk.ready && ctx->vk.DeviceWaitIdle) {
        (void)ctx->vk.DeviceWaitIdle(ctx->vk.device);
    }
    g1vk_gpu_buffer_destroy(ctx, &ctx->transient_vertices);
    g1vk_gpu_buffer_destroy(ctx, &ctx->transient_indices);
    g1vk_gpu_buffer_destroy(ctx, &ctx->vk_frame_vertices_gpu);
    g1vk_gpu_buffer_destroy(ctx, &ctx->vk_frame_indices_gpu);
    g1vk_gpu_buffer_destroy(ctx, &ctx->texture_upload_staging);
    free(ctx->vk_frame_vertices);
    free(ctx->vk_frame_indices);
    free(ctx->vk_frame_draws);
    if (ctx->buffers) {
        for (uint32_t i = 0; i < ctx->buffer_capacity; ++i) {
            G1VK_Buffer *buf = ctx->buffers[i];
            if (!buf) {
                continue;
            }
            g1vk_gpu_buffer_destroy(ctx, &buf->gpu);
            free(buf->shadow);
            free(buf);
        }
        free(ctx->buffers);
    }
    g1vk_fbo_destroy_context_objects(ctx);
    if (ctx->textures) {
        for (uint32_t i = 0; i < ctx->texture_capacity; ++i) {
            G1VK_Texture *tex = ctx->textures[i];
            if (!tex) {
                continue;
            }
            g1vk_vk_texture_destroy(ctx, tex);
            g1vk_texture_destroy_contents(tex);
            free(tex);
        }
        free(ctx->textures);
    }
    g1vk_vk_shutdown(ctx);
    if (g_tls_context == ctx) {
        g_tls_context = NULL;
    }
    free(ctx);
}

void g1vk_set_error(G1VK_Context *ctx, GLenum error) {
    if (!ctx || error == GL_NO_ERROR) {
        return;
    }
    if (ctx->error_count >= G1VK_ERR_QUEUE_MAX) {
        return;
    }
    uint32_t idx = (ctx->error_head + ctx->error_count) % G1VK_ERR_QUEUE_MAX;
    ctx->errors[idx] = error;
    ctx->error_count++;
}

G1VK_EXPORT GLenum glGetError(void) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx || ctx->error_count == 0) {
        return GL_NO_ERROR;
    }
    GLenum error = ctx->errors[ctx->error_head];
    ctx->error_head = (ctx->error_head + 1u) % G1VK_ERR_QUEUE_MAX;
    ctx->error_count--;
    return error;
}

G1VK_EXPORT const GLubyte *glGetString(GLenum name) {
    switch (name) {
        case GL_VENDOR:
            return (const GLubyte *)"gles1vk";
        case GL_RENDERER:
            return (const GLubyte *)"gles1vk Vulkan fixed-function layer";
        case GL_VERSION:
            return (const GLubyte *)"OpenGL ES-CM 1.1 gles1vk-3.1";
        case GL_EXTENSIONS:
            return (const GLubyte *)"GL_OES_vertex_buffer_object GL_OES_generate_mipmap GL_OES_framebuffer_object GL_OES_compressed_ETC1_RGB8_texture GL_OES_draw_texture GL_OES_point_sprite GL_OES_point_size_array";
        default: {
            G1VK_Context *ctx = g1vk_get_context();
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            return NULL;
        }
    }
}
