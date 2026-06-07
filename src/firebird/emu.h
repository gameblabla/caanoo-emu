#ifndef CAANOO_FB_EMU_H
#define CAANOO_FB_EMU_H
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#define unlikely(x) __builtin_expect(!!(x), 0)
#define likely(x) __builtin_expect(!!(x), 1)
#ifdef __cplusplus
extern "C" {
#endif
extern int cycle_count_delta __asm__("cycle_count_delta");
extern uint32_t cpu_events __asm__("cpu_events");
#define EVENT_IRQ 1
#define EVENT_FIQ 2
#define EVENT_RESET 4
#define EVENT_DEBUG_STEP 8
#define EVENT_WAITING 16
#define EVENT_SLEEP 32
extern bool exiting;
void warn(const char *fmt, ...);
__attribute__((noreturn)) void error(const char *fmt, ...);
void emuprintf(const char *fmt, ...);
void logprintf(int type, const char *fmt, ...);
__attribute__((noreturn)) void return_to_loop(void);
#ifdef __cplusplus
}
#endif
#endif
