/* PlayKaraoke PS5 — configurações persistentes. Ver config.h. */

#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void config_defaults(config_t *c) {
  memset(c, 0, sizeof *c);
  c->lang = LANG_EN;
  c->autoplay = 1;
  c->countdown_sec = 10;
  c->songs_per_singer = 5;
  c->ticker_enabled = 1;
  c->ticker_upcoming = 1;
  c->ticker_count = 3;
  snprintf(c->ticker_upcoming_color, sizeof c->ticker_upcoming_color, "#FFFFFF");
  snprintf(c->ticker_text_color[0], sizeof c->ticker_text_color[0], "#FFD400");
  snprintf(c->ticker_text_color[1], sizeof c->ticker_text_color[1], "#FFFFFF");
  snprintf(c->ticker_text_color[2], sizeof c->ticker_text_color[2], "#FFFFFF");
  snprintf(c->ticker_bg, sizeof c->ticker_bg, "#000000");
  c->ticker_size = 1;
  c->ticker_speed = 5;
  c->upcoming_notice = 1;
  c->show_qr_playing = 1;
  c->av_offset_ms = 0;
  c->wifi_qr_enabled = 0;
  snprintf(c->admin_pin, sizeof c->admin_pin, "1234");
  c->applause_enabled = 1;
  c->ambient_enabled = 1;
  c->ambient_volume = 35;
  c->ambient_use_folder = 0;
  c->youtube_mode = 2;
}

int config_valid_pin(const char *pin) {
  if (!pin) return 0;
  for (int i = 0; i < 4; i++)
    if (!isdigit((unsigned char)pin[i])) return 0;
  return pin[4] == '\0';
}

int config_valid_hex_color(const char *s) {
  if (!s || s[0] != '#') return 0;
  for (int i = 1; i <= 6; i++)
    if (!isxdigit((unsigned char)s[i])) return 0;
  return s[7] == '\0';
}

uint32_t config_parse_hex_color(const char *s, uint32_t fallback) {
  if (!config_valid_hex_color(s)) return fallback;
  return (uint32_t)strtoul(s + 1, NULL, 16) & 0xFFFFFFu;
}

void config_normalize_hex_color(char dst[8], const char *fallback) {
  if (!config_valid_hex_color(dst)) {
    snprintf(dst, 8, "%s", fallback);
    return;
  }
  for (int i = 1; i <= 6; i++) dst[i] = (char)toupper((unsigned char)dst[i]);
}

int config_parse_ticker_size(const char *s) {
  if (!s) return 1;
  if (strcmp(s, "small") == 0 || strcmp(s, "0") == 0) return 0;
  if (strcmp(s, "medium") == 0 || strcmp(s, "1") == 0) return 1;
  if (strcmp(s, "large") == 0 || strcmp(s, "2") == 0) return 2;
  if (strcmp(s, "xlarge") == 0 || strcmp(s, "3") == 0) return 3;
  return 1;
}

const char *config_ticker_size_name(int size) {
  static const char *const names[] = {"small", "medium", "large", "xlarge"};
  return (size >= 0 && size <= 3) ? names[size] : "medium";
}

static int in_set(int v, const int *set, int n) {
  for (int i = 0; i < n; i++)
    if (set[i] == v) return 1;
  return 0;
}

static void clean_inplace(char *s) {
  char *w = s;
  for (char *r = s; *r; r++)
    if (*r != '\r' && *r != '\n') *w++ = *r;
  *w = '\0';
}

