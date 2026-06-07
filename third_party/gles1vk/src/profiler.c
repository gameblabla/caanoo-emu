#include "gles1vk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

G1VK_EXPORT uint64_t g1vk_profile_now_ns(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000000ull + (uint64_t)tv.tv_usec * 1000ull;
}

static bool env_enabled(const char *name) {
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0 && strcmp(v, "false") != 0 && strcmp(v, "FALSE") != 0;
}

static uint32_t env_u32(const char *name, uint32_t def, uint32_t maxv) {
    const char *v = getenv(name);
    if (!v || !*v) {
        return def;
    }
    char *end = NULL;
    unsigned long n = strtoul(v, &end, 10);
    if (!end || end == v || n == 0ul || n > (unsigned long)maxv) {
        return def;
    }
    return (uint32_t)n;
}

G1VK_EXPORT void g1vk_profile_context_init(G1VK_Context *ctx) {
    if (!ctx) {
        return;
    }
    ctx->profile_enabled = env_enabled("G1VK_PROFILE") || env_enabled("G1VK_PROFILE_FRAMES");
    ctx->profile_events = env_enabled("G1VK_PROFILE_EVENTS");
    ctx->profile_interval = env_u32("G1VK_PROFILE_INTERVAL", 60u, 100000u);
    memset(&ctx->profile, 0, sizeof(ctx->profile));
    ctx->profile.frame_begin_ns = g1vk_profile_now_ns();
    ctx->profile_fps_begin_ns = ctx->profile.frame_begin_ns;
    ctx->profile_fps_frame_no = 0u;
    if (ctx->profile_enabled) {
        fprintf(stderr, "gles1vk-profile: enabled interval=%u events=%u\n", ctx->profile_interval, ctx->profile_events ? 1u : 0u);
    }
}

G1VK_EXPORT void g1vk_profile_add_ns(G1VK_Context *ctx, uint64_t *field, uint64_t begin_ns) {
    if (!ctx || !ctx->profile_enabled || !field || begin_ns == 0u) {
        return;
    }
    uint64_t now = g1vk_profile_now_ns();
    if (now >= begin_ns) {
        *field += now - begin_ns;
    }
}

static double ns_ms(uint64_t ns) {
    return (double)ns / 1000000.0;
}

static uint32_t fallback_reason_index(const char *reason) {
    if (!reason) { return 15u; }
    if (strcmp(reason, "unsupported-fixed-function-state") == 0) { return 0u; }
    if (strcmp(reason, "multi-texture") == 0) { return 1u; }
    if (strcmp(reason, "texture-env-or-missing-texture") == 0) { return 2u; }
    if (strcmp(reason, "alpha-test") == 0) { return 3u; }
    if (strcmp(reason, "unsupported-topology") == 0) { return 4u; }
    if (strcmp(reason, "unsupported-blend-factor") == 0) { return 5u; }
    if (strcmp(reason, "color-mask") == 0) { return 6u; }
    if (strcmp(reason, "wide-line") == 0) { return 7u; }
    if (strcmp(reason, "point-size") == 0) { return 8u; }
    if (strcmp(reason, "clip-plane") == 0) { return 9u; }
    if (strcmp(reason, "no-window-surface") == 0) { return 10u; }
    if (strcmp(reason, "nonzero-texture-unit-only") == 0) { return 11u; }
    return 15u;
}

G1VK_EXPORT void g1vk_profile_count_fastpath_skip(G1VK_Context *ctx, const char *reason) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    uint32_t idx = fallback_reason_index(reason);
    if (idx < G1VK_PROFILE_FALLBACK_REASON_COUNT) {
        ctx->profile.fallback_reasons[idx]++;
    }
    if (ctx->profile_events) {
        const G1VK_TextureUnit *u0 = &ctx->texture_units[0];
        G1VK_Texture *tex = NULL;
        const G1VK_TextureLevel *lvl = NULL;
        if (u0->bound_texture_2d < ctx->texture_capacity) {
            tex = ctx->textures[u0->bound_texture_2d];
        }
        if (tex) {
            lvl = &tex->levels[0];
        }
        fprintf(stderr,
                "gles1vk-profile-event: fastpath_skip draw=%llu reason=%s "
                "caps=0x%08x tex0_en=%u tex0_bound=%u tex_alive=%u l0_def=%u l0=%dx%d fmt=0x%x type=0x%x "
                "env=0x%x env_color=%.3f/%.3f/%.3f/%.3f comb_rgb=0x%x comb_a=0x%x "
                "src_rgb=%x/%x/%x src_a=%x/%x/%x op_rgb=%x/%x/%x op_a=%x/%x/%x scale=%.3f/%.3f "
                "alpha_en=%u alpha_func=0x%x alpha_ref=%.4f blend_en=%u blend=0x%x/0x%x\n",
                (unsigned long long)(ctx->draw_calls + 1u), reason ? reason : "unknown",
                (unsigned int)ctx->enabled_caps,
                u0->texture_2d_enabled ? 1u : 0u, (unsigned int)u0->bound_texture_2d,
                (tex && tex->alive) ? 1u : 0u,
                (lvl && lvl->defined) ? 1u : 0u,
                lvl ? lvl->width : 0, lvl ? lvl->height : 0,
                lvl ? (unsigned int)lvl->format : 0u, lvl ? (unsigned int)lvl->type : 0u,
                (unsigned int)u0->env_mode, u0->env_color[0], u0->env_color[1], u0->env_color[2], u0->env_color[3],
                (unsigned int)u0->combine_rgb, (unsigned int)u0->combine_alpha,
                (unsigned int)u0->source_rgb[0], (unsigned int)u0->source_rgb[1], (unsigned int)u0->source_rgb[2],
                (unsigned int)u0->source_alpha[0], (unsigned int)u0->source_alpha[1], (unsigned int)u0->source_alpha[2],
                (unsigned int)u0->operand_rgb[0], (unsigned int)u0->operand_rgb[1], (unsigned int)u0->operand_rgb[2],
                (unsigned int)u0->operand_alpha[0], (unsigned int)u0->operand_alpha[1], (unsigned int)u0->operand_alpha[2],
                u0->rgb_scale, u0->alpha_scale,
                (ctx->enabled_caps & G1VK_CAP_ALPHA_TEST) ? 1u : 0u,
                (unsigned int)ctx->alpha_func, ctx->alpha_ref,
                (ctx->enabled_caps & G1VK_CAP_BLEND) ? 1u : 0u,
                (unsigned int)ctx->blend_src, (unsigned int)ctx->blend_dst);
    }
}

