#include "gles1vk_internal.h"

#include <stdlib.h>
#include <string.h>

static bool ensure_framebuffer_capacity(G1VK_Context *ctx, GLuint name) {
    if (name < ctx->framebuffer_capacity) {
        return true;
    }
    uint32_t new_cap = ctx->framebuffer_capacity ? ctx->framebuffer_capacity : 64u;
    while (name >= new_cap) {
        if (new_cap >= G1VK_MAX_FRAMEBUFFERS / 2u) {
            new_cap = G1VK_MAX_FRAMEBUFFERS;
            break;
        }
        new_cap *= 2u;
    }
    if (name >= new_cap) {
        return false;
    }
    G1VK_FramebufferObject **items = (G1VK_FramebufferObject **)realloc(ctx->framebuffer_objects, new_cap * sizeof(items[0]));
    if (!items) {
        return false;
    }
    memset(items + ctx->framebuffer_capacity, 0, (new_cap - ctx->framebuffer_capacity) * sizeof(items[0]));
    ctx->framebuffer_objects = items;
    ctx->framebuffer_capacity = new_cap;
    return true;
}

static bool ensure_renderbuffer_capacity(G1VK_Context *ctx, GLuint name) {
    if (name < ctx->renderbuffer_capacity) {
        return true;
    }
    uint32_t new_cap = ctx->renderbuffer_capacity ? ctx->renderbuffer_capacity : 64u;
    while (name >= new_cap) {
        if (new_cap >= G1VK_MAX_RENDERBUFFERS / 2u) {
            new_cap = G1VK_MAX_RENDERBUFFERS;
            break;
        }
        new_cap *= 2u;
    }
    if (name >= new_cap) {
        return false;
    }
    G1VK_Renderbuffer **items = (G1VK_Renderbuffer **)realloc(ctx->renderbuffers, new_cap * sizeof(items[0]));
    if (!items) {
        return false;
    }
    memset(items + ctx->renderbuffer_capacity, 0, (new_cap - ctx->renderbuffer_capacity) * sizeof(items[0]));
    ctx->renderbuffers = items;
    ctx->renderbuffer_capacity = new_cap;
    return true;
}

G1VK_FramebufferObject *g1vk_framebuffer_lookup(G1VK_Context *ctx, GLuint name) {
    if (!ctx || name == 0u || name >= ctx->framebuffer_capacity) {
        return NULL;
    }
    return ctx->framebuffer_objects[name];
}

G1VK_FramebufferObject *g1vk_framebuffer_lookup_live(G1VK_Context *ctx, GLuint name) {
    G1VK_FramebufferObject *fbo = g1vk_framebuffer_lookup(ctx, name);
    return (fbo && fbo->alive) ? fbo : NULL;
}

G1VK_Renderbuffer *g1vk_renderbuffer_lookup(G1VK_Context *ctx, GLuint name) {
    if (!ctx || name == 0u || name >= ctx->renderbuffer_capacity) {
        return NULL;
    }
    return ctx->renderbuffers[name];
}

G1VK_Renderbuffer *g1vk_renderbuffer_lookup_live(G1VK_Context *ctx, GLuint name) {
    G1VK_Renderbuffer *rb = g1vk_renderbuffer_lookup(ctx, name);
    return (rb && rb->alive) ? rb : NULL;
}

static G1VK_FramebufferObject *create_framebuffer_name(G1VK_Context *ctx, GLuint name) {
    if (!ensure_framebuffer_capacity(ctx, name)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return NULL;
    }
    if (!ctx->framebuffer_objects[name]) {
        ctx->framebuffer_objects[name] = (G1VK_FramebufferObject *)calloc(1, sizeof(G1VK_FramebufferObject));
        if (!ctx->framebuffer_objects[name]) {
            g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
            return NULL;
        }
        ctx->framebuffer_objects[name]->name = name;
    }
    ctx->framebuffer_objects[name]->alive = true;
    return ctx->framebuffer_objects[name];
}

