#pragma once

#ifdef __cplusplus
extern "C++" {
#endif

int caanoo_layer_main(int argc, char **argv);
void caanoo_layer_request_stop(int code);
void caanoo_layer_set_event_pump(void (*fn)(void *), void *userdata);

#ifdef __cplusplus
}
#endif
