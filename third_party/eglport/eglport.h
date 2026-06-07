/*
 * Clean SDL 1.2 EGL helper derived from eglport-code-0-r7 and the Caanoo/GCW0
 * eglport.c variant supplied with this project.
 *
 * This is intentionally isolated from the main caanoo-layer build.  The main
 * launcher uses sdl12-compat + SDL2 + gles1vk; this file is for legacy/native
 * SDL 1.2 ports that need a small EGL_Open/EGL_SwapBuffers wrapper.
 */
#ifndef CAANOO_EGLPORT_H
#define CAANOO_EGLPORT_H

#include <stdbool.h>
#include <stdint.h>
#include <EGL/egl.h>

#ifdef __cplusplus
extern "C" {
#endif

int8_t EGL_OpenEx(uint16_t width, uint16_t height, uint16_t depth, bool vsync);
int8_t EGL_Open(uint16_t width, uint16_t height);
void EGL_Close(void);
void EGL_SwapBuffers(void);

#ifdef __cplusplus
}
#endif

#endif /* CAANOO_EGLPORT_H */