static G1VK_Renderbuffer *create_renderbuffer_name(G1VK_Context *ctx, GLuint name) {
    if (!ensure_renderbuffer_capacity(ctx, name)) {
        g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
        return NULL;
    }
    if (!ctx->renderbuffers[name]) {
        ctx->renderbuffers[name] = (G1VK_Renderbuffer *)calloc(1, sizeof(G1VK_Renderbuffer));
        if (!ctx->renderbuffers[name]) {
            g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
            return NULL;
        }
        ctx->renderbuffers[name]->name = name;
    }
    ctx->renderbuffers[name]->alive = true;
    return ctx->renderbuffers[name];
}

static void renderbuffer_free_storage(G1VK_Renderbuffer *rb) {
    if (!rb) {
        return;
    }
    free(rb->color_rgba8);
    free(rb->depth);
    free(rb->stencil);
    rb->color_rgba8 = NULL;
    rb->depth = NULL;
    rb->stencil = NULL;
    rb->storage_defined = false;
    rb->width = 0u;
    rb->height = 0u;
    rb->internal_format = GL_NONE;
}

static bool is_color_renderbuffer_format(GLenum fmt) {
    return fmt == GL_RGBA4 || fmt == GL_RGB5_A1 || fmt == GL_RGB565 || fmt == GL_RGBA || fmt == GL_RGB;
}

static bool is_depth_renderbuffer_format(GLenum fmt) {
    return fmt == GL_DEPTH_COMPONENT16_OES || fmt == GL_DEPTH_COMPONENT;
}

static bool is_stencil_renderbuffer_format(GLenum fmt) {
    return fmt == GL_STENCIL_INDEX8_OES;
}

static bool fbo_attach_color_texture(G1VK_Context *ctx, G1VK_FramebufferObject *fbo, uint32_t *w, uint32_t *h, bool *has_attachment) {
    if (!fbo->color_texture) {
        return true;
    }
    *has_attachment = true;
    if (fbo->color_texture_level < 0 || fbo->color_texture_level >= (GLint)G1VK_MAX_TEXTURE_LEVELS) {
        return false;
    }
    G1VK_Texture *tex = g1vk_texture_lookup_live(ctx, fbo->color_texture);
    if (!tex) {
        return false;
    }
    G1VK_TextureLevel *level = &tex->levels[fbo->color_texture_level];
    if (!level->defined || !level->pixels || level->width <= 0 || level->height <= 0 || level->type != GL_UNSIGNED_BYTE) {
        return false;
    }
    if (level->format != GL_RGBA && level->internal_format != GL_RGBA) {
        return false;
    }
    *w = (uint32_t)level->width;
    *h = (uint32_t)level->height;
    fbo->fb.color_rgba8 = level->pixels;
    return true;
}

static bool fbo_attach_color_renderbuffer(G1VK_Context *ctx, G1VK_FramebufferObject *fbo, uint32_t *w, uint32_t *h, bool *has_attachment) {
    if (!fbo->color_renderbuffer) {
        return true;
    }
    *has_attachment = true;
    G1VK_Renderbuffer *rb = g1vk_renderbuffer_lookup_live(ctx, fbo->color_renderbuffer);
    if (!rb || !rb->storage_defined || !rb->color_rgba8 || !is_color_renderbuffer_format(rb->internal_format)) {
        return false;
    }
    if (*w != 0u && (*w != rb->width || *h != rb->height)) {
        return false;
    }
    *w = rb->width;
    *h = rb->height;
    fbo->fb.color_rgba8 = rb->color_rgba8;
    return true;
}

static bool fbo_attach_depth_stencil(G1VK_Context *ctx, G1VK_FramebufferObject *fbo, uint32_t w, uint32_t h, bool *has_attachment) {
    if (fbo->depth_renderbuffer) {
        *has_attachment = true;
        G1VK_Renderbuffer *rb = g1vk_renderbuffer_lookup_live(ctx, fbo->depth_renderbuffer);
        if (!rb || !rb->storage_defined || !rb->depth || rb->width != w || rb->height != h || !is_depth_renderbuffer_format(rb->internal_format)) {
            return false;
        }
        fbo->fb.depth = rb->depth;
    }
    if (fbo->stencil_renderbuffer) {
        *has_attachment = true;
        G1VK_Renderbuffer *rb = g1vk_renderbuffer_lookup_live(ctx, fbo->stencil_renderbuffer);
        if (!rb || !rb->storage_defined || !rb->stencil || rb->width != w || rb->height != h || !is_stencil_renderbuffer_format(rb->internal_format)) {
            return false;
        }
        fbo->fb.stencil = rb->stencil;
    }
    return true;
}

