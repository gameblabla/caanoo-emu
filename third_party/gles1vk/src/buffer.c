#include "gles1vk_internal.h"

#include <stdlib.h>
#include <string.h>

static bool ensure_buffer_capacity(G1VK_Context *ctx, GLuint name) {
    if (name < ctx->buffer_capacity) {
        return true;
    }
    uint32_t new_cap = ctx->buffer_capacity ? ctx->buffer_capacity : 256u;
    while (name >= new_cap) {
        if (new_cap >= G1VK_MAX_BUFFERS / 2u) {
            new_cap = G1VK_MAX_BUFFERS;
            break;
        }
        new_cap *= 2u;
    }
    if (name >= new_cap) {
        return false;
    }
    G1VK_Buffer **new_buffers = (G1VK_Buffer **)realloc(ctx->buffers, new_cap * sizeof(new_buffers[0]));
    if (!new_buffers) {
        return false;
    }
    memset(new_buffers + ctx->buffer_capacity, 0, (new_cap - ctx->buffer_capacity) * sizeof(new_buffers[0]));
    ctx->buffers = new_buffers;
    ctx->buffer_capacity = new_cap;
    return true;
}

G1VK_Buffer *g1vk_buffer_lookup(G1VK_Context *ctx, GLuint name) {
    if (!ctx || name == 0u || name >= ctx->buffer_capacity) {
        return NULL;
    }
    return ctx->buffers[name];
}

G1VK_Buffer *g1vk_buffer_lookup_live(G1VK_Context *ctx, GLuint name) {
    G1VK_Buffer *buf = g1vk_buffer_lookup(ctx, name);
    return (buf && buf->alive) ? buf : NULL;
}

static G1VK_Buffer *create_buffer_name(G1VK_Context *ctx, GLuint name) {
    if (!ensure_buffer_capacity(ctx, name)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return NULL;
    }
    if (!ctx->buffers[name]) {
        ctx->buffers[name] = (G1VK_Buffer *)calloc(1, sizeof(G1VK_Buffer));
        if (!ctx->buffers[name]) {
            g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
            return NULL;
        }
        ctx->buffers[name]->name = name;
    }
    ctx->buffers[name]->alive = true;
    return ctx->buffers[name];
}

G1VK_Buffer *g1vk_bound_buffer(G1VK_Context *ctx, GLenum target) {
    if (!ctx) {
        return NULL;
    }
    GLuint name = 0u;
    switch (target) {
        case GL_ARRAY_BUFFER:
            name = ctx->bound_array_buffer;
            break;
        case GL_ELEMENT_ARRAY_BUFFER:
            name = ctx->bound_element_array_buffer;
            break;
        default:
            return NULL;
    }
    return g1vk_buffer_lookup_live(ctx, name);
}

G1VK_EXPORT void glGenBuffers(GLsizei n, GLuint *buffers) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (n < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (n == 0) {
        return;
    }
    if (!buffers) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    for (GLsizei i = 0; i < n; ++i) {
        GLuint name = ctx->next_buffer_name++;
        while (name == 0u || g1vk_buffer_lookup_live(ctx, name)) {
            name = ctx->next_buffer_name++;
            if (name == 0u || name >= G1VK_MAX_BUFFERS) {
                g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
                buffers[i] = 0u;
                continue;
            }
        }
        if (!create_buffer_name(ctx, name)) {
            buffers[i] = 0u;
            continue;
        }
        buffers[i] = name;
    }
}

G1VK_EXPORT void glDeleteBuffers(GLsizei n, const GLuint *buffers) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (n < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!buffers) {
        return;
    }
    for (GLsizei i = 0; i < n; ++i) {
        GLuint name = buffers[i];
        G1VK_Buffer *buf = g1vk_buffer_lookup_live(ctx, name);
        if (!buf) {
            continue;
        }
        if (ctx->bound_array_buffer == name) {
            ctx->bound_array_buffer = 0u;
        }
        if (ctx->bound_element_array_buffer == name) {
            ctx->bound_element_array_buffer = 0u;
        }
        g1vk_gpu_buffer_destroy(ctx, &buf->gpu);
        free(buf->shadow);
        buf->shadow = NULL;
        buf->size = 0;
        buf->usage = 0;
        buf->last_target = 0;
        buf->alive = false;
    }
}

G1VK_EXPORT void glBindBuffer(GLenum target, GLuint buffer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (buffer != 0u) {
        G1VK_Buffer *buf = g1vk_buffer_lookup_live(ctx, buffer);
        if (!buf) {
            buf = create_buffer_name(ctx, buffer);
            if (!buf) {
                return;
            }
        }
        buf->last_target = target;
    }
    if (target == GL_ARRAY_BUFFER) {
        ctx->bound_array_buffer = buffer;
    } else {
        ctx->bound_element_array_buffer = buffer;
    }
}

static bool valid_usage(GLenum usage) {
    return usage == GL_STREAM_DRAW || usage == GL_STATIC_DRAW || usage == GL_DYNAMIC_DRAW;
}

static VkFlags vk_usage_for_target(GLenum target) {
    VkFlags usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (target == GL_ELEMENT_ARRAY_BUFFER) {
        usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    } else {
        usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    }
    return usage;
}

G1VK_EXPORT void glBufferData(GLenum target, GLsizeiptr size, const GLvoid *data, GLenum usage) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (size < 0) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!valid_usage(usage)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Buffer *buf = g1vk_bound_buffer(ctx, target);
    if (!buf) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    free(buf->shadow);
    buf->shadow = NULL;
    buf->size = size;
    buf->usage = usage;
    buf->last_target = target;
    g1vk_gpu_buffer_destroy(ctx, &buf->gpu);

    if (size > 0) {
        buf->shadow = (uint8_t *)malloc((size_t)size);
        if (!buf->shadow) {
            buf->size = 0;
            g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
            return;
        }
        if (data) {
            memcpy(buf->shadow, data, (size_t)size);
        } else {
            memset(buf->shadow, 0, (size_t)size);
        }
        if (ctx->vk.ready) {
            (void)g1vk_gpu_buffer_upload(ctx, &buf->gpu, vk_usage_for_target(target), buf->shadow, (size_t)size);
        }
    }
}

G1VK_EXPORT void glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid *data) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (offset < 0 || size < 0 || !data) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    G1VK_Buffer *buf = g1vk_bound_buffer(ctx, target);
    if (!buf || !buf->shadow) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if ((uint64_t)offset + (uint64_t)size > (uint64_t)buf->size) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    memcpy(buf->shadow + offset, data, (size_t)size);
    if (ctx->vk.ready) {
        (void)g1vk_gpu_buffer_upload(ctx, &buf->gpu, vk_usage_for_target(target), buf->shadow, (size_t)buf->size);
    }
}

G1VK_EXPORT GLboolean glIsBuffer(GLuint buffer) {
    G1VK_Context *ctx = g1vk_get_context();
    return g1vk_buffer_lookup_live(ctx, buffer) ? GL_TRUE : GL_FALSE;
}

G1VK_EXPORT void glGetBufferParameteriv(GLenum target, GLenum pname, GLint *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) {
        return;
    }
    if (!params) {
        g1vk_set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER) {
        g1vk_set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    G1VK_Buffer *buf = g1vk_bound_buffer(ctx, target);
    if (!buf) {
        g1vk_set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    switch (pname) {
        case GL_BUFFER_SIZE:
            *params = (GLint)buf->size;
            break;
        case GL_BUFFER_USAGE:
            *params = (GLint)buf->usage;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM);
            break;
    }
}
