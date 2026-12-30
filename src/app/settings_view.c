/* PlayKaraoke PS5 — tela de Configurações na TV. Ver settings_view.h. */

#include "settings_view.h"

#include <stdio.h>
#include <string.h>

#define SET_LIST_Y 190
#define SET_ROW_H 86
#define SET_ROWS 8

typedef enum {
  ITEM_SCAN_ROOT = 0,
  ITEM_RESCAN,
  ITEM_AUTOPLAY,
  ITEM_COUNTDOWN,
  ITEM_LIMIT,
  ITEM_TICKER,
  ITEM_TICKER_COUNT,
  ITEM_TICKER_SIZE,
  ITEM_TICKER_SPEED,
  ITEM_TICKER_BG,
  ITEM_UPCOMING,
  ITEM_QR_PLAYING,
  ITEM_AV_OFFSET,
  ITEM_APPLAUSE,
  ITEM_AMBIENT,
  ITEM_AMBIENT_VOL,
  ITEM_AMBIENT_SRC,
  ITEM_YOUTUBE,
  ITEM_WIFI_QR,
  ITEM_ADMIN_PIN,
  ITEM_LANG,
  ITEM_COUNT
} setting_item_t;

static int step_in_set(int cur, const int *set, int n, int dir) {
  int idx = 0;
  for (int i = 0; i < n; i++)
    if (set[i] == cur) { idx = i; break; }
  idx = (idx + dir + n) % n;
  return set[idx];
}

void settings_view_open(settings_view_t *v) {
  v->sel = 0;
  v->scroll = 0;
}

static void format_folder(const char *path, char *out, size_t size) {
  if (!path || !path[0]) {
    snprintf(out, size, "%s", TR("All drives", "Todos os HDs"));
    return;
  }
  if (strncmp(path, "/mnt/usb", 8) == 0 && path[8] >= '0' && path[8] <= '7') {
    snprintf(out, size, "%s %c%s", TR("USB", "USB"), path[8], path + 9);
    return;
  }
  snprintf(out, size, "%s", path);
}