static GLenum fbo_rebuild(G1VK_Context *ctx, G1VK_FramebufferObject *fbo) {
    if (!ctx || !fbo || !fbo->alive) {
        return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT_OES;
    }
    memset(&fbo->fb, 0, sizeof(fbo->fb));
    uint32_t w = 0u;
    uint32_t h = 0u;
    bool has_attachment = false;
    if (!fbo_attach_color_texture(ctx, fbo, &w, &h, &has_attachment)) {
        return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT_OES;
    }
    if (fbo->color_texture && fbo->color_renderbuffer) {
        return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT_OES;
    }
    if (!fbo_attach_color_renderbuffer(ctx, fbo, &w, &h, &has_attachment)) {
        return GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS_OES;
    }
    if (!has_attachment || w == 0u || h == 0u) {
        return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT_OES;
    }
    if (!fbo_attach_depth_stencil(ctx, fbo, w, h, &has_attachment)) {
        return GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS_OES;
    }
    fbo->fb.width = w;
    fbo->fb.height = h;
    fbo->fb.owns_storage = false;
    fbo->fb_valid = true;
    return GL_FRAMEBUFFER_COMPLETE_OES;
}

static GLenum bound_fbo_status(G1VK_Context *ctx) {
    if (!ctx) {
        return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT_OES;
    }
    if (ctx->bound_framebuffer == 0u) {
        return GL_FRAMEBUFFER_COMPLETE_OES;
    }
    G1VK_FramebufferObject *fbo = g1vk_framebuffer_lookup_live(ctx, ctx->bound_framebuffer);
    if (!fbo) {
        return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT_OES;
    }
    return fbo_rebuild(ctx, fbo);
}

void g1vk_fbo_update_binding(G1VK_Context *ctx) {
    if (!ctx) {
        return;
    }
    if (ctx->bound_framebuffer == 0u) {
        ctx->draw_framebuffer = ctx->default_draw_framebuffer;
        ctx->read_framebuffer = ctx->default_read_framebuffer;
        return;
    }
    G1VK_FramebufferObject *fbo = g1vk_framebuffer_lookup_live(ctx, ctx->bound_framebuffer);
    if (!fbo) {
        ctx->draw_framebuffer = NULL;
        ctx->read_framebuffer = NULL;
        return;
    }
    (void)fbo_rebuild(ctx, fbo);
    ctx->draw_framebuffer = &fbo->fb;
    ctx->read_framebuffer = &fbo->fb;
    if (fbo->fb.width > 0u && fbo->fb.height > 0u) {
        g1vk_context_set_default_size(ctx, fbo->fb.width, fbo->fb.height);
    }
}

bool g1vk_fbo_bound_complete(G1VK_Context *ctx) {
    return bound_fbo_status(ctx) == GL_FRAMEBUFFER_COMPLETE_OES;
}