void config_clamp(config_t *c) {
  static const int countdowns[] = {5, 10, 15, 20, 30};
  static const int limits[] = {1, 2, 3, 5};
  clean_inplace(c->scan_root);
  for (int i = 0; i < 3; i++) clean_inplace(c->ticker_text[i]);
  clean_inplace(c->wifi_ssid);
  clean_inplace(c->wifi_pass);
  clean_inplace(c->ambient_folder);
  c->lang = c->lang == LANG_PT ? LANG_PT : LANG_EN;
  c->autoplay = c->autoplay ? 1 : 0;
  if (!in_set(c->countdown_sec, countdowns, 5)) c->countdown_sec = 10;
  if (!in_set(c->songs_per_singer, limits, 4)) c->songs_per_singer = 5;
  c->ticker_enabled = c->ticker_enabled ? 1 : 0;
  c->ticker_upcoming = c->ticker_upcoming ? 1 : 0;
  if (c->ticker_count < 1) c->ticker_count = 1;
  if (c->ticker_count > 5) c->ticker_count = 5;
  config_normalize_hex_color(c->ticker_upcoming_color, "#FFFFFF");
  for (int i = 0; i < 3; i++) {
    c->ticker_text_on[i] = c->ticker_text_on[i] ? 1 : 0;
    config_normalize_hex_color(c->ticker_text_color[i], i == 0 ? "#FFD400" : "#FFFFFF");
  }
  config_normalize_hex_color(c->ticker_bg, "#000000");
  if (c->ticker_size < 0 || c->ticker_size > 3) c->ticker_size = 1;
  if (c->ticker_speed < 1) c->ticker_speed = 1;
  if (c->ticker_speed > 10) c->ticker_speed = 10;
  c->upcoming_notice = c->upcoming_notice ? 1 : 0;
  c->show_qr_playing = c->show_qr_playing ? 1 : 0;
  if (c->av_offset_ms < -200) c->av_offset_ms = -200;
  if (c->av_offset_ms > 600) c->av_offset_ms = 600;
  c->av_offset_ms = ((c->av_offset_ms + (c->av_offset_ms >= 0 ? 12 : -12)) / 25) * 25;
  c->wifi_qr_enabled = c->wifi_qr_enabled ? 1 : 0;
  if (!config_valid_pin(c->admin_pin)) snprintf(c->admin_pin, sizeof c->admin_pin, "1234");
  c->applause_enabled = c->applause_enabled ? 1 : 0;
  c->ambient_enabled = c->ambient_enabled ? 1 : 0;
  if (c->ambient_volume < 10) c->ambient_volume = 10;
  if (c->ambient_volume > 100) c->ambient_volume = 100;
  c->ambient_volume = ((c->ambient_volume + 2) / 5) * 5;
  c->ambient_use_folder = c->ambient_use_folder ? 1 : 0;
  if (c->youtube_mode < 0 || c->youtube_mode > 2) c->youtube_mode = 2;
}

static void strip_eol(char *s) {
  size_t n = strlen(s);
  while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = '\0';
}

void config_copy_utf8_clean(char *dst, size_t size, const char *src) {
  if (!dst || size == 0) return;
  if (!src) { dst[0] = '\0'; return; }
  size_t o = 0;
  const unsigned char *p = (const unsigned char *)src;
  while (*p && o + 1 < size) {
    if (*p == '\r' || *p == '\n') { p++; continue; }
    if (*p >= 0x80u && (*p < 0xC2u || *p > 0xF4u)) { p++; continue; }
    size_t clen = 1;
    if ((*p & 0xE0u) == 0xC0u) clen = 2;
    else if ((*p & 0xF0u) == 0xE0u) clen = 3;
    else if ((*p & 0xF8u) == 0xF0u) clen = 4;
    size_t avail = 1;
    while (avail < clen && (p[avail] & 0xC0u) == 0x80u) avail++;
    if (avail < clen) {
      /* Byte solto/inválido na entrada: pula sem quebrar UTF-8. */
      p += avail;
      continue;
    }
    if (o + clen >= size) break;
    for (size_t k = 0; k < clen; k++) dst[o++] = (char)p[k];
    p += clen;
  }
  dst[o] = '\0';
}

