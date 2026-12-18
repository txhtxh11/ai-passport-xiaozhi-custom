#pragma once
#include "app/app_plays.h"
#include <stdbool.h>
#include <stdint.h>

void cityfm_init(const app_plays_config_t *config);
void cityfm_start(void);
void cityfm_stop(void);
void cityfm_key(int key); // 0=up,1=down,2=ok
void cityfm_leave(void);  // long OK: stop player, no LVGL access
typedef struct {
    unsigned station, count, volume;
    const char *name, *band, *scope, *status;
    bool playing;
} cityfm_view_t;
void cityfm_snapshot(cityfm_view_t *out);

// All four require the LVGL lock.
void ui_cityfm_open(void);
void ui_cityfm_close(void);
void ui_cityfm_update(void);