void g1vk_fbo_mark_bound_attachments_dirty(G1VK_Context *ctx) {
    if (!ctx || ctx->bound_framebuffer == 0u) {
        return;
    }
    G1VK_FramebufferObject *fbo = g1vk_framebuffer_lookup_live(ctx, ctx->bound_framebuffer);
    if (!fbo) {
        return;
    }
    if (fbo->color_texture) {
        G1VK_Texture *tex = g1vk_texture_lookup_live(ctx, fbo->color_texture);
        if (tex) {
            /* The FBO framebuffer aliases the texture shadow storage.  Only mark
             * the texture dirty if CPU raster/clear actually touched that
             * framebuffer.  In G1VK_DISABLE_CPU_FALLBACKS mode unsupported FBO
             * draws are intentionally skipped; blindly marking the attachment
             * dirty there caused 512x512 textures to be re-uploaded every
             * title-screen frame even though no CPU pixels changed.
             */
            if (fbo->fb.dirty_valid) {
                g1vk_texture_mark_level_dirty_rect(tex, fbo->color_texture_level,
                                                   (GLsizei)fbo->fb.dirty_x0, (GLsizei)fbo->fb.dirty_y0,
                                                   (GLsizei)fbo->fb.dirty_x1, (GLsizei)fbo->fb.dirty_y1);
                g1vk_texture_mark_dirty(tex);
                if (fbo->color_texture_level == 0 && tex->generate_mipmap) {
                    (void)g1vk_texture_generate_mipmap(tex);
                }
                g1vk_framebuffer_reset_dirty(&fbo->fb);
            }
        }
    }
}

void g1vk_fbo_texture_changed(G1VK_Context *ctx, GLuint texture) {
    if (!ctx || !texture || !ctx->framebuffer_objects) {
        return;
    }
    for (uint32_t i = 1u; i < ctx->framebuffer_capacity; ++i) {
        G1VK_FramebufferObject *fbo = ctx->framebuffer_objects[i];
        if (fbo && fbo->alive && fbo->color_texture == texture) {
            fbo->fb_valid = false;
            if (ctx->bound_framebuffer == i) {
                g1vk_fbo_update_binding(ctx);
            }
        }
    }
}

void g1vk_fbo_texture_deleted(G1VK_Context *ctx, GLuint texture) {
    if (!ctx || !texture || !ctx->framebuffer_objects) {
        return;
    }
    for (uint32_t i = 1u; i < ctx->framebuffer_capacity; ++i) {
        G1VK_FramebufferObject *fbo = ctx->framebuffer_objects[i];
        if (!fbo || !fbo->alive) {
            continue;
        }
        if (fbo->color_texture == texture) {
            fbo->color_texture = 0u;
            fbo->color_texture_level = 0;
            fbo->fb_valid = false;
        }
    }
    g1vk_fbo_update_binding(ctx);
}

void g1vk_fbo_destroy_context_objects(G1VK_Context *ctx) {
    if (!ctx) {
        return;
    }
    if (ctx->framebuffer_objects) {
        for (uint32_t i = 0u; i < ctx->framebuffer_capacity; ++i) {
            free(ctx->framebuffer_objects[i]);
        }
        free(ctx->framebuffer_objects);
        ctx->framebuffer_objects = NULL;
        ctx->framebuffer_capacity = 0u;
    }
    if (ctx->renderbuffers) {
        for (uint32_t i = 0u; i < ctx->renderbuffer_capacity; ++i) {
            G1VK_Renderbuffer *rb = ctx->renderbuffers[i];
            if (!rb) {
                continue;
            }
            renderbuffer_free_storage(rb);
            free(rb);
        }
        free(ctx->renderbuffers);
        ctx->renderbuffers = NULL;
        ctx->renderbuffer_capacity = 0u;
    }
}

G1VK_EXPORT void glGenFramebuffersOES(GLsizei n, GLuint *framebuffers) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (n < 0) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (n == 0) { return; }
    if (!framebuffers) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    for (GLsizei i = 0; i < n; ++i) {
        GLuint name = ctx->next_framebuffer_name++;
        while (name == 0u || g1vk_framebuffer_lookup_live(ctx, name)) {
            name = ctx->next_framebuffer_name++;
            if (name == 0u || name >= G1VK_MAX_FRAMEBUFFERS) {
                g1vk_set_error(ctx, GL_OUT_OF_MEMORY);
                return;
            }
        }
        if (!create_framebuffer_name(ctx, name)) { return; }
        framebuffers[i] = name;
    }
}