int config_load_file(config_t *c, const char *path) {
  config_defaults(c);
  FILE *f = fopen(path, "r");
  if (!f) return -1;
  char line[1024];
  char legacy_msg[512] = "";
  int seen_text1 = 0;
  while (fgets(line, sizeof line, f)) {
    strip_eol(line);
    char *eq = strchr(line, '=');
    if (!eq) continue;
    *eq = '\0';
    const char *k = line, *v = eq + 1;
    if (strcmp(k, "lang") == 0) c->lang = strncmp(v, "pt", 2) == 0 ? LANG_PT : LANG_EN;
    else if (strcmp(k, "scan_root") == 0) config_copy_utf8_clean(c->scan_root, sizeof c->scan_root, v);
    else if (strcmp(k, "autoplay") == 0) c->autoplay = atoi(v);
    else if (strcmp(k, "countdown_sec") == 0) c->countdown_sec = atoi(v);
    else if (strcmp(k, "songs_per_singer") == 0) c->songs_per_singer = atoi(v);
    else if (strcmp(k, "ticker_enabled") == 0) c->ticker_enabled = atoi(v);
    else if (strcmp(k, "ticker_upcoming") == 0) c->ticker_upcoming = atoi(v);
    else if (strcmp(k, "ticker_count") == 0) c->ticker_count = atoi(v);
    else if (strcmp(k, "ticker_upcoming_color") == 0) config_copy_utf8_clean(c->ticker_upcoming_color, sizeof c->ticker_upcoming_color, v);
    else if (strcmp(k, "ticker_text1_on") == 0) { c->ticker_text_on[0] = atoi(v); seen_text1 = 1; }
    else if (strcmp(k, "ticker_text2_on") == 0) c->ticker_text_on[1] = atoi(v);
    else if (strcmp(k, "ticker_text3_on") == 0) c->ticker_text_on[2] = atoi(v);
    else if (strcmp(k, "ticker_text1") == 0) { config_copy_utf8_clean(c->ticker_text[0], sizeof c->ticker_text[0], v); seen_text1 = 1; }
    else if (strcmp(k, "ticker_text2") == 0) config_copy_utf8_clean(c->ticker_text[1], sizeof c->ticker_text[1], v);
    else if (strcmp(k, "ticker_text3") == 0) config_copy_utf8_clean(c->ticker_text[2], sizeof c->ticker_text[2], v);
    else if (strcmp(k, "ticker_text1_color") == 0) config_copy_utf8_clean(c->ticker_text_color[0], sizeof c->ticker_text_color[0], v);
    else if (strcmp(k, "ticker_text2_color") == 0) config_copy_utf8_clean(c->ticker_text_color[1], sizeof c->ticker_text_color[1], v);
    else if (strcmp(k, "ticker_text3_color") == 0) config_copy_utf8_clean(c->ticker_text_color[2], sizeof c->ticker_text_color[2], v);
    else if (strcmp(k, "ticker_bg") == 0) config_copy_utf8_clean(c->ticker_bg, sizeof c->ticker_bg, v);
    else if (strcmp(k, "ticker_size") == 0) c->ticker_size = config_parse_ticker_size(v);
    else if (strcmp(k, "ticker_speed") == 0) c->ticker_speed = atoi(v);
    else if (strcmp(k, "ticker_msg") == 0) config_copy_utf8_clean(legacy_msg, sizeof legacy_msg, v);
    else if (strcmp(k, "upcoming_notice") == 0) c->upcoming_notice = atoi(v);
    else if (strcmp(k, "show_qr_playing") == 0) c->show_qr_playing = atoi(v);
    else if (strcmp(k, "av_offset_ms") == 0) c->av_offset_ms = atoi(v);
    else if (strcmp(k, "wifi_qr_enabled") == 0) c->wifi_qr_enabled = atoi(v);
    else if (strcmp(k, "wifi_ssid") == 0) config_copy_utf8_clean(c->wifi_ssid, sizeof c->wifi_ssid, v);
    else if (strcmp(k, "wifi_pass") == 0) config_copy_utf8_clean(c->wifi_pass, sizeof c->wifi_pass, v);
    else if (strcmp(k, "admin_pin") == 0) config_copy_utf8_clean(c->admin_pin, sizeof c->admin_pin, v);
    else if (strcmp(k, "applause_enabled") == 0) c->applause_enabled = atoi(v);
    else if (strcmp(k, "ambient_enabled") == 0) c->ambient_enabled = atoi(v);
    else if (strcmp(k, "ambient_volume") == 0) c->ambient_volume = atoi(v);
    else if (strcmp(k, "ambient_source") == 0) c->ambient_use_folder = strcmp(v, "folder") == 0;
    else if (strcmp(k, "ambient_folder") == 0) config_copy_utf8_clean(c->ambient_folder, sizeof c->ambient_folder, v);
    else if (strcmp(k, "youtube_mode") == 0) c->youtube_mode = atoi(v);
  }
  fclose(f);
  if (!seen_text1 && legacy_msg[0]) {
    config_copy_utf8_clean(c->ticker_text[0], sizeof c->ticker_text[0], legacy_msg);
    c->ticker_text_on[0] = 1;
  }
  config_clamp(c);
  return 0;
}

