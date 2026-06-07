#include "gles1vk_internal.h"

#if defined(__GNUC__) || defined(__clang__)
__attribute__((destructor))
static void g1vk_library_fini(void) {
    G1VK_Context *ctx = g1vk_peek_context();
    if (ctx) {
        g1vk_destroy_context(ctx);
    }
}
#endif