G1VK_EXPORT void glDeleteFramebuffersOES(GLsizei n, const GLuint *framebuffers) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (n < 0) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (!framebuffers) { return; }
    for (GLsizei i = 0; i < n; ++i) {
        GLuint name = framebuffers[i];
        G1VK_FramebufferObject *fbo = g1vk_framebuffer_lookup_live(ctx, name);
        if (!fbo) { continue; }
        if (ctx->bound_framebuffer == name) {
            ctx->bound_framebuffer = 0u;
        }
        memset(&fbo->fb, 0, sizeof(fbo->fb));
        fbo->alive = false;
        fbo->color_texture = 0u;
        fbo->color_renderbuffer = 0u;
        fbo->depth_renderbuffer = 0u;
        fbo->stencil_renderbuffer = 0u;
        fbo->fb_valid = false;
    }
    g1vk_fbo_update_binding(ctx);
}

G1VK_EXPORT void glBindFramebufferOES(GLenum target, GLuint framebuffer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (target != GL_FRAMEBUFFER_OES) { g1vk_set_error(ctx, GL_INVALID_ENUM); return; }
    if (framebuffer != 0u && !create_framebuffer_name(ctx, framebuffer)) { return; }
    ctx->bound_framebuffer = framebuffer;
    g1vk_fbo_update_binding(ctx);
}

G1VK_EXPORT GLboolean glIsFramebufferOES(GLuint framebuffer) {
    return g1vk_framebuffer_lookup_live(g1vk_get_context(), framebuffer) ? GL_TRUE : GL_FALSE;
}

G1VK_EXPORT GLenum glCheckFramebufferStatusOES(GLenum target) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return GL_FRAMEBUFFER_UNSUPPORTED_OES; }
    if (target != GL_FRAMEBUFFER_OES) { g1vk_set_error(ctx, GL_INVALID_ENUM); return GL_FRAMEBUFFER_UNSUPPORTED_OES; }
    return bound_fbo_status(ctx);
}

G1VK_EXPORT void glFramebufferTexture2DOES(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (target != GL_FRAMEBUFFER_OES || attachment != GL_COLOR_ATTACHMENT0_OES || textarget != GL_TEXTURE_2D) {
        g1vk_set_error(ctx, GL_INVALID_ENUM); return;
    }
    if (level < 0 || level >= (GLint)G1VK_MAX_TEXTURE_LEVELS) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    G1VK_FramebufferObject *fbo = g1vk_framebuffer_lookup_live(ctx, ctx->bound_framebuffer);
    if (!fbo || ctx->bound_framebuffer == 0u) { g1vk_set_error(ctx, GL_INVALID_OPERATION); return; }
    if (texture != 0u && !g1vk_texture_lookup_live(ctx, texture)) { g1vk_set_error(ctx, GL_INVALID_OPERATION); return; }
    fbo->color_texture = texture;
    fbo->color_texture_level = level;
    if (texture != 0u) { fbo->color_renderbuffer = 0u; }
    fbo->fb_valid = false;
    g1vk_fbo_update_binding(ctx);
}

G1VK_EXPORT void glFramebufferRenderbufferOES(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (target != GL_FRAMEBUFFER_OES || renderbuffertarget != GL_RENDERBUFFER_OES) { g1vk_set_error(ctx, GL_INVALID_ENUM); return; }
    G1VK_FramebufferObject *fbo = g1vk_framebuffer_lookup_live(ctx, ctx->bound_framebuffer);
    if (!fbo || ctx->bound_framebuffer == 0u) { g1vk_set_error(ctx, GL_INVALID_OPERATION); return; }
    if (renderbuffer != 0u && !g1vk_renderbuffer_lookup_live(ctx, renderbuffer)) { g1vk_set_error(ctx, GL_INVALID_OPERATION); return; }
    switch (attachment) {
        case GL_COLOR_ATTACHMENT0_OES:
            fbo->color_renderbuffer = renderbuffer;
            if (renderbuffer != 0u) { fbo->color_texture = 0u; fbo->color_texture_level = 0; }
            break;
        case GL_DEPTH_ATTACHMENT_OES:
            fbo->depth_renderbuffer = renderbuffer;
            break;
        case GL_STENCIL_ATTACHMENT_OES:
            fbo->stencil_renderbuffer = renderbuffer;
            break;
        default:
            g1vk_set_error(ctx, GL_INVALID_ENUM); return;
    }
    fbo->fb_valid = false;
    g1vk_fbo_update_binding(ctx);
}

