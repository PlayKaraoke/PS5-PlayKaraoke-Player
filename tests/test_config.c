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
  CHECK(c.ticker_count == 3, "default ticker_count 3");
  CHECK(c.ticker_msg[0] == '\0', "default ticker_msg empty");
  CHECK(c.upcoming_notice == 1, "default upcoming_notice on");
  CHECK(c.show_qr_playing == 1, "default show_qr_playing on");
  CHECK(c.av_offset_ms == 0, "default av_offset_ms 0");
  CHECK(c.wifi_qr_enabled == 0, "default wifi_qr_enabled off");
  CHECK(strcmp(c.admin_pin, "1234") == 0, "default admin_pin 1234");
  CHECK(c.applause_enabled == 1, "default applause on");
  CHECK(c.ambient_enabled == 1, "default ambient on");
  CHECK(c.ambient_volume == 35, "default ambient_volume 35");
  CHECK(c.ambient_use_folder == 0, "default ambient_use_folder 0");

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
  c.ticker_count = 4;
  snprintf(c.ticker_msg, sizeof c.ticker_msg, "Aniversário do Jorge!");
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

  CHECK(config_save_file(&c, path) == 0, "config_save_file succeeds");

  config_t loaded;
  CHECK(config_load_file(&loaded, path) == 0, "config_load_file succeeds");
  CHECK(loaded.lang == LANG_PT, "roundtrip lang");
  CHECK(strcmp(loaded.scan_root, "/mnt/usb1/Karaoke Master") == 0, "roundtrip scan_root");
  CHECK(loaded.autoplay == 0 && loaded.countdown_sec == 20, "roundtrip autoplay & countdown");
  CHECK(loaded.songs_per_singer == 2 && loaded.ticker_enabled == 0 && loaded.ticker_count == 4, "roundtrip limit & ticker");
  CHECK(strcmp(loaded.ticker_msg, "Aniversário do Jorge!") == 0, "roundtrip ticker_msg UTF-8");
  CHECK(loaded.upcoming_notice == 0 && loaded.show_qr_playing == 0, "roundtrip notices & qr");
  CHECK(loaded.av_offset_ms == 225, "roundtrip av_offset_ms");
  CHECK(loaded.wifi_qr_enabled == 1 && strcmp(loaded.wifi_ssid, "Festa do Jorge") == 0 &&
        strcmp(loaded.wifi_pass, "senha;123:ok") == 0, "roundtrip wifi");
  CHECK(strcmp(loaded.admin_pin, "4321") == 0, "roundtrip admin_pin");
  CHECK(loaded.applause_enabled == 0 && loaded.ambient_enabled == 0 && loaded.ambient_volume == 60 &&
        loaded.ambient_use_folder == 1 && strcmp(loaded.ambient_folder, "/mnt/usb1/Ambiente") == 0, "roundtrip audio");

  /* 3. Corrupted / out-of-range values clamp safely */
  FILE *f = fopen(path, "w");
  fprintf(f, "unknown_future_key=hello\n"
             "av_offset_ms=9999\n"
             "countdown_sec=99\n"
             "songs_per_singer=99\n"
             "admin_pin=abc\n"
             "ticker_count=9\n"
             "ambient_volume=2\n"
             "lang=pt\n");
  fclose(f);
  CHECK(config_load_file(&loaded, path) == 0, "load corrupted file ok");
  CHECK(loaded.lang == LANG_PT, "valid key preserved alongside invalid ones");
  CHECK(loaded.av_offset_ms == 600, "av_offset_ms clamped high to 600");
  CHECK(loaded.countdown_sec == 10, "invalid countdown_sec falls back to 10");
  CHECK(loaded.songs_per_singer == 5, "invalid songs_per_singer falls back to 5");
  CHECK(strcmp(loaded.admin_pin, "1234") == 0, "invalid pin falls back to 1234");
  CHECK(loaded.ticker_count == 5, "ticker_count clamped to 5");
  CHECK(loaded.ambient_volume == 10, "ambient_volume clamped low to 10");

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
  snprintf(c.ticker_msg, sizeof c.ticker_msg, "Feliz!\nlang=pt\nautoplay=0");
  CHECK(config_save_file(&c, path) == 0 && config_load_file(&loaded, path) == 0, "save/load newline test");
  CHECK(loaded.lang == LANG_EN && loaded.autoplay == 1, "newline in ticker_msg cannot inject earlier keys");
  CHECK(strchr(loaded.ticker_msg, '\n') == NULL && strchr(loaded.ticker_msg, '\r') == NULL,
        "newlines stripped from saved string fields");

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