void settings_view_draw(ui_t *ui, const config_t *cfg, settings_view_t *v,
                        const char *admin_url, int scanning, int scan_found, int lib_count) {
  ui_clear(ui, UI_BG);
  ui_gradient_rect(ui, 0, 0, UI_W, 5);
  ui_text(ui, FONT_HEADING, TR("Settings", "Configurações"), 80, 52, UI_TEXT, ALIGN_LEFT, 0);
  ui_text(ui, FONT_SMALL, TR("Party mode, USB folder, Bluetooth sync and Admin access",
                             "Modo festa, pasta do HD, sincronia Bluetooth e acesso Admin"),
          80, 114, UI_TEXT_2, ALIGN_LEFT, 1400);

  if (v->sel < v->scroll) v->scroll = v->sel;
  if (v->sel >= v->scroll + SET_ROWS) v->scroll = v->sel - SET_ROWS + 1;

  ui_card(ui, 64, SET_LIST_Y - 14, UI_W - 128, SET_ROWS * SET_ROW_H + 24, 20);

  for (int r = 0; r < SET_ROWS && v->scroll + r < ITEM_COUNT; r++) {
    int i = v->scroll + r;
    int y = SET_LIST_Y + r * SET_ROW_H;
    int sel = (i == v->sel);
    if (sel) {
      ui_box(ui, 80, y, UI_W - 160, SET_ROW_H - 8, 12, UI_PANEL_HI, 255);
      ui_gradient_rect(ui, 80, y + 12, 5, SET_ROW_H - 32);
    }

    const char *label = "";
    char sub[192] = "";
    char val[160] = "";
    Uint32 val_bg = UI_FIELD, val_fg = UI_ACCENT;

    switch ((setting_item_t)i) {
      case ITEM_SCAN_ROOT:
        label = TR("Music folder", "Pasta das músicas");
        format_folder(cfg->scan_root, sub, sizeof sub);
        snprintf(val, sizeof val, "%s", TR("Choose", "Escolher"));
        break;
      case ITEM_RESCAN:
        label = TR("Rescan library now", "Reescanear biblioteca agora");
        if (scanning)
          snprintf(sub, sizeof sub, TR("Scanning... %d songs found", "Buscando... %d músicas encontradas"), scan_found);
        else
          snprintf(sub, sizeof sub, TR("Library: %d songs", "Biblioteca: %d músicas"), lib_count);
        snprintf(val, sizeof val, "%s", scanning ? TR("Scanning", "Buscando") : TR("Rescan", "Reescanear"));
        break;
      case ITEM_AUTOPLAY:
        label = TR("Autoplay", "Autoplay");
        snprintf(sub, sizeof sub, "%s", TR("Start next turn countdown automatically", "Inicia a contagem do próximo cantor sozinho"));
        snprintf(val, sizeof val, "%s", cfg->autoplay ? TR("ON", "LIGADO") : TR("OFF", "DESLIGADO"));
        val_bg = cfg->autoplay ? UI_BRAND : UI_FIELD;
        val_fg = cfg->autoplay ? 0xFFFFFF : UI_TEXT_2;
        break;
      case ITEM_COUNTDOWN:
        label = TR("Countdown duration", "Tempo da contagem");
        snprintf(sub, sizeof sub, "%s", TR("Seconds before each song starts", "Segundos antes de cada música começar"));
        snprintf(val, sizeof val, "%d s", cfg->countdown_sec);
        break;
      case ITEM_LIMIT:
        label = TR("Song limit per singer", "Limite de músicas por cantor");
        snprintf(sub, sizeof sub, "%s", TR("Max queued songs per guest phone", "Máximo na fila por convidado"));
        snprintf(val, sizeof val, "%d", cfg->songs_per_singer);
        break;
      case ITEM_TICKER:
        label = TR("Scrolling notice bar", "Barra rolante de avisos");
        snprintf(sub, sizeof sub, "%s",
                 TR("Next singers + up to 3 notices (edit texts & colors in /admin)",
                    "Próximos cantores + até 3 avisos (edite textos e cores no /admin)"));
        snprintf(val, sizeof val, "%s", cfg->ticker_enabled ? TR("ON", "LIGADA") : TR("OFF", "DESLIGADA"));
        val_bg = cfg->ticker_enabled ? UI_BRAND : UI_FIELD;
        val_fg = cfg->ticker_enabled ? 0xFFFFFF : UI_TEXT_2;
        break;
      case ITEM_TICKER_COUNT:
        label = TR("Singers in notice bar", "Cantores na barra de avisos");
        snprintf(sub, sizeof sub, "%s", TR("How many upcoming names to display", "Quantos nomes mostrar na barra"));
        snprintf(val, sizeof val, "%d", cfg->ticker_count);
        break;
      case ITEM_TICKER_SIZE: {
        static const char *const sz_en[4] = {"Small", "Medium", "Large", "Extra large"};
        static const char *const sz_pt[4] = {"Pequeno", "Médio", "Grande", "Extra grande"};
        int s = cfg->ticker_size >= 0 && cfg->ticker_size <= 3 ? cfg->ticker_size : 1;
        label = TR("Notice bar size", "Tamanho da barra de avisos");
        snprintf(sub, sizeof sub, "%s", TR("Font and height during playback", "Tamanho do texto e altura durante a música"));
        snprintf(val, sizeof val, "%s", g_lang == LANG_PT ? sz_pt[s] : sz_en[s]);
        break;
      }
      case ITEM_TICKER_SPEED:
        label = TR("Notice bar speed", "Velocidade da barra de avisos");
        snprintf(sub, sizeof sub, "%s", TR("Scrolling speed (1 slow to 10 fast)", "Velocidade do letreiro (1 lento a 10 rápido)"));
        snprintf(val, sizeof val, "%d / 10", cfg->ticker_speed);
        break;
      case ITEM_TICKER_BG: {
        static const struct { const char *hex; const char *en; const char *pt; } bgs[] = {
          {"#000000", "Black", "Preto"},
          {"#181826", "Dark Purple", "Roxo escuro"},
          {"#0F172A", "Navy", "Azul marinho"},
          {"#3B0764", "Wine", "Vinho"},
          {"#1F2937", "Charcoal", "Cinza escuro"},
          {"#FFFFFF", "White", "Branco"},
        };
        label = TR("Notice bar background", "Cor de fundo da barra");
        snprintf(sub, sizeof sub, "%s", TR("Presets here, any hex color in /admin", "Cores prontas aqui, qualquer cor no /admin"));
        const char *name = cfg->ticker_bg;
        for (size_t k = 0; k < sizeof bgs / sizeof bgs[0]; k++) {
          if (strcmp(cfg->ticker_bg, bgs[k].hex) == 0) {
            name = g_lang == LANG_PT ? bgs[k].pt : bgs[k].en;
            break;
          }
        }
        snprintf(val, sizeof val, "%s", name);
        uint32_t rgb = config_parse_hex_color(cfg->ticker_bg, 0x000000);
        int lum = (int)((rgb >> 16) & 0xFF) * 299 + (int)((rgb >> 8) & 0xFF) * 587 + (int)(rgb & 0xFF) * 114;
        val_bg = rgb;
        val_fg = lum > 150000 ? 0x111111 : 0xFFFFFF;
        break;
      }
      case ITEM_UPCOMING:
        label = TR("\"Get ready!\" notice (last 25s)", "Aviso \"Prepare-se!\" (25s finais)");
        snprintf(sub, sizeof sub, "%s", TR("Warns next singer near the end of each song", "Avisa o próximo cantor no fim da música"));
        snprintf(val, sizeof val, "%s", cfg->upcoming_notice ? TR("ON", "LIGADO") : TR("OFF", "DESLIGADO"));
        val_bg = cfg->upcoming_notice ? UI_BRAND : UI_FIELD;
        val_fg = cfg->upcoming_notice ? 0xFFFFFF : UI_TEXT_2;
        break;
      case ITEM_QR_PLAYING:
        label = TR("QR code during playback", "QR code durante a música");
        snprintf(sub, sizeof sub, "%s", TR("Corner QR so guests can request songs anytime", "QR no canto para pedir músicas durante a faixa"));
        snprintf(val, sizeof val, "%s", cfg->show_qr_playing ? TR("ON", "LIGADO") : TR("OFF", "DESLIGADO"));
        val_bg = cfg->show_qr_playing ? UI_BRAND : UI_FIELD;
        val_fg = cfg->show_qr_playing ? 0xFFFFFF : UI_TEXT_2;
        break;
      case ITEM_AV_OFFSET:
        label = TR("Bluetooth audio sync", "Sincronia áudio Bluetooth");
        snprintf(sub, sizeof sub, "%s", TR("+ delays lyrics/video to match Bluetooth speaker", "+ atrasa letra/vídeo para acompanhar caixa Bluetooth"));
        snprintf(val, sizeof val, "%+d ms", cfg->av_offset_ms);
        break;
      case ITEM_APPLAUSE:
        label = TR("Automatic applause", "Aplausos automáticos");
        snprintf(sub, sizeof sub, "%s", TR("Plays applause at the end of each song", "Toca aplausos no final de cada música"));
        snprintf(val, sizeof val, "%s", cfg->applause_enabled ? TR("ON", "LIGADO") : TR("OFF", "DESLIGADO"));
        val_bg = cfg->applause_enabled ? UI_BRAND : UI_FIELD;
        val_fg = cfg->applause_enabled ? 0xFFFFFF : UI_TEXT_2;
        break;
      case ITEM_AMBIENT:
        label = TR("Ambient music between songs", "Música ambiente nos intervalos");
        snprintf(sub, sizeof sub, "%s", TR("Plays background music while idle or counting down", "Toca música de fundo enquanto ocioso ou na contagem"));
        snprintf(val, sizeof val, "%s", cfg->ambient_enabled ? TR("ON", "LIGADA") : TR("OFF", "DESLIGADA"));
        val_bg = cfg->ambient_enabled ? UI_BRAND : UI_FIELD;
        val_fg = cfg->ambient_enabled ? 0xFFFFFF : UI_TEXT_2;
        break;
      case ITEM_AMBIENT_VOL:
        label = TR("Ambient music volume", "Volume da música ambiente");
        snprintf(sub, sizeof sub, "%s", TR("Independent level (mutes when main volume is 0%)", "Volume próprio (muta se o volume principal for 0%)"));
        snprintf(val, sizeof val, "%d%%", cfg->ambient_volume);
        break;
      case ITEM_AMBIENT_SRC:
        label = TR("Ambient music source", "Origem da música ambiente");
        if (cfg->ambient_use_folder && cfg->ambient_folder[0]) {
          format_folder(cfg->ambient_folder, sub, sizeof sub);
          snprintf(val, sizeof val, "%s", TR("USB folder", "Pasta USB"));
        } else {
          snprintf(sub, sizeof sub, "%s", TR("5 built-in tracks (press X to pick a USB folder)", "5 faixas embutidas (aperte X para escolher pasta USB)"));
          snprintf(val, sizeof val, "%s", TR("Built-in", "Embutidas"));
        }
        break;
      case ITEM_YOUTUBE:
        label = TR("YouTube search", "Busca no YouTube");
        snprintf(sub, sizeof sub, "%s",
                 TR("Stream ad-free YouTube karaoke with key change & Bluetooth sync",
                    "Busca karaokês do YouTube sem anúncios, com ajuste de tom e Bluetooth"));
        if (cfg->youtube_mode == 0) {
          snprintf(val, sizeof val, "%s", TR("OFF", "DESLIGADO"));
          val_bg = UI_FIELD; val_fg = UI_TEXT_2;
        } else if (cfg->youtube_mode == 1) {
          snprintf(val, sizeof val, "%s", TR("Admin & TV", "Só Admin e TV"));
          val_bg = UI_PANEL_HI; val_fg = UI_WARN;
        } else {
          snprintf(val, sizeof val, "%s", TR("Everyone", "Todos"));
          val_bg = UI_BRAND; val_fg = 0xFFFFFF;
        }
        break;
      case ITEM_WIFI_QR:
        label = TR("Wi-Fi QR on home screen", "QR do Wi-Fi na tela inicial");
        if (cfg->wifi_ssid[0])
          snprintf(sub, sizeof sub, TR("Network: %s (edit in /admin)", "Rede: %s (editar no /admin)"), cfg->wifi_ssid);
        else
          snprintf(sub, sizeof sub, "%s", TR("Set SSID & password in /admin on your phone", "Configure SSID/senha pelo /admin no celular"));
        snprintf(val, sizeof val, "%s", cfg->wifi_qr_enabled ? TR("ON", "LIGADO") : TR("OFF", "DESLIGADO"));
        val_bg = cfg->wifi_qr_enabled ? UI_BRAND : UI_FIELD;
        val_fg = cfg->wifi_qr_enabled ? 0xFFFFFF : UI_TEXT_2;
        break;
      case ITEM_ADMIN_PIN:
        label = TR("Admin panel PIN", "PIN do painel Admin");
        snprintf(sub, sizeof sub, "%s", admin_url && admin_url[0] ? admin_url : "/admin");
        snprintf(val, sizeof val, "PIN %s", cfg->admin_pin);
        val_fg = UI_WARN;
        break;
      case ITEM_LANG:
        label = TR("Language", "Idioma");
        snprintf(sub, sizeof sub, "%s", TR("App interface language", "Idioma da interface"));
        snprintf(val, sizeof val, "%s", cfg->lang == LANG_PT ? "Português (BR)" : "English");
        break;
      default:
        break;
    }

    int badge_w = ui_badge(ui, UI_W - 108, y + 22, val, val_bg, val_fg, 1);
    int max_w = UI_W - 260 - badge_w;
    ui_text(ui, sel ? FONT_BODY_B : FONT_BODY, label, 108, y + 8, UI_TEXT, ALIGN_LEFT, max_w);
    if (sub[0]) ui_text(ui, FONT_TINY, sub, 108, y + 48, UI_TEXT_2, ALIGN_LEFT, max_w);
  }

  /* Barra de rolagem */
  int track_h = SET_ROWS * SET_ROW_H - 8;
  int thumb_h = track_h * SET_ROWS / ITEM_COUNT;
  if (thumb_h < 40) thumb_h = 40;
  int thumb_y = SET_LIST_Y + (track_h - thumb_h) * v->scroll / (ITEM_COUNT - SET_ROWS);
  ui_box(ui, UI_W - 44, SET_LIST_Y, 8, track_h, 4, UI_BORDER, 255);
  ui_box(ui, UI_W - 44, thumb_y, 8, thumb_h, 4, UI_BRAND, 255);

  static const ui_button_t bt[] = {BTN_DPAD, BTN_CROSS, BTN_CIRCLE};
  const char *const l[] = {TR("Change", "Alterar"), TR("Select", "Escolher"), TR("Back", "Voltar")};
  ui_footer(ui, bt, l, 3);
}