static void attachment_info(G1VK_FramebufferObject *fbo, GLenum attachment, GLenum *type, GLuint *name, GLint *level) {
    *type = GL_NONE;
    *name = 0u;
    *level = 0;
    if (!fbo) { return; }
    switch (attachment) {
        case GL_COLOR_ATTACHMENT0_OES:
            if (fbo->color_texture) { *type = GL_TEXTURE; *name = fbo->color_texture; *level = fbo->color_texture_level; }
            else if (fbo->color_renderbuffer) { *type = GL_RENDERBUFFER_OES; *name = fbo->color_renderbuffer; }
            break;
        case GL_DEPTH_ATTACHMENT_OES:
            if (fbo->depth_renderbuffer) { *type = GL_RENDERBUFFER_OES; *name = fbo->depth_renderbuffer; }
            break;
        case GL_STENCIL_ATTACHMENT_OES:
            if (fbo->stencil_renderbuffer) { *type = GL_RENDERBUFFER_OES; *name = fbo->stencil_renderbuffer; }
            break;
        default: break;
    }
}

G1VK_EXPORT void glGetFramebufferAttachmentParameterivOES(GLenum target, GLenum attachment, GLenum pname, GLint *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (target != GL_FRAMEBUFFER_OES) { g1vk_set_error(ctx, GL_INVALID_ENUM); return; }
    if (ctx->bound_framebuffer == 0u) { g1vk_set_error(ctx, GL_INVALID_OPERATION); return; }
    G1VK_FramebufferObject *fbo = g1vk_framebuffer_lookup_live(ctx, ctx->bound_framebuffer);
    if (!fbo) { g1vk_set_error(ctx, GL_INVALID_OPERATION); return; }
    GLenum type = GL_NONE; GLuint name = 0u; GLint level = 0;
    attachment_info(fbo, attachment, &type, &name, &level);
    if (attachment != GL_COLOR_ATTACHMENT0_OES && attachment != GL_DEPTH_ATTACHMENT_OES && attachment != GL_STENCIL_ATTACHMENT_OES) {
        g1vk_set_error(ctx, GL_INVALID_ENUM); return;
    }
    switch (pname) {
        case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_OES: *params = (GLint)type; break;
        case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME_OES: *params = (GLint)name; break;
        case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL_OES: *params = level; break;
        case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE_OES: *params = GL_NONE; break;
        default: g1vk_set_error(ctx, GL_INVALID_ENUM); break;
    }
}

G1VK_EXPORT void glGenRenderbuffersOES(GLsizei n, GLuint *renderbuffers) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (n < 0) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (n == 0) { return; }
    if (!renderbuffers) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    for (GLsizei i = 0; i < n; ++i) {
        GLuint name = ctx->next_renderbuffer_name++;
        while (name == 0u || g1vk_renderbuffer_lookup_live(ctx, name)) {
            name = ctx->next_renderbuffer_name++;
            if (name == 0u || name >= G1VK_MAX_RENDERBUFFERS) { g1vk_set_error(ctx, GL_OUT_OF_MEMORY); return; }
        }
        if (!create_renderbuffer_name(ctx, name)) { return; }
        renderbuffers[i] = name;
    }
}

G1VK_EXPORT void glDeleteRenderbuffersOES(GLsizei n, const GLuint *renderbuffers) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (n < 0) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (!renderbuffers) { return; }
    for (GLsizei i = 0; i < n; ++i) {
        GLuint name = renderbuffers[i];
        G1VK_Renderbuffer *rb = g1vk_renderbuffer_lookup_live(ctx, name);
        if (!rb) { continue; }
        if (ctx->bound_renderbuffer == name) { ctx->bound_renderbuffer = 0u; }
        for (uint32_t j = 1u; j < ctx->framebuffer_capacity; ++j) {
            G1VK_FramebufferObject *fbo = ctx->framebuffer_objects[j];
            if (!fbo || !fbo->alive) { continue; }
            if (fbo->color_renderbuffer == name) { fbo->color_renderbuffer = 0u; }
            if (fbo->depth_renderbuffer == name) { fbo->depth_renderbuffer = 0u; }
            if (fbo->stencil_renderbuffer == name) { fbo->stencil_renderbuffer = 0u; }
            fbo->fb_valid = false;
        }
        renderbuffer_free_storage(rb);
        rb->alive = false;
    }
    g1vk_fbo_update_binding(ctx);
}

