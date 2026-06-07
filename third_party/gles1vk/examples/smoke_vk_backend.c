#include "../src/gles1vk_internal.h"

#include <stdio.h>

int main(void) {
    G1VK_Context *ctx = g1vk_context_create();
    if (!ctx) {
        fprintf(stderr, "failed to create context\n");
        return 1;
    }

    printf("vendor:   %s\n", glGetString(GL_VENDOR));
    printf("renderer: %s\n", glGetString(GL_RENDERER));
    printf("version:  %s\n", glGetString(GL_VERSION));
    printf("vk_ready: %s\n", g1vk_vk_backend_ready(ctx) ? "yes" : "no");

    if (g1vk_vk_backend_ready(ctx)) {
        if (!g1vk_vk_begin_oneshot(ctx)) {
            fprintf(stderr, "vk one-shot begin failed\n");
            g1vk_destroy_context(ctx);
            return 1;
        }
        if (!g1vk_vk_submit_oneshot(ctx)) {
            fprintf(stderr, "vk one-shot submit failed\n");
            g1vk_destroy_context(ctx);
            return 1;
        }
        printf("vk_empty_submit: ok queue_family=%u\n", ctx->vk.queue_family);
    } else {
        printf("vk_empty_submit: skipped\n");
    }

    g1vk_destroy_context(ctx);
    return 0;
}