G1VK_EXPORT void g1vk_profile_note_gpu_queued_draw(G1VK_Context *ctx, uint32_t vertices, uint32_t indices) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    ctx->profile.gpu_queued_draws++;
    ctx->profile.vertices += vertices;
    ctx->profile.indices += indices;
}

G1VK_EXPORT void g1vk_profile_note_cpu_fallback_draw(G1VK_Context *ctx, uint32_t vertices, uint32_t indices) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    ctx->profile.cpu_fallback_draws++;
    ctx->profile.vertices += vertices;
    ctx->profile.indices += indices;
}

G1VK_EXPORT void g1vk_profile_note_draw_call(G1VK_Context *ctx, bool elements, uint32_t vertices, uint32_t indices) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    ctx->profile.draws++;
    if (elements) {
        ctx->profile.draw_elements++;
    } else {
        ctx->profile.draw_arrays++;
    }
    (void)vertices;
    (void)indices;
}

G1VK_EXPORT void g1vk_profile_note_gpu_upload(G1VK_Context *ctx, size_t bytes) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    ctx->profile.gpu_upload_calls++;
    ctx->profile.gpu_upload_bytes += (uint64_t)bytes;
}

G1VK_EXPORT void g1vk_profile_note_texture_shadow_upload(G1VK_Context *ctx, size_t bytes, uint64_t ns) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    ctx->profile.texture_shadow_uploads++;
    ctx->profile.texture_shadow_bytes += (uint64_t)bytes;
    ctx->profile.texture_shadow_ns += ns;
}

G1VK_EXPORT void g1vk_profile_note_texture_gpu_upload(G1VK_Context *ctx, size_t bytes, uint64_t ns) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    ctx->profile.texture_gpu_uploads++;
    ctx->profile.texture_gpu_bytes += (uint64_t)bytes;
    ctx->profile.texture_gpu_ns += ns;
}

G1VK_EXPORT void g1vk_profile_note_framebuffer_copy(G1VK_Context *ctx, uint32_t pixels, size_t bytes) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    ctx->profile.framebuffer_copy_calls++;
    ctx->profile.framebuffer_copy_pixels += (uint64_t)pixels;
    ctx->profile.framebuffer_copy_bytes += (uint64_t)bytes;
}

static void print_reasons(const G1VK_ProfileStats *p) {
    static const char *names[G1VK_PROFILE_FALLBACK_REASON_COUNT] = {
        "fixed-function", "multi-texture", "texture-env/missing", "alpha-test",
        "topology", "blend-factor", "color-mask", "wide-line", "point-size",
        "clip-plane", "no-window", "nonzero-texture-unit", "r12", "r13", "r14", "other"
    };
    bool any = false;
    for (uint32_t i = 0u; i < G1VK_PROFILE_FALLBACK_REASON_COUNT; ++i) {
        if (p->fallback_reasons[i]) { any = true; break; }
    }
    if (!any) {
        return;
    }
    fprintf(stderr, "gles1vk-profile: fallback_reasons");
    for (uint32_t i = 0u; i < G1VK_PROFILE_FALLBACK_REASON_COUNT; ++i) {
        if (p->fallback_reasons[i]) {
            fprintf(stderr, " %s=%llu", names[i], (unsigned long long)p->fallback_reasons[i]);
        }
    }
    fprintf(stderr, "\n");
}