G1VK_EXPORT void glBindRenderbufferOES(GLenum target, GLuint renderbuffer) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (target != GL_RENDERBUFFER_OES) { g1vk_set_error(ctx, GL_INVALID_ENUM); return; }
    if (renderbuffer != 0u && !create_renderbuffer_name(ctx, renderbuffer)) { return; }
    ctx->bound_renderbuffer = renderbuffer;
}

G1VK_EXPORT GLboolean glIsRenderbufferOES(GLuint renderbuffer) {
    return g1vk_renderbuffer_lookup_live(g1vk_get_context(), renderbuffer) ? GL_TRUE : GL_FALSE;
}

G1VK_EXPORT void glRenderbufferStorageOES(GLenum target, GLenum internalformat, GLsizei width, GLsizei height) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (target != GL_RENDERBUFFER_OES) { g1vk_set_error(ctx, GL_INVALID_ENUM); return; }
    if (width < 0 || height < 0 || width > (GLsizei)G1VK_MAX_TEXTURE_SIZE_VALUE || height > (GLsizei)G1VK_MAX_TEXTURE_SIZE_VALUE) {
        g1vk_set_error(ctx, GL_INVALID_VALUE); return;
    }
    if (!is_color_renderbuffer_format(internalformat) && !is_depth_renderbuffer_format(internalformat) && !is_stencil_renderbuffer_format(internalformat)) {
        g1vk_set_error(ctx, GL_INVALID_ENUM); return;
    }
    G1VK_Renderbuffer *rb = g1vk_renderbuffer_lookup_live(ctx, ctx->bound_renderbuffer);
    if (!rb) { g1vk_set_error(ctx, GL_INVALID_OPERATION); return; }
    renderbuffer_free_storage(rb);
    rb->internal_format = internalformat;
    rb->width = (uint32_t)width;
    rb->height = (uint32_t)height;
    size_t pixels = (size_t)width * (size_t)height;
    if (is_color_renderbuffer_format(internalformat)) {
        rb->color_rgba8 = pixels ? (uint8_t *)calloc(pixels, 4u) : NULL;
        if (pixels && !rb->color_rgba8) { g1vk_set_error(ctx, GL_OUT_OF_MEMORY); return; }
    } else if (is_depth_renderbuffer_format(internalformat)) {
        rb->depth = pixels ? (GLfloat *)malloc(pixels * sizeof(GLfloat)) : NULL;
        if (pixels && !rb->depth) { g1vk_set_error(ctx, GL_OUT_OF_MEMORY); return; }
        for (size_t i = 0u; i < pixels; ++i) { rb->depth[i] = 1.0f; }
    } else {
        rb->stencil = pixels ? (uint8_t *)calloc(pixels, 1u) : NULL;
        if (pixels && !rb->stencil) { g1vk_set_error(ctx, GL_OUT_OF_MEMORY); return; }
    }
    rb->storage_defined = true;
    for (uint32_t i = 1u; i < ctx->framebuffer_capacity; ++i) {
        G1VK_FramebufferObject *fbo = ctx->framebuffer_objects[i];
        if (!fbo || !fbo->alive) { continue; }
        if (fbo->color_renderbuffer == rb->name || fbo->depth_renderbuffer == rb->name || fbo->stencil_renderbuffer == rb->name) {
            fbo->fb_valid = false;
        }
    }
    g1vk_fbo_update_binding(ctx);
}

