/* PlayKaraoke PS5 — tela de Configurações na TV (PLK 2027). */

#pragma once

#include "config.h"
#include "ui.h"

typedef enum {
  SV_NONE,
  SV_UP,
  SV_DOWN,
  SV_LEFT,
  SV_RIGHT,
  SV_CROSS,
  SV_CIRCLE,
} sv_action_t;

typedef enum {
  SV_RES_NONE = 0,
  SV_RES_CLOSE,
  SV_RES_SAVED,
  SV_RES_PICK_SCAN_ROOT,
  SV_RES_PICK_AMBIENT_FOLDER,
  SV_RES_RESCAN,
  SV_RES_EDIT_PIN,
} sv_result_t;

typedef struct settings_view {
  int sel;
  int scroll;
} settings_view_t;

void settings_view_open(settings_view_t *v);
void settings_view_draw(ui_t *ui, const config_t *cfg, settings_view_t *v,
                        const char *admin_url, int scanning, int scan_found, int lib_count);
sv_result_t settings_view_act(config_t *cfg, settings_view_t *v, sv_action_t act);