sv_result_t settings_view_act(config_t *cfg, settings_view_t *v, sv_action_t act) {
  static const int countdowns[] = {5, 10, 15, 20, 30};
  static const int limits[] = {1, 2, 3, 5};
  static const int tcounts[] = {1, 2, 3, 4, 5};
  static const char *const bg_presets[] = {"#000000", "#181826", "#0F172A", "#3B0764", "#1F2937", "#FFFFFF"};

  if (act == SV_CIRCLE) return SV_RES_CLOSE;
  if (act == SV_UP) {
    v->sel = (v->sel + ITEM_COUNT - 1) % ITEM_COUNT;
    return SV_RES_NONE;
  }
  if (act == SV_DOWN) {
    v->sel = (v->sel + 1) % ITEM_COUNT;
    return SV_RES_NONE;
  }
  int dir = (act == SV_LEFT) ? -1 : (act == SV_RIGHT || act == SV_CROSS) ? 1 : 0;
  if (!dir) return SV_RES_NONE;

  switch ((setting_item_t)v->sel) {
    case ITEM_SCAN_ROOT:
      return act == SV_CROSS ? SV_RES_PICK_SCAN_ROOT : SV_RES_NONE;
    case ITEM_RESCAN:
      return act == SV_CROSS ? SV_RES_RESCAN : SV_RES_NONE;
    case ITEM_AUTOPLAY:
      cfg->autoplay = !cfg->autoplay;
      return SV_RES_SAVED;
    case ITEM_COUNTDOWN:
      cfg->countdown_sec = step_in_set(cfg->countdown_sec, countdowns, 5, dir);
      return SV_RES_SAVED;
    case ITEM_LIMIT:
      cfg->songs_per_singer = step_in_set(cfg->songs_per_singer, limits, 4, dir);
      return SV_RES_SAVED;
    case ITEM_TICKER:
      cfg->ticker_enabled = !cfg->ticker_enabled;
      return SV_RES_SAVED;
    case ITEM_TICKER_COUNT:
      cfg->ticker_count = step_in_set(cfg->ticker_count, tcounts, 5, dir);
      return SV_RES_SAVED;
    case ITEM_TICKER_SIZE:
      cfg->ticker_size = (cfg->ticker_size + dir + 4) % 4;
      return SV_RES_SAVED;
    case ITEM_TICKER_SPEED: {
      int next = cfg->ticker_speed + dir;
      if (next > 10) next = (act == SV_CROSS) ? 1 : 10;
      if (next < 1) next = 1;
      cfg->ticker_speed = next;
      return SV_RES_SAVED;
    }
    case ITEM_TICKER_BG: {
      int n = (int)(sizeof bg_presets / sizeof bg_presets[0]);
      int idx = -1;
      for (int k = 0; k < n; k++)
        if (strcmp(cfg->ticker_bg, bg_presets[k]) == 0) { idx = k; break; }
      idx = idx < 0 ? (dir > 0 ? 0 : n - 1) : (idx + dir + n) % n;
      snprintf(cfg->ticker_bg, sizeof cfg->ticker_bg, "%s", bg_presets[idx]);
      return SV_RES_SAVED;
    }
    case ITEM_UPCOMING:
      cfg->upcoming_notice = !cfg->upcoming_notice;
      return SV_RES_SAVED;
    case ITEM_QR_PLAYING:
      cfg->show_qr_playing = !cfg->show_qr_playing;
      return SV_RES_SAVED;
    case ITEM_AV_OFFSET: {
      int next = cfg->av_offset_ms + dir * 25;
      if (next > 600) next = (act == SV_CROSS) ? -200 : 600;
      if (next < -200) next = -200;
      cfg->av_offset_ms = next;
      return SV_RES_SAVED;
    }
    case ITEM_APPLAUSE:
      cfg->applause_enabled = !cfg->applause_enabled;
      return SV_RES_SAVED;
    case ITEM_AMBIENT:
      cfg->ambient_enabled = !cfg->ambient_enabled;
      return SV_RES_SAVED;
    case ITEM_AMBIENT_VOL: {
      int next = cfg->ambient_volume + dir * 5;
      if (next > 100) next = (act == SV_CROSS) ? 10 : 100;
      if (next < 10) next = 10;
      cfg->ambient_volume = next;
      return SV_RES_SAVED;
    }
    case ITEM_AMBIENT_SRC:
      if (act == SV_CROSS) return SV_RES_PICK_AMBIENT_FOLDER;
      cfg->ambient_use_folder = !cfg->ambient_use_folder;
      return SV_RES_SAVED;
    case ITEM_YOUTUBE:
      cfg->youtube_mode = (cfg->youtube_mode + dir + 3) % 3;
      return SV_RES_SAVED;
    case ITEM_WIFI_QR:
      cfg->wifi_qr_enabled = !cfg->wifi_qr_enabled;
      return SV_RES_SAVED;
    case ITEM_ADMIN_PIN:
      return act == SV_CROSS ? SV_RES_EDIT_PIN : SV_RES_NONE;
    case ITEM_LANG:
      cfg->lang = cfg->lang == LANG_PT ? LANG_EN : LANG_PT;
      g_lang = cfg->lang;
      return SV_RES_SAVED;
    default:
      return SV_RES_NONE;
  }
}