G1VK_EXPORT void glGetRenderbufferParameterivOES(GLenum target, GLenum pname, GLint *params) {
    G1VK_Context *ctx = g1vk_get_context();
    if (!ctx) { return; }
    if (!params) { g1vk_set_error(ctx, GL_INVALID_VALUE); return; }
    if (target != GL_RENDERBUFFER_OES) { g1vk_set_error(ctx, GL_INVALID_ENUM); return; }
    G1VK_Renderbuffer *rb = g1vk_renderbuffer_lookup_live(ctx, ctx->bound_renderbuffer);
    if (!rb) { g1vk_set_error(ctx, GL_INVALID_OPERATION); return; }
    switch (pname) {
        case GL_RENDERBUFFER_WIDTH_OES: *params = rb->storage_defined ? (GLint)rb->width : 0; break;
        case GL_RENDERBUFFER_HEIGHT_OES: *params = rb->storage_defined ? (GLint)rb->height : 0; break;
        case GL_RENDERBUFFER_INTERNAL_FORMAT_OES: *params = rb->storage_defined ? (GLint)rb->internal_format : GL_NONE; break;
        case GL_RENDERBUFFER_RED_SIZE_OES: *params = rb->color_rgba8 ? 8 : 0; break;
        case GL_RENDERBUFFER_GREEN_SIZE_OES: *params = rb->color_rgba8 ? 8 : 0; break;
        case GL_RENDERBUFFER_BLUE_SIZE_OES: *params = rb->color_rgba8 ? 8 : 0; break;
        case GL_RENDERBUFFER_ALPHA_SIZE_OES: *params = rb->color_rgba8 ? 8 : 0; break;
        case GL_RENDERBUFFER_DEPTH_SIZE_OES: *params = rb->depth ? 24 : 0; break;
        case GL_RENDERBUFFER_STENCIL_SIZE_OES: *params = rb->stencil ? 8 : 0; break;
        default: g1vk_set_error(ctx, GL_INVALID_ENUM); break;
    }
}

/* Unsuffixed aliases for applications that use desktop-style names while
 * targeting this self-contained GLES1 layer.
 */
G1VK_EXPORT void glGenFramebuffers(GLsizei n, GLuint *framebuffers) { glGenFramebuffersOES(n, framebuffers); }
G1VK_EXPORT void glDeleteFramebuffers(GLsizei n, const GLuint *framebuffers) { glDeleteFramebuffersOES(n, framebuffers); }
G1VK_EXPORT void glBindFramebuffer(GLenum target, GLuint framebuffer) { glBindFramebufferOES(target, framebuffer); }
G1VK_EXPORT GLboolean glIsFramebuffer(GLuint framebuffer) { return glIsFramebufferOES(framebuffer); }
G1VK_EXPORT GLenum glCheckFramebufferStatus(GLenum target) { return glCheckFramebufferStatusOES(target); }
G1VK_EXPORT void glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) { glFramebufferTexture2DOES(target, attachment, textarget, texture, level); }
G1VK_EXPORT void glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer) { glFramebufferRenderbufferOES(target, attachment, renderbuffertarget, renderbuffer); }
G1VK_EXPORT void glGetFramebufferAttachmentParameteriv(GLenum target, GLenum attachment, GLenum pname, GLint *params) { glGetFramebufferAttachmentParameterivOES(target, attachment, pname, params); }
G1VK_EXPORT void glGenRenderbuffers(GLsizei n, GLuint *renderbuffers) { glGenRenderbuffersOES(n, renderbuffers); }
G1VK_EXPORT void glDeleteRenderbuffers(GLsizei n, const GLuint *renderbuffers) { glDeleteRenderbuffersOES(n, renderbuffers); }
G1VK_EXPORT void glBindRenderbuffer(GLenum target, GLuint renderbuffer) { glBindRenderbufferOES(target, renderbuffer); }
G1VK_EXPORT GLboolean glIsRenderbuffer(GLuint renderbuffer) { return glIsRenderbufferOES(renderbuffer); }
G1VK_EXPORT void glRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height) { glRenderbufferStorageOES(target, internalformat, width, height); }
G1VK_EXPORT void glGetRenderbufferParameteriv(GLenum target, GLenum pname, GLint *params) { glGetRenderbufferParameterivOES(target, pname, params); }