int config_save_file(const config_t *c, const char *path) {
  config_t copy = *c;
  config_clamp(&copy);
  char tmp[1024];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "w");
  if (!f) return -1;
  fprintf(f, "lang=%s\n", copy.lang == LANG_PT ? "pt" : "en");
  fprintf(f, "scan_root=%s\n", copy.scan_root);
  fprintf(f, "autoplay=%d\n", copy.autoplay);
  fprintf(f, "countdown_sec=%d\n", copy.countdown_sec);
  fprintf(f, "songs_per_singer=%d\n", copy.songs_per_singer);
  fprintf(f, "ticker_enabled=%d\n", copy.ticker_enabled);
  fprintf(f, "ticker_upcoming=%d\n", copy.ticker_upcoming);
  fprintf(f, "ticker_count=%d\n", copy.ticker_count);
  fprintf(f, "ticker_upcoming_color=%s\n", copy.ticker_upcoming_color);
  for (int i = 0; i < 3; i++) {
    fprintf(f, "ticker_text%d_on=%d\n", i + 1, copy.ticker_text_on[i]);
    fprintf(f, "ticker_text%d=%s\n", i + 1, copy.ticker_text[i]);
    fprintf(f, "ticker_text%d_color=%s\n", i + 1, copy.ticker_text_color[i]);
  }
  fprintf(f, "ticker_bg=%s\n", copy.ticker_bg);
  fprintf(f, "ticker_size=%s\n", config_ticker_size_name(copy.ticker_size));
  fprintf(f, "ticker_speed=%d\n", copy.ticker_speed);
  fprintf(f, "upcoming_notice=%d\n", copy.upcoming_notice);
  fprintf(f, "show_qr_playing=%d\n", copy.show_qr_playing);
  fprintf(f, "av_offset_ms=%d\n", copy.av_offset_ms);
  fprintf(f, "wifi_qr_enabled=%d\n", copy.wifi_qr_enabled);
  fprintf(f, "wifi_ssid=%s\n", copy.wifi_ssid);
  fprintf(f, "wifi_pass=%s\n", copy.wifi_pass);
  fprintf(f, "admin_pin=%s\n", copy.admin_pin);
  fprintf(f, "applause_enabled=%d\n", copy.applause_enabled);
  fprintf(f, "ambient_enabled=%d\n", copy.ambient_enabled);
  fprintf(f, "ambient_volume=%d\n", copy.ambient_volume);
  fprintf(f, "ambient_source=%s\n", copy.ambient_use_folder ? "folder" : "builtin");
  fprintf(f, "ambient_folder=%s\n", copy.ambient_folder);
  fprintf(f, "youtube_mode=%d\n", copy.youtube_mode);
  if (fclose(f) != 0) {
    unlink(tmp);
    return -1;
  }
  if (rename(tmp, path) != 0) {
    unlink(tmp);
    return -1;
  }
  return 0;
}

int config_resolve_usb_path(const char *saved, const char *usb_prefix, char *out, size_t out_size) {
  if (!saved || !saved[0]) return 0;
  if (access(saved, R_OK) == 0) {
    snprintf(out, out_size, "%s", saved);
    return 1;
  }
  if (!usb_prefix || !usb_prefix[0]) return 0;
  size_t plen = strlen(usb_prefix);
  if (strncmp(saved, usb_prefix, plen) != 0) return 0;
  if (saved[plen] < '0' || saved[plen] > '7') return 0;
  /* Só migra de porta USB quando há subpasta real (evita cair numa partição EFI vazia). */
  if (saved[plen + 1] != '/' || saved[plen + 2] == '\0') return 0;
  const char *suffix = saved + plen + 1;
  for (int d = 0; d < 8; d++) {
    snprintf(out, out_size, "%s%d%s", usb_prefix, d, suffix);
    if (access(out, R_OK) == 0) return 1;
  }
  out[0] = '\0';
  return 0;
}

static size_t append_wifi_escaped(char *out, size_t o, size_t size, const char *s) {
  for (; *s && o + 2 < size; s++) {
    if (*s == '\\' || *s == ';' || *s == ',' || *s == ':' || *s == '"') out[o++] = '\\';
    out[o++] = *s;
  }
  out[o] = '\0';
  return o;
}

void config_wifi_qr_payload(const char *ssid, const char *pass, char *out, size_t out_size) {
  if (!out || out_size == 0) return;
  int has_pass = pass && pass[0];
  size_t o = (size_t)snprintf(out, out_size, "WIFI:T:%s;S:", has_pass ? "WPA" : "nopass");
  if (o >= out_size) o = out_size - 1;
  o = append_wifi_escaped(out, o, out_size, ssid ? ssid : "");
  if (has_pass) {
    o += (size_t)snprintf(out + o, out_size - o, ";P:");
    if (o >= out_size) o = out_size - 1;
    o = append_wifi_escaped(out, o, out_size, pass);
  }
  snprintf(out + o, out_size - o, ";;");
}
