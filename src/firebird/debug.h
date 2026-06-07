#ifndef CAANOO_FB_DEBUG_H
#define CAANOO_FB_DEBUG_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
extern bool gdb_connected;
enum DBG_REASON { DBG_USER, DBG_EXCEPTION, DBG_EXEC_BREAKPOINT, DBG_READ_BREAKPOINT, DBG_WRITE_BREAKPOINT };
void debugger(enum DBG_REASON reason, uint32_t addr);
void gui_debug_printf(const char *fmt, ...);
#ifdef __cplusplus
}
#endif
#endif
