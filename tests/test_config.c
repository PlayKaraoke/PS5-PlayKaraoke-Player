#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "config.h"

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { fails++; printf("FAIL: %s\n", msg); } else printf("ok   %s\n", msg); } while (0)

static void rm_tree(const char *dir) {
  char cmd[512];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  (void)system(cmd);
}

static int saver_calls = 0;
static void dummy_saver(void *ctx) {
  (void)ctx;
  saver_calls++;
}

int main(void) {
  /* 1. Defaults */
  config_t c;
  config_defaults(&c);
  CHECK(c.lang == LANG_EN, "default lang EN");
  CHECK(c.scan_root[0] == '\0', "default scan_root empty");
  CHECK(c.autoplay == 1, "default autoplay on");
  CHECK(c.countdown_sec == 10, "default countdown 10s");
  CHECK(c.songs_per_singer == 5, "default songs_per_singer 5");
  CHECK(c.ticker_enabled == 1, "default ticker on");
  CHECK(c.ticker_upcoming == 1, "default ticker_upcoming on");
  CHECK(c.ticker_count == 3, "default ticker_count 3");
  CHECK(strcmp(c.ticker_upcoming_color, "#FFFFFF") == 0, "default ticker_upcoming_color #FFFFFF");
  CHECK(c.ticker_text_on[0] == 0 && c.ticker_text_on[1] == 0 && c.ticker_text_on[2] == 0, "default ticker_text_on all 0");
  CHECK(c.ticker_text[0][0] == '\0' && c.ticker_text[1][0] == '\0' && c.ticker_text[2][0] == '\0', "default ticker_text all empty");
  CHECK(strcmp(c.ticker_text_color[0], "#FFD400") == 0 &&
        strcmp(c.ticker_text_color[1], "#FFFFFF") == 0 &&
        strcmp(c.ticker_text_color[2], "#FFFFFF") == 0, "default ticker_text_color");
  CHECK(strcmp(c.ticker_bg, "#000000") == 0, "default ticker_bg #000000");
  CHECK(c.ticker_size == 1, "default ticker_size medium (1)");
  CHECK(c.ticker_speed == 5, "default ticker_speed 5");
  CHECK(c.upcoming_notice == 1, "default upcoming_notice on");
  CHECK(c.show_qr_playing == 1, "default show_qr_playing on");
  CHECK(c.av_offset_ms == 0, "default av_offset_ms 0");
  CHECK(c.wifi_qr_enabled == 0, "default wifi_qr_enabled off");
  CHECK(strcmp(c.admin_pin, "1234") == 0, "default admin_pin 1234");
  CHECK(c.applause_enabled == 1, "default applause on");
  CHECK(c.ambient_enabled == 1, "default ambient on");
  CHECK(c.ambient_volume == 35, "default ambient_volume 35");
  CHECK(c.ambient_use_folder == 0, "default ambient_use_folder 0");
  CHECK(c.youtube_mode == 1, "default youtube_mode on (1)");

  /* 2. Save + Load round-trip */
  char tmp[] = "/tmp/pk_cfg_XXXXXX";
  CHECK(mkdtemp(tmp) != NULL, "mkdtemp ok");
  char path[512];
  snprintf(path, sizeof path, "%s/config.txt", tmp);

  c.lang = LANG_PT;
  snprintf(c.scan_root, sizeof c.scan_root, "/mnt/usb1/Karaoke Master");
  c.autoplay = 0;
  c.countdown_sec = 20;
  c.songs_per_singer = 2;
  c.ticker_enabled = 0;
  c.ticker_upcoming = 0;
  c.ticker_count = 1;
  snprintf(c.ticker_upcoming_color, sizeof c.ticker_upcoming_color, "#00ffcc");
  c.ticker_text_on[0] = 1;
  snprintf(c.ticker_text[0], sizeof c.ticker_text[0], "*Aniversário* do Jorge!");
  snprintf(c.ticker_text_color[0], sizeof c.ticker_text_color[0], "#ff5500");
  c.ticker_text_on[1] = 1;
  snprintf(c.ticker_text[1], sizeof c.ticker_text[1], "Peça pelo QR code");
  snprintf(c.ticker_text_color[1], sizeof c.ticker_text_color[1], "#aabbcc");
  c.ticker_text_on[2] = 0;
  snprintf(c.ticker_text[2], sizeof c.ticker_text[2], "Aviso 3");
  snprintf(c.ticker_text_color[2], sizeof c.ticker_text_color[2], "#123456");
  snprintf(c.ticker_bg, sizeof c.ticker_bg, "#181826");
  c.ticker_size = 3;
  c.ticker_speed = 8;
  c.upcoming_notice = 0;
  c.show_qr_playing = 0;
  c.av_offset_ms = 225;
  c.wifi_qr_enabled = 1;
  snprintf(c.wifi_ssid, sizeof c.wifi_ssid, "Festa do Jorge");
  snprintf(c.wifi_pass, sizeof c.wifi_pass, "senha;123:ok");
  snprintf(c.admin_pin, sizeof c.admin_pin, "4321");
  c.applause_enabled = 0;
  c.ambient_enabled = 0;
  c.ambient_volume = 60;
  c.ambient_use_folder = 1;
  snprintf(c.ambient_folder, sizeof c.ambient_folder, "/mnt/usb1/Ambiente");
  c.youtube_mode = 0;

  CHECK(config_save_file(&c, path) == 0, "config_save_file succeeds");

  config_t loaded;
  CHECK(config_load_file(&loaded, path) == 0, "config_load_file succeeds");
  CHECK(loaded.lang == LANG_PT, "roundtrip lang");
  CHECK(strcmp(loaded.scan_root, "/mnt/usb1/Karaoke Master") == 0, "roundtrip scan_root");
  CHECK(loaded.autoplay == 0 && loaded.countdown_sec == 20, "roundtrip autoplay & countdown");
  CHECK(loaded.songs_per_singer == 2 && loaded.ticker_enabled == 0 && loaded.ticker_upcoming == 0 &&
        loaded.ticker_count == 1, "roundtrip limit & ticker flags/count");
  CHECK(strcmp(loaded.ticker_upcoming_color, "#00FFCC") == 0, "roundtrip ticker_upcoming_color normalized uppercase");
  CHECK(loaded.ticker_text_on[0] == 1 && strcmp(loaded.ticker_text[0], "*Aniversário* do Jorge!") == 0 &&
        strcmp(loaded.ticker_text_color[0], "#FF5500") == 0, "roundtrip ticker_text1 UTF-8 + bold + color");
  CHECK(loaded.ticker_text_on[1] == 1 && strcmp(loaded.ticker_text[1], "Peça pelo QR code") == 0 &&
        strcmp(loaded.ticker_text_color[1], "#AABBCC") == 0, "roundtrip ticker_text2");
  CHECK(loaded.ticker_text_on[2] == 0 && strcmp(loaded.ticker_text[2], "Aviso 3") == 0 &&
        strcmp(loaded.ticker_text_color[2], "#123456") == 0, "roundtrip ticker_text3");
  CHECK(strcmp(loaded.ticker_bg, "#181826") == 0 && loaded.ticker_size == 3 && loaded.ticker_speed == 8,
        "roundtrip ticker_bg/size/speed");
  CHECK(loaded.upcoming_notice == 0 && loaded.show_qr_playing == 0, "roundtrip notices & qr");
  CHECK(loaded.av_offset_ms == 225, "roundtrip av_offset_ms");
  CHECK(loaded.wifi_qr_enabled == 1 && strcmp(loaded.wifi_ssid, "Festa do Jorge") == 0 &&
        strcmp(loaded.wifi_pass, "senha;123:ok") == 0, "roundtrip wifi");
  CHECK(strcmp(loaded.admin_pin, "4321") == 0, "roundtrip admin_pin");
  CHECK(loaded.applause_enabled == 0 && loaded.ambient_enabled == 0 && loaded.ambient_volume == 60 &&
        loaded.ambient_use_folder == 1 && strcmp(loaded.ambient_folder, "/mnt/usb1/Ambiente") == 0, "roundtrip audio");
  CHECK(loaded.youtube_mode == 0, "roundtrip youtube_mode off (0)");

  /* 3. Corrupted / out-of-range values clamp safely */
  FILE *f = fopen(path, "w");
  fprintf(f, "unknown_future_key=hello\n"
             "av_offset_ms=9999\n"
             "countdown_sec=99\n"
             "songs_per_singer=99\n"
             "admin_pin=abc\n"
             "ticker_count=9\n"
             "ticker_size=99\n"
             "ticker_speed=99\n"
             "ticker_bg=notacolor\n"
             "ticker_upcoming_color=#12345\n"
             "ticker_text1_color=#GGGGGG\n"
             "ambient_volume=2\n"
             "youtube_mode=99\n"
             "lang=pt\n");
  fclose(f);
  CHECK(config_load_file(&loaded, path) == 0, "load corrupted file ok");
  CHECK(loaded.lang == LANG_PT, "valid key preserved alongside invalid ones");
  CHECK(loaded.av_offset_ms == 600, "av_offset_ms clamped high to 600");
  CHECK(loaded.countdown_sec == 10, "invalid countdown_sec falls back to 10");
  CHECK(loaded.songs_per_singer == 5, "invalid songs_per_singer falls back to 5");
  CHECK(strcmp(loaded.admin_pin, "1234") == 0, "invalid pin falls back to 1234");
  CHECK(loaded.ticker_count == 5, "ticker_count clamped to 5");
  CHECK(loaded.ticker_size == 1, "invalid ticker_size falls back to medium (1)");
  CHECK(loaded.ticker_speed == 10, "ticker_speed clamped high to 10");
  CHECK(strcmp(loaded.ticker_bg, "#000000") == 0, "invalid ticker_bg falls back to #000000");
  CHECK(strcmp(loaded.ticker_upcoming_color, "#FFFFFF") == 0, "invalid ticker_upcoming_color falls back to #FFFFFF");
  CHECK(strcmp(loaded.ticker_text_color[0], "#FFD400") == 0, "invalid ticker_text1_color falls back to #FFD400");
  CHECK(loaded.ambient_volume == 10, "ambient_volume clamped low to 10");
  CHECK(loaded.youtube_mode == 1, "nonzero youtube_mode normalizes to on (1)");

  loaded.ticker_count = 0;
  loaded.ticker_speed = -5;
  config_clamp(&loaded);
  CHECK(loaded.ticker_count == 1 && loaded.ticker_speed == 1, "ticker_count/speed clamp low to 1");
  CHECK(config_valid_hex_color("#00aAfF") == 1 && config_valid_hex_color("00aaff") == 0 &&
        config_valid_hex_color("#123") == 0 && config_valid_hex_color("#12345G") == 0, "hex color validator");
  CHECK(config_parse_hex_color("#1a2B3c", 0) == 0x1A2B3Cu && config_parse_hex_color("bad", 0xABCDEFu) == 0xABCDEFu,
        "hex color parser");

  /* 3b. Legacy ticker_msg migration + explicit ticker_text1 precedence in any key order */
  f = fopen(path, "w");
  fprintf(f, "ticker_msg=Feliz Aniversário!\n");
  fclose(f);
  CHECK(config_load_file(&loaded, path) == 0 && loaded.ticker_text_on[0] == 1 &&
        strcmp(loaded.ticker_text[0], "Feliz Aniversário!") == 0, "legacy ticker_msg migrates to text1 on");

  f = fopen(path, "w");
  fprintf(f, "ticker_text1=Novo Aviso\nticker_text1_on=0\nticker_msg=Velho Aviso\n");
  fclose(f);
  CHECK(config_load_file(&loaded, path) == 0 && loaded.ticker_text_on[0] == 0 &&
        strcmp(loaded.ticker_text[0], "Novo Aviso") == 0, "explicit ticker_text1 wins over trailing ticker_msg");

  f = fopen(path, "w");
  fprintf(f, "ticker_msg=Velho Aviso\nticker_text1=Novo Aviso\nticker_text1_on=0\n");
  fclose(f);
  CHECK(config_load_file(&loaded, path) == 0 && loaded.ticker_text_on[0] == 0 &&
        strcmp(loaded.ticker_text[0], "Novo Aviso") == 0, "explicit ticker_text1 wins over leading ticker_msg");

  loaded.av_offset_ms = -999;
  config_clamp(&loaded);
  CHECK(loaded.av_offset_ms == -200, "av_offset_ms clamped low to -200");
  loaded.av_offset_ms = 133;
  config_clamp(&loaded);
  CHECK(loaded.av_offset_ms == 125, "av_offset_ms snapped to 25ms step");
  CHECK(config_valid_pin("0000") == 1 && config_valid_pin("123") == 0 && config_valid_pin("12a4") == 0, "pin validator");

  /* 4. USB mount shift fallback */
  char u0[512], u0sub[512], u1sub[512], prefix[512], resolved[512];
  snprintf(prefix, sizeof prefix, "%s/usb", tmp);
  snprintf(u0, sizeof u0, "%s0", prefix);
  snprintf(u0sub, sizeof u0sub, "%s0/Karaoke Master", prefix);
  snprintf(u1sub, sizeof u1sub, "%s1/Karaoke Master", prefix);
  mkdir(u0, 0755);
  mkdir(u0sub, 0755);

  CHECK(config_resolve_usb_path(u0sub, prefix, resolved, sizeof resolved) == 1 &&
        strcmp(resolved, u0sub) == 0, "exact usb path resolves directly");
  CHECK(config_resolve_usb_path(u1sub, prefix, resolved, sizeof resolved) == 1 &&
        strcmp(resolved, u0sub) == 0, "shifted usb1 -> usb0 resolves automatically");
  char missing[512];
  snprintf(missing, sizeof missing, "%s1/Nao Existe", prefix);
  CHECK(config_resolve_usb_path(missing, prefix, resolved, sizeof resolved) == 0, "missing on all usb returns 0");
  char bare_u1[512];
  snprintf(bare_u1, sizeof bare_u1, "%s1", prefix);
  CHECK(config_resolve_usb_path(bare_u1, prefix, resolved, sizeof resolved) == 0,
        "bare missing drive root usb1 does NOT silently shift onto usb0");

  /* 4b. Regressão Important #3: newline em string nao injeta chave anterior em config.txt */
  config_defaults(&c);
  snprintf(c.ticker_text[0], sizeof c.ticker_text[0], "Feliz!\nlang=pt\nautoplay=0");
  c.ticker_text_on[0] = 1;
  CHECK(config_save_file(&c, path) == 0 && config_load_file(&loaded, path) == 0, "save/load newline test");
  CHECK(loaded.lang == LANG_EN && loaded.autoplay == 1, "newline in ticker_text cannot inject earlier keys");
  CHECK(strchr(loaded.ticker_text[0], '\n') == NULL && strchr(loaded.ticker_text[0], '\r') == NULL,
        "newlines stripped from saved string fields");

  /* 4c. Regressão Critical #1: UTF-8 multi-byte nao corta no meio e suporta 200 chars acentuados */
  char utf8_200[405];
  for (int i = 0; i < 200; i++) {
    utf8_200[i * 2] = (char)0xC3;
    utf8_200[i * 2 + 1] = (char)0xA3; /* 'ã' = 2 bytes */
  }
  utf8_200[400] = '\0';
  config_defaults(&c);
  config_copy_utf8_clean(c.ticker_text[0], sizeof c.ticker_text[0], utf8_200);
  c.ticker_text_on[0] = 1;
  CHECK(strlen(c.ticker_text[0]) == 400, "200 accented UTF-8 chars (400 bytes) fit without truncation");
  CHECK(config_save_file(&c, path) == 0 && config_load_file(&loaded, path) == 0, "save/load 400-byte UTF-8 ok");
  CHECK(strcmp(loaded.ticker_text[0], utf8_200) == 0, "400-byte UTF-8 ticker_text survives roundtrip");

  char cut[6];
  config_copy_utf8_clean(cut, sizeof cut, "a\xC3\xA3\xC3\xA3\xC3\xA3"); /* 1 + 2 + 2 = 5 fits in 6; next 2-byte would split */
  CHECK(strcmp(cut, "a\xC3\xA3\xC3\xA3") == 0, "exact UTF-8 fit keeps full codepoints");
  char cut_odd[5];
  config_copy_utf8_clean(cut_odd, sizeof cut_odd, "a\xC3\xA3\xC3\xA3"); /* max 4 bytes: 'a'(1) + 'ã'(2) = 3, stops before splitting 2nd 'ã' */
  CHECK(strcmp(cut_odd, "a\xC3\xA3") == 0, "UTF-8 truncation never emits dangling lead byte");

  /* 5. Wi-Fi QR payload escaping */
  char qr[256];
  config_wifi_qr_payload("Festa;Jorge:1", "a\\b,\"c\"", qr, sizeof qr);
  CHECK(strcmp(qr, "WIFI:T:WPA;S:Festa\\;Jorge\\:1;P:a\\\\b\\,\\\"c\\\";;") == 0, "wifi qr escapes special chars");
  config_wifi_qr_payload("Aberta", "", qr, sizeof qr);
  CHECK(strcmp(qr, "WIFI:T:nopass;S:Aberta;;") == 0, "wifi qr open network uses nopass");

  /* 6. i18n saver hook prevents wiping config.txt */
  saver_calls = 0;
  i18n_set_saver(dummy_saver, NULL);
  i18n_set(LANG_PT);
  CHECK(g_lang == LANG_PT && saver_calls == 1, "i18n_set invokes registered saver hook");

  rm_tree(tmp);
  printf("%d falha(s)\n", fails);
  return fails != 0;
}