G1VK_EXPORT void g1vk_profile_frame_end(G1VK_Context *ctx) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    uint64_t now = g1vk_profile_now_ns();
    G1VK_ProfileStats *p = &ctx->profile;
    if (p->frame_begin_ns && now >= p->frame_begin_ns) {
        p->frame_wall_ns += now - p->frame_begin_ns;
    }
    p->frame_no++;
    if (ctx->profile_fps_begin_ns == 0u) {
        ctx->profile_fps_begin_ns = now;
        ctx->profile_fps_frame_no = p->frame_no;
    } else if (now > ctx->profile_fps_begin_ns + 1000000000ull) {
        uint64_t frames = p->frame_no - ctx->profile_fps_frame_no;
        uint64_t ns = now - ctx->profile_fps_begin_ns;
        double fps = ns ? ((double)frames * 1000000000.0 / (double)ns) : 0.0;
        double avg_ms = frames ? ((double)ns / 1000000.0 / (double)frames) : 0.0;
        fprintf(stderr,
                "gles1vk-profile: fps=%.2f avg=%.3fms frames=%llu total=%llu gpu=%llu cpu=%llu tex_gpu=%llu/%llub fb=%llu/%llub\n",
                fps, avg_ms,
                (unsigned long long)frames,
                (unsigned long long)p->frame_no,
                (unsigned long long)p->gpu_queued_draws,
                (unsigned long long)p->cpu_fallback_draws,
                (unsigned long long)p->texture_gpu_uploads,
                (unsigned long long)p->texture_gpu_bytes,
                (unsigned long long)p->framebuffer_copy_calls,
                (unsigned long long)p->framebuffer_copy_bytes);
        ctx->profile_fps_begin_ns = now;
        ctx->profile_fps_frame_no = p->frame_no;
    }
    if (ctx->profile_interval == 0u || (p->frame_no % ctx->profile_interval) != 0u) {
        p->frame_begin_ns = now;
        return;
    }
    fprintf(stderr,
            "gles1vk-profile: frames=%llu wall=%.3fms swap=%.3fms draws=%llu arrays=%llu elems=%llu gpu=%llu cpu=%llu v=%llu i=%llu staged_client=%llu gpu_uploads=%llu/%llub\n",
            (unsigned long long)p->frame_no,
            ns_ms(p->frame_wall_ns), ns_ms(p->egl_swap_ns),
            (unsigned long long)p->draws,
            (unsigned long long)p->draw_arrays,
            (unsigned long long)p->draw_elements,
            (unsigned long long)p->gpu_queued_draws,
            (unsigned long long)p->cpu_fallback_draws,
            (unsigned long long)p->vertices,
            (unsigned long long)p->indices,
            (unsigned long long)p->staged_client_bytes,
            (unsigned long long)p->gpu_upload_calls,
            (unsigned long long)p->gpu_upload_bytes);
    fprintf(stderr,
            "gles1vk-profile: time stage=%.3fms lower=%.3fms raster=%.3fms vk_queue=%.3fms gpu_buffer=%.3fms tex_shadow=%.3fms tex_gpu=%.3fms fb_convert=%.3fms fb_upload=%.3fms acquire=%.3fms submit_wait=%.3fms queue_present=%.3fms wait_idle=%.3fms\n",
            ns_ms(p->draw_stage_ns), ns_ms(p->draw_lower_ns), ns_ms(p->draw_raster_ns),
            ns_ms(p->vk_queue_build_ns), ns_ms(p->draw_upload_ns), ns_ms(p->texture_shadow_ns),
            ns_ms(p->texture_gpu_ns), ns_ms(p->framebuffer_convert_ns), ns_ms(p->framebuffer_upload_ns),
            ns_ms(p->present_acquire_ns), ns_ms(p->present_submit_ns), ns_ms(p->present_queue_ns),
            ns_ms(p->present_wait_idle_ns));
    fprintf(stderr,
            "gles1vk-profile: texture shadow_uploads=%llu/%llub gpu_uploads=%llu/%llub framebuffer_copies=%llu/%llub pixels=%llu\n",
            (unsigned long long)p->texture_shadow_uploads,
            (unsigned long long)p->texture_shadow_bytes,
            (unsigned long long)p->texture_gpu_uploads,
            (unsigned long long)p->texture_gpu_bytes,
            (unsigned long long)p->framebuffer_copy_calls,
            (unsigned long long)p->framebuffer_copy_bytes,
            (unsigned long long)p->framebuffer_copy_pixels);
    print_reasons(p);
    uint64_t frame_no = p->frame_no;
    memset(p, 0, sizeof(*p));
    p->frame_no = frame_no;
    p->frame_begin_ns = now;
}

G1VK_EXPORT void g1vk_profile_flush(G1VK_Context *ctx, const char *why) {
    if (!ctx || !ctx->profile_enabled) {
        return;
    }
    if (ctx->profile.draws == 0u && ctx->profile.gpu_upload_calls == 0u && ctx->profile.texture_shadow_uploads == 0u && ctx->profile.framebuffer_copy_calls == 0u) {
        return;
    }
    fprintf(stderr, "gles1vk-profile: flush reason=%s\n", why ? why : "unknown");
    uint32_t keep = ctx->profile_interval;
    ctx->profile_interval = 1u;
    g1vk_profile_frame_end(ctx);
    ctx->profile_interval = keep;
}
