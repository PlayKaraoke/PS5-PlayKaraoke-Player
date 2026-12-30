/* PlayKaraoke PS5 — configurações persistentes (/data/playkaraoke/config.txt). */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "i18n.h"

typedef struct config {
  lang_t lang;
  char scan_root[512];
  int autoplay;
  int countdown_sec;
  int songs_per_singer;
  int ticker_enabled;
  int ticker_upcoming;
  int ticker_count;
  char ticker_upcoming_color[8];
  int ticker_text_on[3];
  char ticker_text[3][512];
  char ticker_text_color[3][8];
  char ticker_bg[8];
  int ticker_size;  /* 0=small, 1=medium, 2=large, 3=xlarge */
  int ticker_speed; /* 1..10 */
  int upcoming_notice;
  int show_qr_playing;
  int av_offset_ms;
  int wifi_qr_enabled;
  char wifi_ssid[64];
  char wifi_pass[64];
  char admin_pin[8];
  int applause_enabled;
  int ambient_enabled;
  int ambient_volume;
  int ambient_use_folder;
  char ambient_folder[512];
  int youtube_mode; /* 0=off, 1=admin+TV, 2=all */
} config_t;

void config_defaults(config_t *c);
void config_clamp(config_t *c);
int config_valid_pin(const char *pin);
int config_valid_hex_color(const char *s);
uint32_t config_parse_hex_color(const char *s, uint32_t fallback);
void config_normalize_hex_color(char dst[8], const char *fallback);
int config_parse_ticker_size(const char *s);
const char *config_ticker_size_name(int size);
void config_copy_utf8_clean(char *dst, size_t size, const char *src);

int config_load_file(config_t *c, const char *path);
int config_save_file(const config_t *c, const char *path);

/* Resolve um caminho USB salvo: se não existir no ponto original, tenta a mesma
 * subpasta em <usb_prefix>0..7. Devolve 1 se achou em `out`, 0 se fallback. */
int config_resolve_usb_path(const char *saved, const char *usb_prefix, char *out, size_t out_size);

/* Formata payload padrão WIFI:T:WPA|nopass;S:...;P:...;; com escape. */
void config_wifi_qr_payload(const char *ssid, const char *pass, char *out, size_t out_size);
