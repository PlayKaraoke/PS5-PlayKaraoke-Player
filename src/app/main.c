/* PlayKaraoke PS5 — app (roda como BigApp nativo ou pelo launcher).
 *
 * Máquina de estados das telas da TV:
 *   OCIOSO      logo, fila e QR(s)        ✕ começar, △ buscar, ▢ pastas, PAD config, ○ sair
 *   BUSCA       teclado PS5 + resultados  ✕ adicionar/tirar, ▢ iniciar, △ nova busca, R1 formato, ○ voltar
 *   PASTAS      pastas do HD              ✕ abrir/adicionar/tirar, ▢ iniciar, ○ voltar
 *   CONFIG      configurações do app      ↑/↓/←/→/✕ alterar, ○ voltar
 *   SELETOR     escolher pasta raiz USB   ✕ abrir, ▢ usar esta pasta, △ todos os HDs, ○ voltar
 *   CONTAGEM    próximo cantor e contagem ✕ começar já, ○ pular a vez, △ buscar
 *   TOCANDO     karaokê em tela cheia     (ver playback.h)
 *   FILA        rotação e músicas         △ remover, ○ fechar
 * OPTIONS abre a FILA em qualquer tela, inclusive com música tocando. */

#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include <SDL.h>
#include <SDL2_gfxPrimitives.h>
#include <SDL_image.h>

#include "assets.h"
#include "browser.h"
#include "config.h"
#include "i18n.h"
#include "jbuf.h"
#include "library.h"
#include "mixer.h"
#include "net_http.h"
#include "osd.h"
#include "playback.h"
#include "queue.h"
#include "queue_view.h"
#include "server.h"
#include "settings_view.h"
#include "ticker.h"
#include "ui.h"
#include "youtube.h"
#include "../../vendor/qrcodegen/qrcodegen.h"

#define DATA_DIR "/data/playkaraoke"
#define LOG_DIR DATA_DIR "/logs"
#define CACHE_DIR DATA_DIR "/cache"
#define YT_CACHE_DIR CACHE_DIR "/yt"
#define SONGS_DIR DATA_DIR "/songs"
#define INDEX_FILE DATA_DIR "/index.txt"
#define VOLUME_DEFAULT 50
#define TOAST_MS 3000
#define SERVER_PORT 8000
#define STATE_MAX (1024 * 1024)
#define SCREENSHOT_FILE CACHE_DIR "/screen.png"

#define NAV_DELAY_MS 350
#define NAV_REPEAT_MS 80
#define STICK_ON 16000
#define STICK_OFF 12000

#define LIST_Y 200
#define ROW_H 62
#define ROWS ((UI_H - LIST_Y - 150) / ROW_H)
#define SEARCH_LIST_Y 290
#define SEARCH_ROWS ((UI_H - SEARCH_LIST_Y - 150) / ROW_H)

typedef enum {
  ST_IDLE,
  ST_SEARCH,
  ST_BROWSER,
  ST_SETTINGS,
  ST_PICK_DIR,
  ST_COUNTDOWN,
  ST_PLAYING,
  ST_QUEUE,
  ST_CONFIRM_EXIT,
  ST_EXIT
} state_t;

typedef enum {
  ACT_NONE, ACT_UP, ACT_DOWN, ACT_LEFT, ACT_RIGHT,
  ACT_CROSS, ACT_CIRCLE, ACT_TRIANGLE, ACT_SQUARE, ACT_OPTIONS, ACT_TOUCH, ACT_L1, ACT_R1, ACT_QUIT,
  ACT_TEXT_ENTER,
} action_t;

typedef struct app {
  SDL_Window *win;
  ui_t ui;
  osd_t osd;
  mixer_t *mixer;
  config_t cfg;
  int pick_for_ambient;
  queue_t queue;
  queue_view_t queue_view;
  settings_view_t settings_view;
  browser_t browser;
  library_t library;
  state_t state;
  state_t back_state;
  state_t queue_back;
  int volume;
  int playing_id;
  int playing_semitones;
  int playing_paused;
  int ending_soon;
  int downloading_id;
  int downloading_pct;
  int download_abort; /* 1=cancel/finish, 2=skip */
  int show_on;
  yt_prefetch_t yt_pre;

  /* celulares e admin */
  server_t *server;
  Uint32 wake_event;
  char ip[32];
  char url[64];
  char admin_url[80];
  uint8_t qr[qrcodegen_BUFFER_LEN_MAX];
  int qr_ok;
  uint8_t wifi_qr[qrcodegen_BUFFER_LEN_MAX];
  int wifi_qr_ok;
  Uint32 last_ip_check;
  char *state_json;
  char *admin_json;
  char state_key[128];
  char admin_key[2048];

  /* overlays pré-renderizados em cache (zero alocação por quadro de vídeo) */
  SDL_Surface *qr_surf;
  char qr_cache_key[96];
  ticker_t ticker;
  int last_ticker_h;
  SDL_Surface *prepare_surf;
  char prepare_cache_key[128];
  int prepare_visible;
  int overlay_dirty;

  char toast[256];
  Uint32 toast_until;
  Uint32 countdown_end;
  Uint32 countdown_left;

  /* busca */
  char query[256];
  library_filter_t filter;
  int search_yt;
  library_group_t *results;
  int version_open, version_sel, version_scroll;
  char yt_durations[YT_MAX_RESULTS][24];
  SDL_Surface *yt_thumbs[YT_MAX_RESULTS];
  unsigned char *yt_thumb_raw[YT_MAX_RESULTS];
  size_t yt_thumb_len[YT_MAX_RESULTS];
  int yt_thumbs_dirty;
  int result_count, result_total, result_sel, result_scroll;
  int result_library_count;
  pthread_mutex_t yt_search_lock;
  pthread_t yt_search_thread;
  int yt_search_started, yt_searching, yt_search_done;
  int yt_search_cancel;
  char yt_search_query[256];
  lang_t yt_search_lang;
  yt_result_t yt_results[YT_MAX_RESULTS];
  int yt_result_count;
  char yt_search_err[160];

  /* teclado do PS5 (IME) */
  int ime_active, ime_seen, ime_for_pin;
  char ime_text[256];

  /* ↑/↓ com repetição */
  int dpad_dir, stick_dir;
  Uint32 nav_next;
} app_t;

/* ---------- Entrada ---------- */

static action_t nav_action(int dir) { return dir < 0 ? ACT_UP : ACT_DOWN; }

static action_t nav_start(app_t *a, int dir) {
  a->nav_next = SDL_GetTicks() + NAV_DELAY_MS;
  return nav_action(dir);
}

static int nav_held(const app_t *a) { return a->dpad_dir ? a->dpad_dir : a->stick_dir; }

static action_t translate_event(app_t *a, const SDL_Event *e) {
  switch (e->type) {
    case SDL_QUIT:
      return ACT_QUIT;
    case SDL_CONTROLLERDEVICEADDED:
      SDL_GameControllerOpen(e->cdevice.which);
      break;
    case SDL_TEXTINPUT:
      if (a->ime_active)
        strncat(a->ime_text, e->text.text, sizeof a->ime_text - strlen(a->ime_text) - 1);
      break;
    case SDL_KEYDOWN:
      if (a->ime_active && (e->key.keysym.sym == SDLK_RETURN || e->key.keysym.sym == SDLK_KP_ENTER))
        return ACT_TEXT_ENTER;
      break;
    case SDL_CONTROLLERBUTTONDOWN:
      if (a->ime_active) break;
      switch (e->cbutton.button) {
        case SDL_CONTROLLER_BUTTON_A: return ACT_CROSS;
        case SDL_CONTROLLER_BUTTON_B: return ACT_CIRCLE;
        case SDL_CONTROLLER_BUTTON_Y: return ACT_TRIANGLE;
        case SDL_CONTROLLER_BUTTON_X: return ACT_SQUARE;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return ACT_L1;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return ACT_R1;
        /* No SDL do PS5, Options chega como BACK e touchpad como START. */
        case SDL_CONTROLLER_BUTTON_BACK: return ACT_OPTIONS;
        case SDL_CONTROLLER_BUTTON_START:
        case SDL_CONTROLLER_BUTTON_TOUCHPAD: return ACT_TOUCH;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return ACT_LEFT;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return ACT_RIGHT;
        case SDL_CONTROLLER_BUTTON_DPAD_UP: a->dpad_dir = -1; return nav_start(a, -1);
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: a->dpad_dir = 1; return nav_start(a, 1);
      }
      break;
    case SDL_CONTROLLERBUTTONUP:
      if (e->cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_UP ||
          e->cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_DOWN)
        a->dpad_dir = 0;
      break;
    case SDL_CONTROLLERAXISMOTION:
      if (e->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
        int v = e->caxis.value;
        int dir = v < -STICK_ON ? -1 : v > STICK_ON ? 1 : (v > -STICK_OFF && v < STICK_OFF) ? 0 : a->stick_dir;
        if (dir != a->stick_dir) {
          a->stick_dir = dir;
          if (dir) return nav_start(a, dir);
        }
      }
      break;
  }
  return ACT_NONE;
}

static action_t poll_action(app_t *a, int timeout_ms) {
  Uint32 now = SDL_GetTicks();
  if (nav_held(a)) {
    Sint32 left = (Sint32)(a->nav_next - now);
    if (left <= 0) {
      a->nav_next = now + NAV_REPEAT_MS;
      return nav_action(nav_held(a));
    }
    if (left < timeout_ms) timeout_ms = left;
  }

  SDL_Event e;
  if (!SDL_WaitEventTimeout(&e, timeout_ms)) return ACT_NONE;
  do {
    action_t act = translate_event(a, &e);
    if (act != ACT_NONE) return act;
  } while (SDL_PollEvent(&e));
  return ACT_NONE;
}

static void reset_nav(app_t *a) {
  a->dpad_dir = a->stick_dir = 0;
}

/* ---------- Utilidades ---------- */

static void show_toast(app_t *a, const char *text) {
  snprintf(a->toast, sizeof a->toast, "%s", text);
  a->toast_until = SDL_GetTicks() + TOAST_MS;
}

static int toast_visible(const app_t *a) {
  return a->toast[0] && (Sint32)(a->toast_until - SDL_GetTicks()) > 0;
}

static void apply_mixer_config(app_t *a) {
  if (!a->mixer) return;
  mixer_ambient_configure(a->mixer, a->cfg.ambient_enabled, a->cfg.ambient_volume,
                          a->cfg.ambient_use_folder, a->cfg.ambient_folder);
}

static void save_config(app_t *a) {
  config_clamp(&a->cfg);
  g_lang = a->cfg.lang;
  config_save_file(&a->cfg, CONFIG_FILE);
  if (a->server) {
    server_set_admin_pin(a->server, a->cfg.admin_pin);
    server_set_youtube_mode(a->server, a->cfg.youtube_mode);
  }
  if (a->cfg.youtube_mode == 0 && a->search_yt) {
    a->search_yt = 0;
    a->result_count = a->result_total = 0;
    a->result_sel = a->result_scroll = 0;
  }
  apply_mixer_config(a);
  a->state_key[0] = '\0';
  a->admin_key[0] = '\0';
}

static void prefetch_next_yt(app_t *a);

static void on_lang_saved(void *ctx) {
  app_t *a = ctx;
  a->cfg.lang = g_lang;
  save_config(a);
}

static int in_queue(const app_t *a, const char *path) {
  return queue_find(&a->queue, QUEUE_HOST_NAME, path) >= 0;
}

static void song_display_for_path(const char *path, char *out, size_t size) {
  const char *slash = strrchr(path, '/');
  songinfo_t info;
  songinfo_parse(slash ? slash + 1 : path, &info);
  songinfo_display(&info, out, size);
}

static void toggle_in_queue(app_t *a, const char *path, const songinfo_t *info) {
  char line[512], msg[600];
  if (info) songinfo_display(info, line, sizeof line);
  else song_display_for_path(path, line, sizeof line);
  if (in_queue(a, path)) {
    queue_remove_path(&a->queue, QUEUE_HOST_NAME, path);
    snprintf(msg, sizeof msg, TR("Removed from queue: %s", "Tirada da fila: %s"), line);
    show_toast(a, msg);
    return;
  }
  queue_result_t r = queue_add_full(&a->queue, QUEUE_HOST_NAME, "", path, info);
  if (r == QUEUE_OK) {
    snprintf(msg, sizeof msg, TR("In queue: %s", "Na fila: %s"), line);
    prefetch_next_yt(a);
  } else if (r == QUEUE_ERR_DUPLICATE) snprintf(msg, sizeof msg, TR("Already in queue: %s", "Já está na fila: %s"), line);
  else snprintf(msg, sizeof msg, "%s", r == QUEUE_ERR_SINGER_FULL ? TR("The PS5 queue is full.", "A fila do PS5 está cheia.") : TR("Couldn't add to the queue.", "Não consegui adicionar à fila."));
  show_toast(a, msg);
}

static void song_line(const qsong_t *song, char *out, size_t size) {
  songinfo_display(&song->info, out, size);
}

static void close_keyboard(app_t *a);

static void start_countdown(app_t *a) {
  if (a->ime_active) close_keyboard(a);
  a->state = ST_COUNTDOWN;
  a->countdown_end = SDL_GetTicks() + (Uint32)a->cfg.countdown_sec * 1000u;
  a->show_on = 1;
  prefetch_next_yt(a);
}

static void start_show(app_t *a) {
  if (queue_current(&a->queue, NULL)) start_countdown(a);
  else show_toast(a, TR("The queue is empty: add songs first.", "A fila está vazia: adicione músicas primeiro."));
}

static void after_turn(app_t *a) {
  if (queue_current(&a->queue, NULL) && a->cfg.autoplay) start_countdown(a);
  else {
    a->state = ST_IDLE;
    prefetch_next_yt(a);
  }
}

/* ---------- Fila (OPTIONS) ---------- */

static void open_queue(app_t *a) {
  if (a->state == ST_QUEUE) return;
  a->queue_back = a->state;
  if (a->state == ST_COUNTDOWN) a->countdown_left = (Uint32)(a->countdown_end - SDL_GetTicks());
  queue_view_open(&a->queue_view);
  a->state = ST_QUEUE;
}

static void close_queue(app_t *a) {
  a->state = a->queue_back;
  if (a->state == ST_COUNTDOWN) {
    if (!queue_current(&a->queue, NULL)) a->state = ST_IDLE;
    else a->countdown_end = SDL_GetTicks() + a->countdown_left;
  }
}

static qv_action_t to_queue_action(action_t act) {
  switch (act) {
    case ACT_UP: return QV_UP;
    case ACT_DOWN: return QV_DOWN;
    case ACT_LEFT: return QV_LEFT;
    case ACT_RIGHT: return QV_RIGHT;
    case ACT_CROSS: return QV_GRAB;
    case ACT_TRIANGLE: return QV_REMOVE;
    case ACT_CIRCLE:
    case ACT_OPTIONS: return QV_CLOSE;
    default: return QV_NONE;
  }
}

static sv_action_t to_settings_action(action_t act) {
  switch (act) {
    case ACT_UP: return SV_UP;
    case ACT_DOWN: return SV_DOWN;
    case ACT_LEFT: return SV_LEFT;
    case ACT_RIGHT: return SV_RIGHT;
    case ACT_CROSS: return SV_CROSS;
    case ACT_CIRCLE:
    case ACT_TOUCH: return SV_CIRCLE;
    default: return SV_NONE;
  }
}

static void overlay_open(void *ctx) {
  app_t *a = ctx;
  reset_nav(a);
  queue_view_open(&a->queue_view);
}

static void overlay_draw(void *ctx) {
  app_t *a = ctx;
  queue_view_draw(&a->ui, &a->queue, &a->queue_view, a->playing_id);
}

static int overlay_event(void *ctx, const SDL_Event *e) {
  app_t *a = ctx;
  action_t act = translate_event(a, e);
  return queue_view_act(&a->queue, &a->queue_view, to_queue_action(act), a->playing_id);
}

static int overlay_animating(void *ctx) {
  return queue_view_has_toast(&((app_t *)ctx)->queue_view);
}

/* ---------- Rede offline e QR codes ---------- */

static int is_private_ipv4(uint32_t ip_be) {
  uint32_t ip = ntohl(ip_be);
  return (ip >> 24) == 10 || (ip & 0xFFF00000u) == 0xAC100000u || (ip & 0xFFFF0000u) == 0xC0A80000u;
}

static int probe_udp_ip(const char *target, char *out, size_t size) {
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return 0;
  struct sockaddr_in to = {0}, me = {0};
  to.sin_family = AF_INET;
  to.sin_port = htons(80);
  inet_pton(AF_INET, target, &to.sin_addr);
  socklen_t len = sizeof me;
  int ok = 0;
  if (connect(fd, (struct sockaddr *)&to, sizeof to) == 0 && getsockname(fd, (struct sockaddr *)&me, &len) == 0) {
    uint32_t ip = ntohl(me.sin_addr.s_addr);
    if (ip != 0 && (ip >> 24) != 127 && (ip & 0xFFFF0000u) != 0xA9FE0000u) {
      inet_ntop(AF_INET, &me.sin_addr, out, (socklen_t)size);
      ok = 1;
    }
  }
  close(fd);
  return ok;
}

/* Descobre o IP local do PS5 mesmo em roteador offline sem internet. */
static void local_ip(char *out, size_t size) {
  snprintf(out, size, "0.0.0.0");

  struct ifaddrs *ifa = NULL;
  if (getifaddrs(&ifa) == 0 && ifa) {
    char fallback[32] = "";
    for (struct ifaddrs *p = ifa; p; p = p->ifa_next) {
      if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
      if (!(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK)) continue;
      struct sockaddr_in *sa = (struct sockaddr_in *)p->ifa_addr;
      uint32_t ip = ntohl(sa->sin_addr.s_addr);
      if (ip == 0 || (ip >> 24) == 127 || (ip & 0xFFFF0000u) == 0xA9FE0000u) continue;
      char cand[32];
      if (!inet_ntop(AF_INET, &sa->sin_addr, cand, sizeof cand)) continue;
      if (is_private_ipv4(sa->sin_addr.s_addr)) {
        snprintf(out, size, "%s", cand);
        freeifaddrs(ifa);
        return;
      }
      if (!fallback[0]) snprintf(fallback, sizeof fallback, "%s", cand);
    }
    freeifaddrs(ifa);
    if (fallback[0]) {
      snprintf(out, size, "%s", fallback);
      return;
    }
  }

  if (probe_udp_ip("192.168.1.1", out, size)) return;
  if (probe_udp_ip("10.0.0.1", out, size)) return;
  (void)probe_udp_ip("1.1.1.1", out, size);
}

static void refresh_wifi_qr(app_t *a) {
  a->wifi_qr_ok = 0;
  if (!a->cfg.wifi_qr_enabled || !a->cfg.wifi_ssid[0]) return;
  char payload[256];
  config_wifi_qr_payload(a->cfg.wifi_ssid, a->cfg.wifi_pass, payload, sizeof payload);
  uint8_t tmp[qrcodegen_BUFFER_LEN_MAX];
  a->wifi_qr_ok = qrcodegen_encodeText(payload, tmp, a->wifi_qr, qrcodegen_Ecc_MEDIUM,
                                       qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                       qrcodegen_Mask_AUTO, true);
}

static int refresh_network(app_t *a) {
  char ip[32];
  local_ip(ip, sizeof ip);
  if (strcmp(ip, a->ip) == 0 && a->url[0]) return 0;
  snprintf(a->ip, sizeof a->ip, "%s", ip);
  snprintf(a->url, sizeof a->url, "http://%s:%d", ip, SERVER_PORT);
  snprintf(a->admin_url, sizeof a->admin_url, "http://%s:%d/admin", ip, SERVER_PORT);
  uint8_t qr_temp[qrcodegen_BUFFER_LEN_MAX];
  a->qr_ok = qrcodegen_encodeText(a->url, qr_temp, a->qr, qrcodegen_Ecc_MEDIUM,
                                  qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                  qrcodegen_Mask_AUTO, true);
  a->qr_cache_key[0] = '\0';
  a->state_key[0] = '\0';
  a->admin_key[0] = '\0';
  return 1;
}

/* ---------- Biblioteca e busca ---------- */

static int start_library_scan(app_t *a) {
  const char *paths[16];
  int n = 0;
  char resolved[512] = "";
  if (a->cfg.scan_root[0]) {
    if (config_resolve_usb_path(a->cfg.scan_root, "/mnt/usb", resolved, sizeof resolved)) {
      paths[n++] = resolved;
    } else {
      show_toast(a, TR("Saved music folder not found: scanning all drives.",
                       "Pasta salva não encontrada: buscando em todos os HDs."));
    }
  }
  browser_t roots;
  browser_init(&roots);
  if (n == 0) {
    browser_open_root(&roots);
    for (int i = 0; i < roots.count && n < 16; i++) paths[n++] = roots.entries[i].path;
  }
  int rc = library_scan_async(&a->library, paths, n, INDEX_FILE);
  if (rc == 0) printf("[app] atualizando a biblioteca (%d pasta(s))\n", n);
  browser_free(&roots);
  return rc;
}

static void wake_main(void *ctx);

static void clear_yt_thumbs(app_t *a) {
  pthread_mutex_lock(&a->yt_search_lock);
  for (int i = 0; i < YT_MAX_RESULTS; i++) {
    free(a->yt_thumb_raw[i]);
    a->yt_thumb_raw[i] = NULL;
    a->yt_thumb_len[i] = 0;
  }
  a->yt_thumbs_dirty = 0;
  pthread_mutex_unlock(&a->yt_search_lock);
  for (int i = 0; i < YT_MAX_RESULTS; i++) {
    if (a->yt_thumbs[i]) {
      SDL_FreeSurface(a->yt_thumbs[i]);
      a->yt_thumbs[i] = NULL;
    }
  }
}

static void *tv_yt_search_worker(void *arg) {
  app_t *a = arg;
  char q[256];
  lang_t lang;
  pthread_mutex_lock(&a->yt_search_lock);
  snprintf(q, sizeof q, "%s", a->yt_search_query);
  lang = a->yt_search_lang;
  pthread_mutex_unlock(&a->yt_search_lock);

  yt_result_t tmp[YT_MAX_RESULTS];
  char err[160] = "";
  int n = yt_search_cancellable(q, lang, tmp, YT_MAX_RESULTS, &a->yt_search_cancel, err, sizeof err);

  pthread_mutex_lock(&a->yt_search_lock);
  a->yt_result_count = n > 0 ? n : 0;
  if (n > 0) memcpy(a->yt_results, tmp, (size_t)n * sizeof tmp[0]);
  snprintf(a->yt_search_err, sizeof a->yt_search_err, "%s", n == -1 ? err : "");
  a->yt_searching = 0;
  a->yt_search_done = 1;
  pthread_mutex_unlock(&a->yt_search_lock);
  wake_main(a);

  /* Baixa as miniaturas em segundo plano para ir preenchendo à esquerda sem travar o texto. */
  for (int i = 0; i < n; i++) {
    if (__atomic_load_n(&a->yt_search_cancel, __ATOMIC_ACQUIRE)) break;
    unsigned char *raw = NULL;
    size_t raw_len = 0;
    if (yt_fetch_thumb(tmp[i].video_id, &raw, &raw_len, &a->yt_search_cancel) == 0 && raw) {
      pthread_mutex_lock(&a->yt_search_lock);
      free(a->yt_thumb_raw[i]);
      a->yt_thumb_raw[i] = raw;
      a->yt_thumb_len[i] = raw_len;
      a->yt_thumbs_dirty = 1;
      pthread_mutex_unlock(&a->yt_search_lock);
      wake_main(a);
    }
  }
  return NULL;
}

static void stop_tv_yt_search(app_t *a) {
  if (a->yt_search_started) {
    __atomic_store_n(&a->yt_search_cancel, 1, __ATOMIC_RELEASE);
    pthread_join(a->yt_search_thread, NULL);
    a->yt_search_started = 0;
  }
}

static SDL_Surface *decode_thumb_96x54(const unsigned char *raw, size_t len) {
  SDL_RWops *rw = SDL_RWFromConstMem(raw, (int)len);
  if (!rw) return NULL;
  SDL_Surface *src = IMG_Load_RW(rw, 1);
  if (!src) return NULL;
  SDL_Surface *dst = SDL_CreateRGBSurfaceWithFormat(0, 96, 54, 32, SDL_PIXELFORMAT_ABGR8888);
  if (dst) {
    SDL_Rect r = {0, 0, 96, 54};
    SDL_BlitScaled(src, NULL, dst, &r);
  }
  SDL_FreeSurface(src);
  return dst;
}

static int collect_tv_yt_search(app_t *a) {
  int changed = 0;
  pthread_mutex_lock(&a->yt_search_lock);
  int done = a->yt_search_done;
  int tdirty = a->yt_thumbs_dirty;
  if (!done && !tdirty) {
    pthread_mutex_unlock(&a->yt_search_lock);
    return 0;
  }
  int n = 0;
  char err[160] = "";
  if (done) {
    a->yt_search_done = 0;
    n = a->yt_result_count;
    snprintf(err, sizeof err, "%s", a->yt_search_err);
    if (a->search_yt) {
      a->result_count = n;
      a->result_total = n;
      a->result_sel = a->result_scroll = 0;
      a->version_open = 0;
      for (int i = 0; i < n; i++) {
        library_group_t *g = &a->results[i];
        snprintf(g->artist, sizeof g->artist, "%s", a->yt_results[i].channel);
        snprintf(g->title, sizeof g->title, "%s", a->yt_results[i].title);
        g->count = 1;
        g->stored = 1;
        snprintf(g->paths[0], sizeof g->paths[0], "%s", a->yt_results[i].path);
        snprintf(a->yt_durations[i], sizeof a->yt_durations[i], "%s", a->yt_results[i].duration);
      }
      changed = 1;
    }
  }
  unsigned char *raws[YT_MAX_RESULTS] = {0};
  size_t rlens[YT_MAX_RESULTS] = {0};
  if (tdirty) {
    a->yt_thumbs_dirty = 0;
    for (int i = 0; i < YT_MAX_RESULTS; i++) {
      raws[i] = a->yt_thumb_raw[i];
      rlens[i] = a->yt_thumb_len[i];
      a->yt_thumb_raw[i] = NULL;
      a->yt_thumb_len[i] = 0;
    }
  }
  pthread_mutex_unlock(&a->yt_search_lock);

  for (int i = 0; i < YT_MAX_RESULTS; i++) {
    if (!raws[i]) continue;
    if (a->search_yt) {
      SDL_Surface *surf = decode_thumb_96x54(raws[i], rlens[i]);
      if (surf) {
        if (a->yt_thumbs[i]) SDL_FreeSurface(a->yt_thumbs[i]);
        a->yt_thumbs[i] = surf;
        changed = 1;
      }
    }
    free(raws[i]);
  }
  if (done && a->search_yt && err[0]) show_toast(a, err);
  return changed;
}

static void start_tv_yt_search(app_t *a) {
  if (!a->query[0]) {
    stop_tv_yt_search(a);
    clear_yt_thumbs(a);
    a->result_count = a->result_total = 0;
    return;
  }
  stop_tv_yt_search(a);
  clear_yt_thumbs(a);
  a->result_count = a->result_total = 0;
  a->result_sel = a->result_scroll = 0;
  a->version_open = 0;
  pthread_mutex_lock(&a->yt_search_lock);
  snprintf(a->yt_search_query, sizeof a->yt_search_query, "%s", a->query);
  a->yt_search_lang = g_lang;
  __atomic_store_n(&a->yt_search_cancel, 0, __ATOMIC_RELEASE);
  a->yt_searching = 1;
  a->yt_search_done = 0;
  a->yt_search_err[0] = '\0';
  pthread_mutex_unlock(&a->yt_search_lock);
  if (pthread_create(&a->yt_search_thread, NULL, tv_yt_search_worker, a) == 0) {
    a->yt_search_started = 1;
  } else {
    pthread_mutex_lock(&a->yt_search_lock);
    a->yt_searching = 0;
    pthread_mutex_unlock(&a->yt_search_lock);
  }
}

static void run_search(app_t *a) {
  a->version_open = 0;
  if (a->search_yt) {
    if (a->cfg.youtube_mode == 0) {
      a->search_yt = 0;
    } else {
      start_tv_yt_search(a);
      return;
    }
  }
  stop_tv_yt_search(a);
  clear_yt_thumbs(a);
  a->result_count = a->result_total = 0;
  a->result_sel = a->result_scroll = 0;
  a->result_library_count = library_count(&a->library);
  if (!a->query[0]) return;
  a->result_count = library_search_grouped(&a->library, a->query, a->filter, a->results,
                                           LIBRARY_MAX_RESULTS, &a->result_total);
  printf("[app] busca \"%s\" (filtro %d): %d grupos de %d\n", a->query, a->filter, a->result_count, a->result_total);
}

static void open_keyboard(app_t *a) {
  a->ime_active = 1;
  a->ime_seen = 0;
  a->ime_text[0] = '\0';
  SDL_StartTextInput();
}

static void close_keyboard(app_t *a) {
  a->ime_active = 0;
  a->ime_for_pin = 0;
  SDL_StopTextInput();
}

static void open_search(app_t *a) {
  if (a->state != ST_SEARCH && a->state != ST_BROWSER) a->back_state = a->state == ST_COUNTDOWN ? ST_IDLE : a->state;
  a->state = ST_SEARCH;
  run_search(a);
}

static void open_browser(app_t *a) {
  if (a->state != ST_SEARCH && a->state != ST_BROWSER) a->back_state = a->state == ST_COUNTDOWN ? ST_IDLE : a->state;
  a->browser.dirs_only = 0;
  if (browser_is_root(&a->browser)) browser_open_root(&a->browser);
  a->state = ST_BROWSER;
}

static void open_settings(app_t *a) {
  settings_view_open(&a->settings_view);
  a->state = ST_SETTINGS;
}

static void open_dir_picker(app_t *a) {
  a->browser.dirs_only = 1;
  browser_open_root(&a->browser);
  a->state = ST_PICK_DIR;
}

/* ---------- Celulares e Admin (servidor) ---------- */

static void wake_main(void *ctx) {
  app_t *a = ctx;
  SDL_Event e;
  SDL_zero(e);
  e.type = a->wake_event;
  SDL_PushEvent(&e);
}

static int is_mode_playing(const app_t *a) { return a->playing_id != 0; }
static int is_mode_downloading(const app_t *a) { return a->downloading_id != 0; }
static int is_active_stage(const app_t *a) { return a->playing_id != 0 || a->downloading_id != 0; }
static int active_song_id(const app_t *a) { return a->playing_id ? a->playing_id : a->downloading_id; }

static int is_mode_countdown(const app_t *a) {
  return a->state == ST_COUNTDOWN || (a->state == ST_QUEUE && a->queue_back == ST_COUNTDOWN);
}

static int countdown_secs(const app_t *a) {
  Sint32 left = is_mode_countdown(a) ? (Sint32)(a->state == ST_QUEUE ? (Sint32)a->countdown_left
                                                                       : (Sint32)(a->countdown_end - SDL_GetTicks()))
                                     : 0;
  return left <= 0 ? 0 : (left + 999) / 1000;
}

static void append_song_j(jbuf_t *j, const qsong_t *song, int semitones) {
  jbuf_printf(j, "{\"id\":%d,\"semitones\":%d,\"format\":\"%s\",\"artist\":",
              song->id, semitones, songinfo_format_label(song->path));
  jbuf_str(j, song->info.artist);
  jbuf_raw(j, ",\"title\":");
  jbuf_str(j, song->info.title);
  jbuf_raw(j, ",\"code\":");
  jbuf_str(j, song->info.code);
  jbuf_raw(j, "}");
}

static int playing_singer_index(const app_t *a) {
  int aid = active_song_id(a);
  if (!aid) return -1;
  int sidx = -1;
  if (queue_find_song((queue_t *)&a->queue, aid, &sidx, NULL)) return sidx;
  return -1;
}

static void prefetch_next_yt(app_t *a) {
  char id[12];
  if (is_mode_playing(a)) {
    singer_t *ns[1];
    qsong_t *nq[1];
    int p = playing_singer_index(a);
    if (p >= 0 && queue_upcoming_from(&a->queue, p, ns, nq, 1) > 0 && yt_extract_id(nq[0]->path, id))
      yt_prefetch_request(&a->yt_pre, id, g_lang);
  } else if (!is_mode_downloading(a)) {
    qsong_t *cur = queue_current(&a->queue, NULL);
    if (cur && yt_extract_id(cur->path, id))
      yt_prefetch_request(&a->yt_pre, id, g_lang);
  }
}

/* Escreve o corpo do estado público dentro de um objeto JSON já aberto (`{...`). */
static void build_state_fields(app_t *a, jbuf_t *j) {
  const char *mode = is_mode_downloading(a) ? "downloading"
                   : is_mode_playing(a)     ? "playing"
                   : is_mode_countdown(a)   ? "countdown" : "idle";
  jbuf_printf(j,
              "\"v\":%u,\"lang\":\"%s\",\"mode\":\"%s\",\"countdown\":%d,\"countdown_total\":%d,"
              "\"download_pct\":%d,\"yt_guest\":%s,"
              "\"paused\":%s,\"volume\":%d,\"autoplay\":%s,\"ending_soon\":%s,\"max_songs\":%d,\"url\":",
              a->queue.version, i18n_code(), mode, countdown_secs(a), a->cfg.countdown_sec,
              a->downloading_pct, a->cfg.youtube_mode == 2 ? "true" : "false",
              a->playing_paused ? "true" : "false", a->volume, a->cfg.autoplay ? "true" : "false",
              a->ending_soon ? "true" : "false", a->cfg.songs_per_singer);
  jbuf_str(j, a->url);

  singer_t *who = NULL;
  qsong_t *now = NULL;
  int sidx = -1, qidx = -1;
  int aid = active_song_id(a);
  if (aid) {
    now = queue_find_song(&a->queue, aid, &sidx, &qidx);
    if (now && sidx >= 0) who = &a->queue.singers[sidx];
  }
  jbuf_raw(j, ",\"now\":");
  if (now && who) {
    char tag[9];
    server_client_tag(who->client, tag);
    jbuf_printf(j, "{\"singer_id\":%d,\"singer\":", who->id);
    jbuf_str(j, who->name);
    jbuf_printf(j, ",\"c\":\"%s\",\"song\":", who->client[0] ? tag : "");
    append_song_j(j, now, is_mode_playing(a) ? a->playing_semitones : now->semitones);
    jbuf_raw(j, "}");
  } else {
    jbuf_raw(j, "null");
  }

  jbuf_raw(j, ",\"rotation\":[");
  int play_idx = playing_singer_index(a);
  int start = play_idx >= 0 ? play_idx : ((a->queue.current >= 0 && a->queue.current < a->queue.count) ? a->queue.current : 0);
  for (int k = 0; k < a->queue.count; k++) {
    const singer_t *s = &a->queue.singers[(start + k) % a->queue.count];
    char tag[9];
    server_client_tag(s->client, tag);
    jbuf_printf(j, "%s{\"id\":%d,\"name\":", k ? "," : "", s->id);
    jbuf_str(j, s->name);
    jbuf_printf(j, ",\"c\":\"%s\",\"away\":%s,\"songs\":[", s->client[0] ? tag : "", s->away ? "true" : "false");
    for (int i = 0; i < s->count; i++) {
      if (i) jbuf_raw(j, ",");
      int st = (s->songs[i].id == a->playing_id) ? a->playing_semitones : s->songs[i].semitones;
      append_song_j(j, &s->songs[i], st);
    }
    jbuf_raw(j, "]}");
  }
  jbuf_raw(j, "]");
}

static void publish_state(app_t *a) {
  if (!a->server) return;
  char key[160];
  snprintf(key, sizeof key, "%u|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d",
           a->queue.version, is_mode_playing(a), is_mode_downloading(a), a->downloading_pct,
           is_mode_countdown(a), active_song_id(a), a->playing_semitones, a->playing_paused,
           a->volume, a->ending_soon, countdown_secs(a), a->cfg.autoplay, a->cfg.countdown_sec,
           a->cfg.songs_per_singer, a->cfg.youtube_mode, (int)g_lang);
  if (strcmp(key, a->state_key) != 0) {
    snprintf(a->state_key, sizeof a->state_key, "%s", key);
    jbuf_t j;
    jbuf_init(&j, a->state_json, STATE_MAX);
    jbuf_raw(&j, "{");
    build_state_fields(a, &j);
    jbuf_raw(&j, "}");
    server_set_state(a->server, a->state_json);
  }

  char akey[2048];
  snprintf(akey, sizeof akey,
           "%s|%d|%d|%d|%d|%d|%s|%d|%s|%s|%d|%s|%s|%d|%s|%s|%s|%d|%d|%d|%d|%d|%d|%d|%d|%d|%s|%s",
           key, a->library.scanning, library_count(&a->library),
           a->cfg.ticker_enabled, a->cfg.ticker_upcoming, a->cfg.ticker_count, a->cfg.ticker_upcoming_color,
           a->cfg.ticker_text_on[0], a->cfg.ticker_text[0], a->cfg.ticker_text_color[0],
           a->cfg.ticker_text_on[1], a->cfg.ticker_text[1], a->cfg.ticker_text_color[1],
           a->cfg.ticker_text_on[2], a->cfg.ticker_text[2], a->cfg.ticker_text_color[2],
           a->cfg.ticker_bg, a->cfg.ticker_size, a->cfg.ticker_speed,
           a->cfg.upcoming_notice, a->cfg.show_qr_playing, a->cfg.av_offset_ms,
           a->cfg.wifi_qr_enabled, a->cfg.applause_enabled, a->cfg.ambient_enabled, a->cfg.ambient_volume,
           a->cfg.wifi_ssid, a->cfg.wifi_pass);
  if (strcmp(akey, a->admin_key) != 0) {
    snprintf(a->admin_key, sizeof a->admin_key, "%s", akey);
    jbuf_t j;
    jbuf_init(&j, a->admin_json, STATE_MAX);
    jbuf_raw(&j, "{");
    build_state_fields(a, &j);
    jbuf_printf(&j,
                ",\"scanning\":%s,\"library_count\":%d,\"config\":{"
                "\"autoplay\":%s,\"countdown_sec\":%d,\"songs_per_singer\":%d,"
                "\"ticker_enabled\":%s,\"ticker_upcoming\":%s,\"ticker_count\":%d,"
                "\"ticker_upcoming_color\":\"%s\",\"ticker_bg\":\"%s\","
                "\"ticker_size\":\"%s\",\"ticker_speed\":%d",
                a->library.scanning ? "true" : "false", library_count(&a->library),
                a->cfg.autoplay ? "true" : "false", a->cfg.countdown_sec, a->cfg.songs_per_singer,
                a->cfg.ticker_enabled ? "true" : "false", a->cfg.ticker_upcoming ? "true" : "false",
                a->cfg.ticker_count, a->cfg.ticker_upcoming_color, a->cfg.ticker_bg,
                config_ticker_size_name(a->cfg.ticker_size), a->cfg.ticker_speed);
    for (int i = 0; i < 3; i++) {
      jbuf_printf(&j, ",\"ticker_text%d_on\":%s,\"ticker_text%d_color\":\"%s\",\"ticker_text%d\":",
                  i + 1, a->cfg.ticker_text_on[i] ? "true" : "false", i + 1, a->cfg.ticker_text_color[i], i + 1);
      jbuf_str(&j, a->cfg.ticker_text[i]);
    }
    jbuf_printf(&j,
                ",\"upcoming_notice\":%s,\"show_qr_playing\":%s,\"av_offset_ms\":%d,"
                "\"wifi_qr_enabled\":%s,\"wifi_ssid\":",
                a->cfg.upcoming_notice ? "true" : "false",
                a->cfg.show_qr_playing ? "true" : "false", a->cfg.av_offset_ms,
                a->cfg.wifi_qr_enabled ? "true" : "false");
    jbuf_str(&j, a->cfg.wifi_ssid);
    jbuf_raw(&j, ",\"wifi_pass\":");
    jbuf_str(&j, a->cfg.wifi_pass);
    jbuf_printf(&j, ",\"applause_enabled\":%s,\"ambient_enabled\":%s,\"ambient_volume\":%d,\"youtube_mode\":%d}}",
                a->cfg.applause_enabled ? "true" : "false",
                a->cfg.ambient_enabled ? "true" : "false", a->cfg.ambient_volume,
                a->cfg.youtube_mode);
    server_set_admin_state(a->server, a->admin_json);
  }
}

static int path_allowed_for(const app_t *a, const char *path, int is_admin, int *yt_blocked) {
  if (yt_blocked) *yt_blocked = 0;
  if (strncmp(path, "yt://", 5) == 0) {
    if (!yt_is_path(path)) return 0;
    int ok = is_admin ? (a->cfg.youtube_mode >= 1) : (a->cfg.youtube_mode == 2);
    if (!ok && yt_blocked) *yt_blocked = 1;
    return ok;
  }
  size_t len = strlen(path);
  if (strstr(path, "..") || len < 5) return 0;
  if (strcasecmp(path + len - 4, ".zip") != 0 && strcasecmp(path + len - 4, ".mp4") != 0) return 0;
  int ok = strncmp(path, "/mnt/usb", 8) == 0 || strncmp(path, "/mnt/ext", 8) == 0 ||
           strncmp(path, "/data/playkaraoke/songs/", 24) == 0 ||
           strncmp(path, "/data/playkaraoke/test/", 23) == 0;
  return ok && access(path, R_OK) == 0;
}

static void cmd_reply(server_cmd_t *cmd, int status, const char *error) {
  cmd->status = status;
  if (!error) {
    snprintf(cmd->body, sizeof cmd->body, "{\"ok\":true}");
  } else {
    jbuf_t j;
    jbuf_init(&j, cmd->body, sizeof cmd->body);
    jbuf_raw(&j, "{\"error\":");
    jbuf_str(&j, error);
    jbuf_raw(&j, "}");
  }
}

static void trim_spaces(char *s) {
  while (s[0] == ' ') memmove(s, s + 1, strlen(s));
  for (size_t n = strlen(s); n && s[n - 1] == ' ';) s[--n] = '\0';
}

static void run_cmd(app_t *a, server_cmd_t *cmd, playback_remote_t *remote) {
  int sidx = -1, qidx = -1;
  switch (cmd->type) {
    case CMD_ADD: {
      char name[64];
      snprintf(name, sizeof name, "%s", cmd->name);
      trim_spaces(name);
      if (!name[0]) { cmd_reply(cmd, 400, TR("Please enter your name.", "Digite o seu nome.")); break; }
      if (strcasecmp(name, QUEUE_HOST_NAME) == 0) { cmd_reply(cmd, 409, TR("That name is reserved: choose another one.", "Esse nome é reservado: escolha outro.")); break; }
      int yt_blk = 0;
      if (!path_allowed_for(a, cmd->path, 0, &yt_blk)) {
        cmd_reply(cmd, yt_blk ? 403 : 400,
                  yt_blk ? TR("YouTube requests are not enabled for guests.", "Pedidos do YouTube não estão liberados para convidados.")
                         : TR("That song is no longer on the drive.", "Essa música não está mais no HD."));
        break;
      }
      queue_result_t r = queue_add_opts(&a->queue, name, cmd->client, cmd->path, NULL, a->cfg.songs_per_singer, 0);
      if (r == QUEUE_ERR_DUPLICATE) { cmd_reply(cmd, 409, TR("You already requested that song.", "Você já pediu essa música.")); break; }
      if (r == QUEUE_ERR_SINGER_FULL) {
        char emsg[96];
        snprintf(emsg, sizeof emsg, TR("You already have %d song(s) in the queue.", "Você já atingiu o limite de %d música(s) na fila."), a->cfg.songs_per_singer);
        cmd_reply(cmd, 409, emsg);
        break;
      }
      if (r == QUEUE_ERR_NAME_TAKEN) { cmd_reply(cmd, 409, TR("That name is already taken by someone else.", "Esse nome já está sendo usado por outra pessoa.")); break; }
      if (r != QUEUE_OK) { cmd_reply(cmd, 500, TR("Couldn't request the song.", "Não consegui pedir a música.")); break; }
      cmd_reply(cmd, 200, NULL);
      char line[512], msg[640];
      song_display_for_path(cmd->path, line, sizeof line);
      snprintf(msg, sizeof msg, TR("%s requested: %s", "%s pediu: %s"), name, line);
      show_toast(a, msg);
      prefetch_next_yt(a);
      if (a->show_on && a->cfg.autoplay && a->state == ST_IDLE && !is_active_stage(a)) start_countdown(a);
      break;
    }
    case CMD_CANCEL:
      if (cmd->song_id == a->playing_id || cmd->song_id == a->downloading_id) {
        cmd_reply(cmd, 409, TR("That song is active now.", "Essa música está ativa agora."));
        break;
      }
      if (queue_cancel(&a->queue, cmd->song_id, cmd->client) != QUEUE_OK) { cmd_reply(cmd, 403, TR("That song isn't yours.", "Essa música não é sua.")); break; }
      cmd_reply(cmd, 200, NULL);
      break;
    case CMD_PITCH: {
      if (a->downloading_id && cmd->song_id == a->downloading_id) {
        cmd_reply(cmd, 409, TR("Downloading, wait a moment.", "Baixando, aguarde um instante."));
        break;
      }
      qsong_t *song = queue_find_song(&a->queue, cmd->song_id, &sidx, &qidx);
      if (!song || strcmp(a->queue.singers[sidx].client, cmd->client) != 0) { cmd_reply(cmd, 403, TR("That song isn't yours.", "Essa música não é sua.")); break; }
      int st = cmd->semitones < -12 ? -12 : cmd->semitones > 12 ? 12 : cmd->semitones;
      song->semitones = st;
      a->queue.version++;
      if (song->id == a->playing_id && remote) {
        remote->set_pitch = 1;
        remote->semitones = st;
      }
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_SHOT:
      if (IMG_SavePNG(SDL_GetWindowSurface(a->win), SCREENSHOT_FILE) == 0) cmd_reply(cmd, 200, NULL);
      else cmd_reply(cmd, 500, IMG_GetError());
      break;
    case CMD_FINISH: {
      if (is_mode_downloading(a)) { cmd_reply(cmd, 409, TR("Downloading, wait a moment.", "Baixando, aguarde um instante.")); break; }
      qsong_t *song = queue_find_song(&a->queue, a->playing_id, &sidx, &qidx);
      if (!song || strcmp(a->queue.singers[sidx].client, cmd->client) != 0) { cmd_reply(cmd, 403, TR("It's not your turn.", "Não é a sua vez.")); break; }
      if (remote) remote->finish = 1;
      cmd_reply(cmd, 200, NULL);
      break;
    }

    /* ---------- Comandos Admin ---------- */
    case CMD_ADMIN_PLAYBACK:
      if (strcmp(cmd->arg_str, "start") == 0) {
        if (is_active_stage(a)) { cmd_reply(cmd, 409, TR("Already playing.", "Já está tocando.")); break; }
        if (!queue_current(&a->queue, NULL)) { cmd_reply(cmd, 409, TR("The queue is empty.", "A fila está vazia.")); break; }
        start_countdown(a);
        cmd_reply(cmd, 200, NULL);
      } else if (strcmp(cmd->arg_str, "start_now") == 0) {
        if (is_active_stage(a)) { cmd_reply(cmd, 409, TR("Already playing.", "Já está tocando.")); break; }
        if (!queue_current(&a->queue, NULL)) { cmd_reply(cmd, 409, TR("The queue is empty.", "A fila está vazia.")); break; }
        if (a->ime_active) close_keyboard(a);
        a->show_on = 1;
        a->state = ST_PLAYING;
        cmd_reply(cmd, 200, NULL);
      } else if (strcmp(cmd->arg_str, "pause") == 0) {
        if (!remote) { cmd_reply(cmd, 409, TR("No song is playing.", "Nenhuma música tocando.")); break; }
        remote->toggle_pause = 1;
        cmd_reply(cmd, 200, NULL);
      } else if (strcmp(cmd->arg_str, "restart") == 0) {
        if (!remote) { cmd_reply(cmd, 409, TR("No song is playing.", "Nenhuma música tocando.")); break; }
        remote->restart = 1;
        cmd_reply(cmd, 200, NULL);
      } else if (strcmp(cmd->arg_str, "skip") == 0) {
        if (is_mode_downloading(a)) {
          a->download_abort = 2;
          cmd_reply(cmd, 200, NULL);
        } else if (remote) {
          remote->skip_turn = 1;
          cmd_reply(cmd, 200, NULL);
        } else if (queue_current(&a->queue, NULL)) {
          queue_skip_turn(&a->queue);
          if (a->state == ST_COUNTDOWN) after_turn(a);
          cmd_reply(cmd, 200, NULL);
        } else {
          cmd_reply(cmd, 409, TR("The queue is empty.", "A fila está vazia."));
        }
      } else if (strcmp(cmd->arg_str, "finish") == 0) {
        if (is_mode_downloading(a)) {
          a->download_abort = 1;
          cmd_reply(cmd, 200, NULL);
        } else if (!remote) {
          cmd_reply(cmd, 409, TR("No song is playing.", "Nenhuma música tocando."));
        } else {
          remote->finish = 1;
          cmd_reply(cmd, 200, NULL);
        }
      } else if (strcmp(cmd->arg_str, "applause") == 0) {
        if (remote) remote->trigger_applause = 1;
        else mixer_play_applause(a->mixer);
        cmd_reply(cmd, 200, NULL);
      } else {
        cmd_reply(cmd, 400, TR("Unknown action.", "Ação desconhecida."));
      }
      break;

    case CMD_ADMIN_VOLUME: {
      int v = cmd->val < 0 ? 0 : cmd->val > 100 ? 100 : cmd->val;
      a->volume = v;
      if (remote) { remote->set_volume = 1; remote->volume = v; }
      else if (a->mixer) mixer_karaoke_set_volume(a->mixer, v / 100.0f);
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_PITCH: {
      int target_id = cmd->song_id ? cmd->song_id : active_song_id(a);
      if (target_id && target_id == a->downloading_id) {
        cmd_reply(cmd, 409, TR("Downloading, wait a moment.", "Baixando, aguarde um instante."));
        break;
      }
      qsong_t *song = queue_find_song(&a->queue, target_id, &sidx, &qidx);
      if (!song) { cmd_reply(cmd, 404, TR("Song not found.", "Música não encontrada.")); break; }
      int st = cmd->semitones < -12 ? -12 : cmd->semitones > 12 ? 12 : cmd->semitones;
      song->semitones = st;
      a->queue.version++;
      if (song->id == a->playing_id && remote) {
        remote->set_pitch = 1;
        remote->semitones = st;
      }
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_AV_OFFSET: {
      a->cfg.av_offset_ms = cmd->val;
      save_config(a);
      if (remote) {
        remote->set_av_offset = 1;
        remote->av_offset_ms = a->cfg.av_offset_ms;
      }
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_MOVE_SINGER: {
      int play_idx = playing_singer_index(a);
      if (play_idx >= 0) a->queue.current = play_idx;
      qsong_t *before = is_active_stage(a) ? NULL : queue_current(&a->queue, NULL);
      int before_id = before ? before->id : 0;
      if (queue_move_singer_rot(&a->queue, cmd->from, cmd->to, is_active_stage(a)) != 0) {
        cmd_reply(cmd, 409, TR("Can't move the singer who is singing now.", "Não é possível mover quem está cantando agora."));
        break;
      }
      if (a->state == ST_COUNTDOWN) {
        qsong_t *after = queue_current(&a->queue, NULL);
        if (!after) a->state = ST_IDLE;
        else if (after->id != before_id)
          a->countdown_end = SDL_GetTicks() + (Uint32)a->cfg.countdown_sec * 1000u;
      }
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_MOVE_SONG: {
      int idx = queue_singer_index_by_id(&a->queue, cmd->singer_id);
      if (idx < 0) { cmd_reply(cmd, 404, TR("Singer not found.", "Cantor não encontrado.")); break; }
      singer_t *s = &a->queue.singers[idx];
      if (cmd->from < 0 || cmd->from >= s->count) {
        cmd_reply(cmd, 400, TR("Invalid song position.", "Posição inválida."));
        break;
      }
      int to = cmd->to < 0 ? 0 : cmd->to >= s->count ? s->count - 1 : cmd->to;
      if (is_active_stage(a) && s->count > 0 && s->songs[0].id == active_song_id(a) &&
          (cmd->from == 0 || to == 0)) {
        cmd_reply(cmd, 409, TR("Song is active now: use Finish or Skip on Stage.", "Música ativa agora: use Terminar ou Pular vez no Palco."));
        break;
      }
      queue_move_song(&a->queue, idx, cmd->from, to);
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_REMOVE_SONG: {
      if (cmd->song_id == a->playing_id || cmd->song_id == a->downloading_id) {
        cmd_reply(cmd, 409, TR("Song is active now: use Finish or Skip on Stage.", "Música ativa agora: use Terminar ou Pular vez no Palco."));
        break;
      }
      qsong_t *song = queue_find_song(&a->queue, cmd->song_id, &sidx, &qidx);
      if (!song) { cmd_reply(cmd, 404, TR("Song not found.", "Música não encontrada.")); break; }
      queue_remove_song(&a->queue, sidx, qidx);
      if (a->state == ST_COUNTDOWN && !queue_current(&a->queue, NULL)) a->state = ST_IDLE;
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_REMOVE_SINGER: {
      int idx = queue_singer_index_by_id(&a->queue, cmd->singer_id);
      if (idx < 0) { cmd_reply(cmd, 404, TR("Singer not found.", "Cantor não encontrado.")); break; }
      if (is_active_stage(a) && a->queue.singers[idx].count > 0 &&
          a->queue.singers[idx].songs[0].id == active_song_id(a)) {
        cmd_reply(cmd, 409, TR("That singer is active now: use Finish or Skip on Stage.", "Esse cantor está ativo agora: use Terminar ou Pular vez no Palco."));
        break;
      }
      queue_remove_singer(&a->queue, idx);
      if (a->state == ST_COUNTDOWN && !queue_current(&a->queue, NULL)) a->state = ST_IDLE;
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_AWAY: {
      qsong_t *before = is_active_stage(a) ? NULL : queue_current(&a->queue, NULL);
      int before_id = before ? before->id : 0;
      if (queue_set_away(&a->queue, cmd->singer_id, cmd->val) != 0) {
        cmd_reply(cmd, 404, TR("Singer not found.", "Cantor não encontrado."));
        break;
      }
      if (a->state == ST_COUNTDOWN) {
        qsong_t *after = queue_current(&a->queue, NULL);
        if (!after) a->state = ST_IDLE;
        else if (after->id != before_id)
          a->countdown_end = SDL_GetTicks() + (Uint32)a->cfg.countdown_sec * 1000u;
      }
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_ADD: {
      char name[64];
      snprintf(name, sizeof name, "%s", cmd->name);
      trim_spaces(name);
      if (!name[0]) { cmd_reply(cmd, 400, TR("Please enter a singer name.", "Digite o nome do cantor.")); break; }
      int yt_blk = 0;
      if (!path_allowed_for(a, cmd->path, 1, &yt_blk)) {
        cmd_reply(cmd, yt_blk ? 403 : 400,
                  yt_blk ? TR("YouTube search is disabled.", "Busca no YouTube está desativada.")
                         : TR("That song is no longer on the drive.", "Essa música não está mais no HD."));
        break;
      }
      int lim = strcasecmp(name, QUEUE_HOST_NAME) == 0 ? 0 : a->cfg.songs_per_singer;
      queue_result_t r = queue_add_opts(&a->queue, name, "", cmd->path, NULL, lim, 1);
      if (r == QUEUE_ERR_DUPLICATE) { cmd_reply(cmd, 409, TR("That singer already has that song.", "Esse cantor já tem essa música na fila.")); break; }
      if (r == QUEUE_ERR_SINGER_FULL) { cmd_reply(cmd, 409, TR("Singer queue is full.", "A fila desse cantor está cheia.")); break; }
      if (r != QUEUE_OK) { cmd_reply(cmd, 500, TR("Couldn't add the song.", "Não consegui adicionar a música.")); break; }
      cmd_reply(cmd, 200, NULL);
      char line[512], msg[640];
      song_display_for_path(cmd->path, line, sizeof line);
      snprintf(msg, sizeof msg, TR("Admin added for %s: %s", "Admin adicionou para %s: %s"), name, line);
      show_toast(a, msg);
      prefetch_next_yt(a);
      if (a->show_on && a->cfg.autoplay && a->state == ST_IDLE && !is_active_stage(a)) start_countdown(a);
      break;
    }
    case CMD_ADMIN_CONFIG: {
      const char *k = cmd->arg_str, *v = cmd->cfg_val;
      if (strcmp(k, "autoplay") == 0) a->cfg.autoplay = atoi(v) ? 1 : 0;
      else if (strcmp(k, "countdown_sec") == 0) a->cfg.countdown_sec = atoi(v);
      else if (strcmp(k, "songs_per_singer") == 0) a->cfg.songs_per_singer = atoi(v);
      else if (strcmp(k, "ticker_enabled") == 0) a->cfg.ticker_enabled = atoi(v) ? 1 : 0;
      else if (strcmp(k, "ticker_upcoming") == 0) a->cfg.ticker_upcoming = atoi(v) ? 1 : 0;
      else if (strcmp(k, "ticker_count") == 0) a->cfg.ticker_count = atoi(v);
      else if (strcmp(k, "ticker_upcoming_color") == 0) {
        if (!config_valid_hex_color(v)) { cmd_reply(cmd, 400, TR("Invalid color.", "Cor inválida.")); break; }
        snprintf(a->cfg.ticker_upcoming_color, sizeof a->cfg.ticker_upcoming_color, "%s", v);
      } else if (strcmp(k, "ticker_text1_on") == 0) a->cfg.ticker_text_on[0] = atoi(v) ? 1 : 0;
      else if (strcmp(k, "ticker_text2_on") == 0) a->cfg.ticker_text_on[1] = atoi(v) ? 1 : 0;
      else if (strcmp(k, "ticker_text3_on") == 0) a->cfg.ticker_text_on[2] = atoi(v) ? 1 : 0;
      else if (strcmp(k, "ticker_text1") == 0) config_copy_utf8_clean(a->cfg.ticker_text[0], sizeof a->cfg.ticker_text[0], v);
      else if (strcmp(k, "ticker_text2") == 0) config_copy_utf8_clean(a->cfg.ticker_text[1], sizeof a->cfg.ticker_text[1], v);
      else if (strcmp(k, "ticker_text3") == 0) config_copy_utf8_clean(a->cfg.ticker_text[2], sizeof a->cfg.ticker_text[2], v);
      else if (strcmp(k, "ticker_text1_color") == 0 || strcmp(k, "ticker_text2_color") == 0 ||
               strcmp(k, "ticker_text3_color") == 0) {
        if (!config_valid_hex_color(v)) { cmd_reply(cmd, 400, TR("Invalid color.", "Cor inválida.")); break; }
        int ti = k[11] - '1';
        snprintf(a->cfg.ticker_text_color[ti], sizeof a->cfg.ticker_text_color[ti], "%s", v);
      } else if (strcmp(k, "ticker_bg") == 0) {
        if (!config_valid_hex_color(v)) { cmd_reply(cmd, 400, TR("Invalid color.", "Cor inválida.")); break; }
        snprintf(a->cfg.ticker_bg, sizeof a->cfg.ticker_bg, "%s", v);
      } else if (strcmp(k, "ticker_size") == 0) a->cfg.ticker_size = config_parse_ticker_size(v);
      else if (strcmp(k, "ticker_speed") == 0) a->cfg.ticker_speed = atoi(v);
      else if (strcmp(k, "ticker_msg") == 0) {
        config_copy_utf8_clean(a->cfg.ticker_text[0], sizeof a->cfg.ticker_text[0], v);
        a->cfg.ticker_text_on[0] = v[0] != '\0';
      }
      else if (strcmp(k, "upcoming_notice") == 0) a->cfg.upcoming_notice = atoi(v) ? 1 : 0;
      else if (strcmp(k, "show_qr_playing") == 0) a->cfg.show_qr_playing = atoi(v) ? 1 : 0;
      else if (strcmp(k, "av_offset_ms") == 0) {
        a->cfg.av_offset_ms = atoi(v);
        config_clamp(&a->cfg);
        if (remote) { remote->set_av_offset = 1; remote->av_offset_ms = a->cfg.av_offset_ms; }
      } else if (strcmp(k, "wifi_qr_enabled") == 0) a->cfg.wifi_qr_enabled = atoi(v) ? 1 : 0;
      else if (strcmp(k, "wifi_ssid") == 0) snprintf(a->cfg.wifi_ssid, sizeof a->cfg.wifi_ssid, "%s", v);
      else if (strcmp(k, "wifi_pass") == 0) snprintf(a->cfg.wifi_pass, sizeof a->cfg.wifi_pass, "%s", v);
      else if (strcmp(k, "admin_pin") == 0) {
        if (!config_valid_pin(v)) { cmd_reply(cmd, 400, TR("PIN must be 4 digits.", "O PIN precisa ter 4 números.")); break; }
        snprintf(a->cfg.admin_pin, sizeof a->cfg.admin_pin, "%s", v);
      } else if (strcmp(k, "applause_enabled") == 0) a->cfg.applause_enabled = atoi(v) ? 1 : 0;
      else if (strcmp(k, "ambient_enabled") == 0) a->cfg.ambient_enabled = atoi(v) ? 1 : 0;
      else if (strcmp(k, "ambient_volume") == 0) a->cfg.ambient_volume = atoi(v);
      else if (strcmp(k, "youtube_mode") == 0) a->cfg.youtube_mode = atoi(v);
      else { cmd_reply(cmd, 400, TR("Unknown setting.", "Configuração desconhecida.")); break; }
      save_config(a);
      refresh_wifi_qr(a);
      cmd_reply(cmd, 200, NULL);
      break;
    }
    case CMD_ADMIN_RESCAN:
      if (start_library_scan(a) == 0) cmd_reply(cmd, 200, NULL);
      else cmd_reply(cmd, 409, TR("Library scan already in progress.", "Varredura da biblioteca já está em andamento."));
      break;
  }
}

static void service_phones(app_t *a, playback_remote_t *remote) {
  if (!a->server) return;
  if (server_pending(a->server)) {
    for (server_cmd_t *cmd = server_take(a->server), *next; cmd; cmd = next) {
      next = cmd->next;
      run_cmd(a, cmd, remote);
      server_done(a->server, cmd);
    }
  }
  publish_state(a);
}

static void overlay_tick(void *ctx, playback_remote_t *remote) {
  service_phones(ctx, remote);
}

/* ---------- Desenho de QR e Overlays em cache ---------- */

static void draw_qr_on(ui_t *ui, const uint8_t *qr, int ok, int x, int y, int size) {
  ui_box(ui, x, y, size, size, size / 16, 0xFFFFFF, 255);
  if (!ok) return;
  int n = qrcodegen_getSize(qr);
  int module = size / (n + 6);
  if (module < 1) module = 1;
  int ox = x + (size - module * n) / 2, oy = y + (size - module * n) / 2;
  for (int r = 0; r < n; r++)
    for (int c = 0; c < n; c++)
      if (qrcodegen_getModule(qr, c, r)) ui_rect(ui, ox + c * module, oy + r * module, module, module, 0x000000);
}

static void draw_qr(app_t *a, int x, int y, int size) {
  draw_qr_on(&a->ui, a->qr, a->qr_ok, x, y, size);
}

static SDL_Surface *make_cache_surface(int w, int h, Uint8 alpha_mod) {
  SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
  if (!s) return NULL;
  SDL_FillRect(s, NULL, 0);
  SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_BLEND);
  SDL_SetSurfaceAlphaMod(s, alpha_mod);
  return s;
}

static void sync_playback_caches(app_t *a) {
  /* 1. QR do canto (196x244) */
  char qkey[96];
  snprintf(qkey, sizeof qkey, "%d|%s|%d", a->cfg.show_qr_playing, a->url, (int)g_lang);
  if (strcmp(qkey, a->qr_cache_key) != 0) {
    snprintf(a->qr_cache_key, sizeof a->qr_cache_key, "%s", qkey);
    if (a->qr_surf) { SDL_FreeSurface(a->qr_surf); a->qr_surf = NULL; }
    if (a->cfg.show_qr_playing) {
      a->qr_surf = make_cache_surface(196, 244, 236);
      if (a->qr_surf) {
        ui_t tmp = a->ui;
        tmp.screen = a->qr_surf;
        tmp.ren = SDL_CreateSoftwareRenderer(a->qr_surf);
        if (tmp.ren) {
          ui_box(&tmp, 0, 0, 196, 244, 18, UI_POP, 255);
          roundedRectangleRGBA(tmp.ren, 0, 0, 195, 243, 18,
                               (UI_BORDER >> 16) & 0xFF, (UI_BORDER >> 8) & 0xFF, UI_BORDER & 0xFF, 255);
          SDL_RenderFlush(tmp.ren);
          draw_qr_on(&tmp, a->qr, a->qr_ok, 20, 16, 156);
          ui_text(&tmp, FONT_TINY, TR("Scan to add", "Leia para pedir"), 98, 180, UI_TEXT, ALIGN_CENTER, 184);
          ui_text(&tmp, FONT_TINY, TR("songs", "músicas"), 98, 204, UI_ACCENT, ALIGN_CENTER, 184);
          SDL_DestroyRenderer(tmp.ren);
        }
      }
    }
    a->overlay_dirty = 1;
  }

  /* 2. Barra inferior rolante (estilo Web Player) — sem mutar q->current durante a música */
  singer_t *ns[5];
  qsong_t *nq[5];
  int max_n = a->cfg.ticker_count;
  if (max_n < 1) max_n = 1;
  if (max_n > 5) max_n = 5;
  int play_idx = playing_singer_index(a);
  int up_n = play_idx >= 0 ? queue_upcoming_from(&a->queue, play_idx, ns, nq, max_n)
                           : queue_upcoming(&a->queue, ns, nq, max_n);
  const char *up_names[5];
  int up_pos[5];
  for (int i = 0; i < up_n; i++) {
    up_names[i] = ns[i]->name;
    up_pos[i] = i + 1;
  }
  ticker_sync(&a->ticker, &a->cfg, up_names, up_pos, up_n, a->queue.version, g_lang, SDL_GetTicks());
  int bar_h = ticker_height(&a->ticker);
  if (bar_h != a->last_ticker_h) {
    a->last_ticker_h = bar_h;
    osd_set_bottom_inset(&a->osd, bar_h);
    a->overlay_dirty = 1;
  }

  /* 3. Aviso "Prepare-se!" nos últimos 25s */
  int show_prep = a->cfg.upcoming_notice && a->ending_soon && up_n > 0;
  char pkey[128];
  snprintf(pkey, sizeof pkey, "%d|%d|%s", show_prep, (int)g_lang, show_prep ? ns[0]->name : "");
  if (strcmp(pkey, a->prepare_cache_key) != 0) {
    snprintf(a->prepare_cache_key, sizeof a->prepare_cache_key, "%s", pkey);
    a->prepare_visible = show_prep;
    if (a->prepare_surf) { SDL_FreeSurface(a->prepare_surf); a->prepare_surf = NULL; }
    if (show_prep) {
      char msg[160];
      snprintf(msg, sizeof msg, TR("Get ready: %s!", "Prepare-se: %s!"), ns[0]->name);
      int pw = ui_text_width(&a->ui, FONT_BODY_B, msg) + 64;
      if (pw > 900) pw = 900;
      if (pw < 300) pw = 300;
      int ph = 58;
      a->prepare_surf = make_cache_surface(pw, ph, 236);
      if (a->prepare_surf) {
        ui_t tmp = a->ui;
        tmp.screen = a->prepare_surf;
        tmp.ren = SDL_CreateSoftwareRenderer(a->prepare_surf);
        if (tmp.ren) {
          ui_gradient_box(&tmp, 0, 0, pw, ph, 16);
          ui_text(&tmp, FONT_BODY_B, msg, pw / 2, 8, 0xFFFFFF, ALIGN_CENTER, pw - 36);
          SDL_DestroyRenderer(tmp.ren);
        }
      }
    }
    a->overlay_dirty = 1;
  }
}

static void overlay_progress(void *ctx, double pos, double duration, int paused) {
  app_t *a = ctx;
  a->playing_paused = paused;
  double rem = duration > 0 ? duration - pos : 0;
  a->ending_soon = (duration > 30.0 && rem > 0 && rem <= 25.0) ? 1 : 0;
}

static int overlay_decorate_dirty(void *ctx) {
  app_t *a = ctx;
  sync_playback_caches(a);
  int d = a->overlay_dirty;
  a->overlay_dirty = 0;
  return d;
}

static int overlay_decorate_ticker(void *ctx, SDL_Rect *out_rect) {
  app_t *a = ctx;
  if (a->overlay_dirty) return 0;
  Uint32 now = SDL_GetTicks();
  if (!ticker_tick_due(&a->ticker, now)) return 0;
  ticker_draw(&a->ticker, a->ui.screen, now, out_rect);
  return 1;
}

static void overlay_decorate(void *ctx) {
  app_t *a = ctx;
  sync_playback_caches(a);
  a->overlay_dirty = 0;
  int bar_h = ticker_height(&a->ticker);
  if (ticker_visible(&a->ticker))
    ticker_draw(&a->ticker, a->ui.screen, SDL_GetTicks(), NULL);
  if (a->prepare_visible && a->prepare_surf) {
    SDL_Rect dst = {28, UI_H - bar_h - a->prepare_surf->h - 18, a->prepare_surf->w, a->prepare_surf->h};
    SDL_BlitSurface(a->prepare_surf, NULL, a->ui.screen, &dst);
  }
  if (a->cfg.show_qr_playing && a->qr_surf) {
    SDL_Rect dst = {UI_W - 24 - a->qr_surf->w, UI_H - 24 - a->qr_surf->h - bar_h, a->qr_surf->w, a->qr_surf->h};
    SDL_BlitSurface(a->qr_surf, NULL, a->ui.screen, &dst);
  }
}

/* ---------- Desenho das telas ---------- */

static void draw_header(app_t *a, const char *title, const char *subtitle) {
  ui_t *ui = &a->ui;
  ui_clear(ui, UI_BG);
  ui_gradient_rect(ui, 0, 0, UI_W, 5);
  if (title && title[0]) ui_text(ui, FONT_HEADING, title, 80, 52, UI_TEXT, ALIGN_LEFT, 1200);
  if (subtitle && subtitle[0]) ui_text(ui, FONT_SMALL, subtitle, 80, 118, UI_TEXT_2, ALIGN_LEFT, 1400);

  char status[64];
  int total = queue_total_songs(&a->queue);
  if (total == 0) snprintf(status, sizeof status, TR("Queue empty", "Fila vazia"));
  else snprintf(status, sizeof status, TR("Queue: %d", "Fila: %d"), total);
  ui_badge(ui, UI_W - 80, 58, status, total ? UI_PANEL_HI : UI_PANEL, total ? UI_ACCENT : UI_TEXT_2, 1);
}

static void draw_toast(app_t *a) {
  if (!toast_visible(a)) return;
  ui_t *ui = &a->ui;
  int w = ui_text_width(ui, FONT_BODY, a->toast) + 80;
  if (w > UI_W - 160) w = UI_W - 160;
  int x = (UI_W - w) / 2, y = UI_H - 200;
  ui_box(ui, x, y, w, 72, 20, UI_PANEL_HI, 245);
  ui_text(ui, FONT_BODY, a->toast, UI_W / 2, y + 14, UI_TEXT, ALIGN_CENTER, w - 60);
}

static void draw_idle(app_t *a) {
  ui_t *ui = &a->ui;
  ui_clear(ui, UI_BG);
  ui_gradient_rect(ui, 0, 0, UI_W, 5);

  int lx_flag = 80;
  lx_flag += ui_hint(ui, lx_flag, 48, BTN_L1, "") + 8;
  if (g_lang == LANG_PT) ui_gradient_box(ui, lx_flag - 5, 43, 64, 46, 8);
  ui_flag(ui, 1, lx_flag, 48, 36);
  lx_flag += 78;
  lx_flag += ui_hint(ui, lx_flag, 48, BTN_R1, "") + 8;
  if (g_lang == LANG_EN) ui_gradient_box(ui, lx_flag - 5, 43, 64, 46, 8);
  ui_flag(ui, 0, lx_flag, 48, 36);

  char lib_status[96];
  if (a->library.scanning)
    snprintf(lib_status, sizeof lib_status, TR("Scanning... %d", "Buscando... %d"), a->library.scan_found);
  else
    snprintf(lib_status, sizeof lib_status, TR("Library: %d songs", "Biblioteca: %d músicas"), library_count(&a->library));
  ui_badge(ui, UI_W - 80, 54, lib_status, UI_PANEL, UI_TEXT_2, 1);

  if (!ui_logo(ui, UI_W / 2, 72)) ui_text(ui, FONT_TITLE, "PlayKaraoke", UI_W / 2, 130, UI_TEXT, ALIGN_CENTER, 0);

  const int card_y = 370, card_h = 560;
  const int lx = 80, lw = 1040;
  ui_card(ui, lx, card_y, lw, card_h, 24);

  singer_t *who;
  qsong_t *next = queue_current(&a->queue, &who);
  if (next) {
    char song[512];
    song_line(next, song, sizeof song);
    ui_badge(ui, lx + 48, card_y + 44, TR("UP NEXT", "A SEGUIR"), UI_PANEL_HI, UI_ACCENT, 0);
    ui_text(ui, FONT_TITLE, who->name, lx + 48, card_y + 104, UI_TEXT, ALIGN_LEFT, lw - 96);
    ui_text(ui, FONT_BODY_B, song, lx + 48, card_y + 206, UI_TEXT_2, ALIGN_LEFT, lw - 96);
    char total[64];
    int n = queue_total_songs(&a->queue);
    snprintf(total, sizeof total, n == 1 ? TR("1 song in queue", "1 música na fila") : TR("%d songs in queue", "%d músicas na fila"), n);
    ui_text(ui, FONT_SMALL, total, lx + 48, card_y + 276, UI_TEXT_3, ALIGN_LEFT, 0);
    if (a->show_on) ui_badge(ui, lx + 48, card_y + 324, TR("SHOW IN PROGRESS", "SHOW EM ANDAMENTO"), UI_FIELD, UI_OK, 0);

    ui_gradient_box(ui, lx + 48, card_y + card_h - 116, 440, 72, 16);
    ui_hint_bright(ui, lx + 78, card_y + card_h - 98, BTN_CROSS, TR("Start show", "Começar show"));
  } else {
    ui_badge(ui, lx + 48, card_y + 44, TR("LOCAL KARAOKE", "KARAOKÊ LOCAL"), UI_PANEL_HI, UI_ACCENT, 0);
    ui_text(ui, FONT_TITLE, TR("Ready to sing?", "Vamos cantar?"), lx + 48, card_y + 110, UI_TEXT, ALIGN_LEFT, lw - 96);
    ui_text(ui, FONT_BODY, TR("Guests scan the QR code to browse and request songs.", "Os convidados leem o QR code para pedir músicas."), lx + 48, card_y + 218, UI_TEXT_2, ALIGN_LEFT, lw - 96);
    ui_text(ui, FONT_BODY, TR("Or pick songs right here with the DualSense.", "Ou escolha as músicas aqui mesmo pelo DualSense."), lx + 48, card_y + 272, UI_TEXT_2, ALIGN_LEFT, lw - 96);

    ui_gradient_box(ui, lx + 48, card_y + card_h - 116, 440, 72, 16);
    ui_hint_bright(ui, lx + 78, card_y + card_h - 98, BTN_TRIANGLE, TR("Search songs", "Buscar música"));
  }

  /* Direita: cartão do celular (1 QR grande, ou 2 QRs quando Wi-Fi QR estiver ligado). */
  const int rx = 1160, rw = 680;
  ui_card(ui, rx, card_y, rw, card_h, 24);
  if (a->cfg.wifi_qr_enabled && a->cfg.wifi_ssid[0] && a->wifi_qr_ok) {
    ui_text(ui, FONT_SMALL, TR("CONNECT & REQUEST SONGS", "CONECTE E PEÇA MÚSICAS"), rx + rw / 2, card_y + 34, UI_ACCENT, ALIGN_CENTER, 0);
    const int qsz = 240;
    const int q1x = rx + 56, q2x = rx + rw - 56 - qsz, qy = card_y + 124;
    ui_text(ui, FONT_SMALL, TR("1. Wi-Fi", "1. Wi-Fi"), q1x + qsz / 2, card_y + 84, UI_TEXT, ALIGN_CENTER, qsz);
    draw_qr_on(ui, a->wifi_qr, a->wifi_qr_ok, q1x, qy, qsz);
    ui_text(ui, FONT_TINY, a->cfg.wifi_ssid, q1x + qsz / 2, qy + qsz + 18, UI_TEXT_2, ALIGN_CENTER, qsz + 24);

    ui_text(ui, FONT_SMALL, TR("2. Songs", "2. Músicas"), q2x + qsz / 2, card_y + 84, UI_TEXT, ALIGN_CENTER, qsz);
    draw_qr(a, q2x, qy, qsz);
    ui_text(ui, FONT_TINY, a->url, q2x + qsz / 2, qy + qsz + 18, UI_ACCENT, ALIGN_CENTER, qsz + 24);

    ui_text(ui, FONT_SMALL, TR("Join Wi-Fi (1), then scan (2)", "Entre no Wi-Fi (1) e depois leia (2)"),
            rx + rw / 2, card_y + 492, UI_TEXT_2, ALIGN_CENTER, rw - 48);
  } else {
    ui_text(ui, FONT_SMALL, TR("REQUEST FROM YOUR PHONE", "PEÇA PELO CELULAR"), rx + rw / 2, card_y + 36, UI_ACCENT, ALIGN_CENTER, 0);
    draw_qr(a, rx + (rw - 320) / 2, card_y + 84, 320);
    ui_text(ui, FONT_BODY_B, a->url, rx + rw / 2, card_y + 432, UI_ACCENT, ALIGN_CENTER, rw - 64);
    ui_text(ui, FONT_SMALL, TR("Connect to the same Wi-Fi as the PS5", "Conecte no mesmo Wi-Fi do PS5"), rx + rw / 2, card_y + 484, UI_TEXT_2, ALIGN_CENTER, rw - 64);
  }

  if (next) {
    static const ui_button_t b[] = {BTN_CROSS, BTN_TRIANGLE, BTN_SQUARE, BTN_OPTIONS, BTN_TOUCH, BTN_CIRCLE};
    const char *const l[] = {TR("Start", "Começar"), TR("Search", "Buscar"), TR("Folders", "Pastas"), TR("Queue", "Fila"), TR("Settings", "Config"), TR("Quit", "Sair")};
    ui_footer(ui, b, l, 6);
  } else {
    static const ui_button_t b[] = {BTN_TRIANGLE, BTN_SQUARE, BTN_TOUCH, BTN_CIRCLE};
    const char *const l[] = {TR("Search songs", "Buscar música"), TR("Folders", "Pastas"), TR("Settings", "Config"), TR("Quit", "Sair")};
    ui_footer(ui, b, l, 4);
  }
}

static void draw_folder_icon(ui_t *ui, int x, int y, int selected) {
  Uint32 c = selected ? UI_ACCENT : UI_TEXT_2;
  roundedRectangleRGBA(ui->ren, (Sint16)x, (Sint16)(y + 6), (Sint16)(x + 34), (Sint16)(y + 32), 4,
                       (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, 255);
  roundedBoxRGBA(ui->ren, (Sint16)x, (Sint16)(y + 2), (Sint16)(x + 15), (Sint16)(y + 8), 2,
                 (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, 255);
  SDL_RenderFlush(ui->ren);
}

static void draw_checkbox(ui_t *ui, int x, int y, int checked) {
  if (!checked) {
    ui_box(ui, x, y, 32, 32, 8, UI_BORDER, 255);
    ui_box(ui, x + 2, y + 2, 28, 28, 6, UI_FIELD, 255);
    return;
  }
  ui_gradient_box(ui, x, y, 32, 32, 8);
  thickLineRGBA(ui->ren, x + 7, y + 17, x + 13, y + 23, 3, 255, 255, 255, 255);
  thickLineRGBA(ui->ren, x + 13, y + 23, x + 25, y + 9, 3, 255, 255, 255, 255);
  SDL_RenderFlush(ui->ren);
}

static void draw_selection(ui_t *ui, int y) {
  ui_box(ui, 80, y, UI_W - 160, ROW_H - 6, 12, UI_PANEL_HI, 255);
  ui_gradient_rect(ui, 80, y + 10, 5, ROW_H - 26);
}

static int group_in_queue(const app_t *a, const library_group_t *g) {
  for (int i = 0; i < g->stored; i++)
    if (in_queue(a, g->paths[i])) return 1;
  return 0;
}

static void draw_song_row(app_t *a, int y, const char *path, int selected, const char *extra_right) {
  ui_t *ui = &a->ui;
  if (selected) draw_selection(ui, y);
  draw_checkbox(ui, 108, y + 12, in_queue(a, path));
  const char *slash = strrchr(path, '/');
  songinfo_t info;
  songinfo_parse(slash ? slash + 1 : path, &info);
  char line[600];
  songinfo_display(&info, line, sizeof line);
  const char *fmt = songinfo_format_label(path);
  int is_yt = strcmp(fmt, "YOUTUBE") == 0;
  int mp4 = strcmp(fmt, "MP4") == 0;
  int right = UI_W - 108;
  right -= ui_badge(ui, right, y + 11, fmt, is_yt ? UI_BRAND_2 : UI_FIELD,
                    is_yt ? 0xFFFFFF : mp4 ? UI_BRAND_2 : UI_ACCENT, 1) + 18;
  const char *meta = (extra_right && extra_right[0]) ? extra_right : info.code;
  if (meta[0]) right -= ui_text(ui, FONT_SMALL, meta, right, y + 14, UI_TEXT_3, ALIGN_RIGHT, 0) + 20;
  ui_text(ui, selected ? FONT_BODY_B : FONT_BODY, line, 162, y + 8, UI_TEXT, ALIGN_LEFT, right - 162);
}

static void draw_search_group_row(app_t *a, int idx, int y, int selected) {
  ui_t *ui = &a->ui;
  const library_group_t *g = &a->results[idx];
  if (a->search_yt) {
    if (selected) draw_selection(ui, y);
    draw_checkbox(ui, 108, y + 12, in_queue(a, g->paths[0]));
    /* Mini thumbnail 96x54 (16:9) à esquerda do título. */
    ui_box(ui, 156, y + 3, 96, 54, 6, UI_FIELD, 255);
    if (idx < YT_MAX_RESULTS && a->yt_thumbs[idx]) {
      SDL_Rect dst = {156, y + 3, 96, 54};
      SDL_BlitSurface(a->yt_thumbs[idx], NULL, ui->screen, &dst);
    }
    char line[600];
    if (g->artist[0]) snprintf(line, sizeof line, "%s \xE2\x80\x93 %s", g->artist, g->title);
    else snprintf(line, sizeof line, "%s", g->title);
    int right = UI_W - 108;
    right -= ui_badge(ui, right, y + 11, "YOUTUBE", UI_BRAND_2, 0xFFFFFF, 1) + 18;
    const char *dur = (idx < YT_MAX_RESULTS) ? a->yt_durations[idx] : "";
    if (dur[0]) right -= ui_text(ui, FONT_SMALL, dur, right, y + 14, UI_TEXT_3, ALIGN_RIGHT, 0) + 20;
    ui_text(ui, selected ? FONT_BODY_B : FONT_BODY, line, 268, y + 8, UI_TEXT, ALIGN_LEFT, right - 268);
    return;
  }
  if (g->stored <= 1) {
    draw_song_row(a, y, g->paths[0], selected, NULL);
    return;
  }
  if (selected) draw_selection(ui, y);
  draw_checkbox(ui, 108, y + 12, group_in_queue(a, g));
  char line[600];
  if (g->artist[0]) snprintf(line, sizeof line, "%s \xE2\x80\x93 %s", g->artist, g->title);
  else snprintf(line, sizeof line, "%s", g->title);
  char vbadge[48];
  snprintf(vbadge, sizeof vbadge, TR("%d versions", "%d versões"), g->count);
  int right = UI_W - 108;
  right -= ui_badge(ui, right, y + 11, vbadge, UI_PANEL_HI, UI_ACCENT, 1) + 18;
  ui_text(ui, selected ? FONT_BODY_B : FONT_BODY, line, 162, y + 8, UI_TEXT, ALIGN_LEFT, right - 162);
}

static void draw_version_picker(app_t *a) {
  if (!a->version_open || a->result_sel >= a->result_count) return;
  const library_group_t *g = &a->results[a->result_sel];
  ui_t *ui = &a->ui;
  ui_box(ui, 0, 0, UI_W, UI_H, 0, 0x000000, 175);
  const int vis_rows = 7;
  const int card_w = 1280, card_h = 180 + vis_rows * ROW_H + 30;
  const int cx = (UI_W - card_w) / 2, cy = (UI_H - card_h) / 2 - 20;
  ui_card(ui, cx, cy, card_w, card_h, 24);
  char title[600];
  if (g->artist[0]) snprintf(title, sizeof title, "%s \xE2\x80\x93 %s", g->artist, g->title);
  else snprintf(title, sizeof title, "%s", g->title);
  ui_text(ui, FONT_HEADING, TR("Choose version", "Escolher versão"), cx + 44, cy + 28, UI_TEXT, ALIGN_LEFT, card_w - 88);
  ui_text(ui, FONT_SMALL, title, cx + 44, cy + 88, UI_ACCENT, ALIGN_LEFT, card_w - 88);

  if (a->version_sel < a->version_scroll) a->version_scroll = a->version_sel;
  if (a->version_sel >= a->version_scroll + vis_rows) a->version_scroll = a->version_sel - vis_rows + 1;

  int list_y = cy + 146;
  for (int r = 0; r < vis_rows && a->version_scroll + r < g->stored; r++) {
    int i = a->version_scroll + r;
    int y = list_y + r * ROW_H;
    const char *vp = g->paths[i];
    int sel = (i == a->version_sel);
    if (sel) {
      ui_box(ui, cx + 28, y, card_w - 56, ROW_H - 6, 12, UI_PANEL_HI, 255);
      ui_gradient_rect(ui, cx + 28, y + 10, 5, ROW_H - 26);
    }
    draw_checkbox(ui, cx + 52, y + 12, in_queue(a, vp));
    char lbl[200];
    library_version_label(vp, lbl, sizeof lbl);
    const char *fmt = songinfo_format_label(vp);
    int mp4 = strcmp(fmt, "MP4") == 0;
    int right = cx + card_w - 52;
    right -= ui_badge(ui, right, y + 11, fmt, UI_FIELD, mp4 ? UI_BRAND_2 : UI_ACCENT, 1) + 18;
    ui_text(ui, sel ? FONT_BODY_B : FONT_BODY, lbl, cx + 106, y + 8, UI_TEXT, ALIGN_LEFT, right - (cx + 106));
  }
}

static void friendly_path(const char *path, char *out, size_t size) {
  if (strncmp(path, SONGS_DIR, strlen(SONGS_DIR)) == 0) {
    snprintf(out, size, "%s%s", TR("PS5 Internal", "Armazenamento interno"), path + strlen(SONGS_DIR));
  } else if (strncmp(path, "/mnt/usb", 8) == 0 && path[8] >= '0' && path[8] <= '9') {
    snprintf(out, size, "%s %c%s", TR("USB Drive", "HD USB"), path[8], path + 9);
  } else if (strncmp(path, "/mnt/ext0", 9) == 0) {
    snprintf(out, size, "%s%s", TR("Extended Storage", "Armazenamento estendido"), path + 9);
  } else {
    snprintf(out, size, "%s", path);
  }
}

static void draw_browser(app_t *a, int picker_mode) {
  ui_t *ui = &a->ui;
  browser_t *b = &a->browser;
  char crumb[1024];
  if (browser_is_root(b))
    snprintf(crumb, sizeof crumb, "%s",
             picker_mode ? TR("Open a drive and press Square to use the current folder", "Abra o HD e aperte Quadrado para escolher a pasta atual")
                         : TR("Choose where your songs are", "Escolha onde estão as músicas"));
  else
    friendly_path(b->path, crumb, sizeof crumb);
  draw_header(a,
              picker_mode ? (a->pick_for_ambient ? TR("Choose ambient music folder", "Escolher pasta de música ambiente")
                                                 : TR("Choose music folder", "Escolher pasta das músicas"))
                          : TR("Folders", "Pastas"),
              crumb);

  ui_card(ui, 64, LIST_Y - 16, UI_W - 128, ROWS * ROW_H + 26, 20);

  if (b->sel < b->scroll) b->scroll = b->sel;
  if (b->sel >= b->scroll + ROWS) b->scroll = b->sel - ROWS + 1;

  if (b->count == 0)
    ui_text(ui, FONT_BODY,
            picker_mode ? TR("No subfolders here. Press Square to use this folder.", "Sem subpastas aqui. Aperte Quadrado para usar esta pasta.")
                        : TR("No songs in this folder.", "Nenhuma música nesta pasta."),
            UI_W / 2, 480, UI_TEXT_3, ALIGN_CENTER, 1500);

  for (int r = 0; r < ROWS && b->scroll + r < b->count; r++) {
    int i = b->scroll + r;
    const bentry_t *e = &b->entries[i];
    int y = LIST_Y + r * ROW_H;
    if (e->is_dir) {
      if (i == b->sel) draw_selection(ui, y);
      draw_folder_icon(ui, 108, y + 10, i == b->sel);
      ui_text(ui, FONT_BODY_B, e->label, 162, y + 8, UI_TEXT, ALIGN_LEFT, UI_W - 320);
      ui_text(ui, FONT_BODY, "\xE2\x80\xBA", UI_W - 112, y + 8, i == b->sel ? UI_ACCENT : UI_TEXT_3, ALIGN_RIGHT, 0);
    } else {
      draw_song_row(a, y, e->path, i == b->sel, NULL);
    }
  }

  if (b->count > ROWS) {
    int track_h = ROWS * ROW_H - 6;
    int thumb_h = track_h * ROWS / b->count;
    if (thumb_h < 40) thumb_h = 40;
    int thumb_y = LIST_Y + (track_h - thumb_h) * b->scroll / (b->count - ROWS);
    ui_box(ui, UI_W - 44, LIST_Y, 8, track_h, 4, UI_BORDER, 255);
    ui_box(ui, UI_W - 44, thumb_y, 8, thumb_h, 4, UI_BRAND, 255);
  }

  if (picker_mode) {
    const ui_button_t bt[] = {BTN_CROSS, BTN_SQUARE, BTN_TRIANGLE, BTN_CIRCLE};
    const char *const l[] = {TR("Open", "Abrir"), TR("Use this folder", "Usar esta pasta"),
                             a->pick_for_ambient ? TR("Built-in tracks", "Faixas embutidas") : TR("All drives", "Todos os HDs"),
                             TR("Back", "Voltar")};
    ui_footer(ui, bt, l, 4);
  } else {
    const bentry_t *sel = browser_selected(b);
    const char *cross = !sel ? TR("Open", "Abrir") : sel->is_dir ? TR("Open", "Abrir") : in_queue(a, sel->path) ? TR("Remove", "Tirar da fila") : TR("Add", "Adicionar");
    const ui_button_t bt[] = {BTN_CROSS, BTN_SQUARE, BTN_OPTIONS, BTN_CIRCLE};
    const char *const l[] = {cross, TR("Start show", "Iniciar show"), TR("Queue", "Fila"), TR("Back", "Voltar")};
    ui_footer(ui, bt, l, 4);
  }
  draw_toast(a);
}

static void draw_search(app_t *a) {
  ui_t *ui = &a->ui;
  char status[160];
  int total = library_count(&a->library);
  if (a->search_yt)
    snprintf(status, sizeof status, "%s",
             TR("YouTube Karaoke (press L1 to switch to USB Drive)",
                "Karaokê do YouTube (aperte L1 para voltar ao HD)"));
  else if (a->library.scanning)
    snprintf(status, sizeof status, TR("Updating the library... %d songs found", "Atualizando a biblioteca... %d músicas encontradas"), a->library.scan_found);
  else if (a->cfg.youtube_mode >= 1)
    snprintf(status, sizeof status, TR("Library: %d songs (press L1 for YouTube)", "Biblioteca: %d músicas (aperte L1 para YouTube)"), total);
  else
    snprintf(status, sizeof status, TR("Library: %d songs", "Biblioteca: %d músicas"), total);
  draw_header(a, TR("Search songs", "Buscar música"), status);

  ui_card(ui, 64, 168, UI_W - 128, 92, 18);
  int fx = UI_W - 96;
  if (a->cfg.youtube_mode >= 1) {
    fx -= ui_badge(ui, fx, 197, "YouTube", a->search_yt ? UI_BRAND_2 : UI_FIELD, a->search_yt ? 0xFFFFFF : UI_TEXT_2, 1) + 10;
    fx -= ui_badge(ui, fx, 197, TR("Drive", "HD"), !a->search_yt ? UI_BRAND : UI_FIELD, !a->search_yt ? 0xFFFFFF : UI_TEXT_2, 1) + 8;
    fx -= ui_hint_width(ui, BTN_L1, "") + 16;
    ui_hint(ui, fx + 8, 194, BTN_L1, "");
  }
  if (!a->search_yt) {
    static const char *const flabels[3] = {"MP4", "CDG", NULL};
    for (int k = 0; k < 3; k++) {
      library_filter_t fk = (library_filter_t)(2 - k);
      const char *lbl = flabels[k] ? flabels[k] : TR("All", "Todas");
      int active = a->filter == fk;
      fx -= ui_badge(ui, fx, 197, lbl, active ? UI_BRAND : UI_FIELD, active ? 0xFFFFFF : UI_TEXT_2, 1) + 10;
    }
    fx -= ui_hint_width(ui, BTN_R1, "") + 8;
    ui_hint(ui, fx, 194, BTN_R1, "");
  }
  int box_right = fx - 28;
  if (a->ime_active)
    ui_text(ui, FONT_BODY, TR("Type on the PS5 keyboard...", "Digite no teclado do PS5..."), 104, 192, UI_ACCENT, ALIGN_LEFT, 0);
  else if (a->query[0])
    ui_text(ui, FONT_BODY_B, a->query, 104, 192, UI_TEXT, ALIGN_LEFT, box_right - 104);
  else
    ui_text(ui, FONT_BODY,
            a->search_yt ? TR("Song or artist on YouTube (press Triangle)", "Música ou artista no YouTube (aperte Triângulo)")
                         : TR("Artist, song or code", "Artista, música ou código"),
            104, 192, UI_TEXT_3, ALIGN_LEFT, box_right - 104);

  if (a->result_sel < a->result_scroll) a->result_scroll = a->result_sel;
  if (a->result_sel >= a->result_scroll + SEARCH_ROWS) a->result_scroll = a->result_sel - SEARCH_ROWS + 1;

  ui_card(ui, 64, SEARCH_LIST_Y - 14, UI_W - 128, SEARCH_ROWS * ROW_H + 22, 20);

  pthread_mutex_lock(&a->yt_search_lock);
  int yts = a->yt_searching;
  pthread_mutex_unlock(&a->yt_search_lock);

  if (a->search_yt && yts) {
    ui_text(ui, FONT_BODY_B, TR("Searching YouTube...", "Buscando no YouTube..."), UI_W / 2, 480, UI_ACCENT, ALIGN_CENTER, 1600);
  } else if (a->result_count == 0) {
    char msg[400];
    if (a->query[0]) snprintf(msg, sizeof msg, TR("Nothing found for \xE2\x80\x9C%s\xE2\x80\x9D.", "Nada encontrado para \xE2\x80\x9C%s\xE2\x80\x9D."), a->query);
    else snprintf(msg, sizeof msg, "%s",
                  a->search_yt ? TR("Press Triangle to search karaoke on YouTube.", "Aperte Triângulo para buscar karaokê no YouTube.")
                               : TR("Press Triangle to search for a song or artist.", "Aperte Triângulo para buscar uma música ou artista."));
    ui_text(ui, FONT_BODY, msg, UI_W / 2, 480, UI_TEXT_2, ALIGN_CENTER, 1600);
    if (!a->search_yt && total == 0 && !a->library.scanning)
      ui_text(ui, FONT_SMALL, TR("The library is empty: connect a USB drive or add songs to /data/playkaraoke/songs.", "A biblioteca está vazia: conecte um HD USB ou adicione músicas em /data/playkaraoke/songs."), UI_W / 2, 550,
              UI_TEXT_3, ALIGN_CENTER, 1600);
  }
  for (int r = 0; r < SEARCH_ROWS && a->result_scroll + r < a->result_count; r++) {
    int i = a->result_scroll + r;
    int y = SEARCH_LIST_Y + r * ROW_H;
    draw_search_group_row(a, i, y, i == a->result_sel);
  }
  if (!a->search_yt && a->result_total > a->result_count) {
    char more[96];
    snprintf(more, sizeof more, TR("Showing %d of %d: refine your search.", "Mostrando %d de %d: refine a busca."), a->result_count, a->result_total);
    ui_text(ui, FONT_SMALL, more, UI_W / 2, UI_H - 138, UI_TEXT_3, ALIGN_CENTER, 0);
  }

  if (a->version_open && a->result_sel < a->result_count) {
    draw_version_picker(a);
    const library_group_t *g = &a->results[a->result_sel];
    const char *cross = in_queue(a, g->paths[a->version_sel]) ? TR("Remove", "Tirar da fila") : TR("Add", "Adicionar");
    const ui_button_t b[] = {BTN_CROSS, BTN_CIRCLE};
    const char *const l[] = {cross, TR("Back", "Voltar")};
    ui_footer(ui, b, l, 2);
  } else if (a->result_count) {
    const library_group_t *g = &a->results[a->result_sel];
    const char *cross = g->stored > 1 ? TR("Versions", "Versões")
                      : in_queue(a, g->paths[0]) ? TR("Remove", "Tirar da fila") : TR("Add", "Adicionar");
    const ui_button_t b[] = {BTN_CROSS, BTN_SQUARE, BTN_TRIANGLE, BTN_OPTIONS, BTN_CIRCLE};
    const char *const l[] = {cross, TR("Start show", "Iniciar show"), TR("New search", "Nova busca"), TR("Queue", "Fila"), TR("Back", "Voltar")};
    ui_footer(ui, b, l, 5);
  } else {
    const ui_button_t b[] = {BTN_TRIANGLE, BTN_SQUARE, BTN_OPTIONS, BTN_CIRCLE};
    const char *const l[] = {TR("Type", "Digitar"), TR("Start show", "Iniciar show"), TR("Queue", "Fila"), TR("Back", "Voltar")};
    ui_footer(ui, b, l, 4);
  }
  draw_toast(a);
}

static void draw_countdown(app_t *a) {
  ui_t *ui = &a->ui;
  draw_header(a, "", NULL);
  singer_t *who;
  qsong_t *song = queue_current(&a->queue, &who);
  if (!song) return;

  const int lx = 80, ly = 140, lw = 1140, lh = 790;
  ui_card(ui, lx, ly, lw, lh, 24);
  ui_badge(ui, lx + 48, ly + 44, TR("UP NEXT", "A SEGUIR"), UI_PANEL_HI, UI_ACCENT, 0);
  if (song->semitones != 0) {
    char kbuf[24];
    snprintf(kbuf, sizeof kbuf, TR("Key %+d", "Tom %+d"), song->semitones);
    ui_badge(ui, lx + lw - 48, ly + 44, kbuf, UI_FIELD, UI_BRAND_2, 1);
  }

  char line[512];
  song_line(song, line, sizeof line);
  ui_text(ui, FONT_TITLE, who->name, lx + 48, ly + 114, UI_TEXT, ALIGN_LEFT, lw - 96);
  ui_text(ui, FONT_HEADING, line, lx + 48, ly + 220, UI_TEXT_2, ALIGN_LEFT, lw - 96);
  if (song->info.code[0]) ui_text(ui, FONT_SMALL, song->info.code, lx + 48, ly + 290, UI_TEXT_3, ALIGN_LEFT, 0);

  Sint32 left_ms = (Sint32)(a->countdown_end - SDL_GetTicks());
  if (left_ms < 0) left_ms = 0;
  int secs = (left_ms + 999) / 1000;
  char ctxt[64];
  snprintf(ctxt, sizeof ctxt, TR("Starting in %ds", "Começando em %ds"), secs);
  ui_text(ui, FONT_HEADING, ctxt, lx + 48, ly + 420, UI_ACCENT, ALIGN_LEFT, 0);

  int total_ms = a->cfg.countdown_sec * 1000;
  if (total_ms <= 0) total_ms = 10000;
  const int bx = lx + 48, by = ly + 498, bw = lw - 96, bh = 22;
  ui_box(ui, bx, by, bw, bh, 11, UI_FIELD, 255);
  int fill = bw * (total_ms - left_ms) / total_ms;
  if (fill < 22) fill = 22;
  if (fill > bw) fill = bw;
  ui_gradient_box(ui, bx, by, fill, bh, 11);

  ui_gradient_box(ui, lx + 48, ly + lh - 120, 420, 74, 16);
  ui_hint_bright(ui, lx + 78, ly + lh - 101, BTN_CROSS, TR("Start now", "Começar agora"));

  const int rx = 1256, rw = 584;
  ui_card(ui, rx, ly, rw, 350, 24);
  ui_text(ui, FONT_SMALL, TR("SCAN TO ADD SONGS", "LEIA PARA ADICIONAR"), rx + rw / 2, ly + 24, UI_ACCENT, ALIGN_CENTER, 0);
  draw_qr(a, rx + (rw - 210) / 2, ly + 66, 210);
  ui_text(ui, FONT_SMALL, a->url, rx + rw / 2, ly + 294, UI_TEXT_2, ALIGN_CENTER, rw - 40);

  const int ay = ly + 374, ah = lh - 374;
  ui_card(ui, rx, ay, rw, ah, 24);
  ui_text(ui, FONT_SMALL, TR("AFTER THAT", "DEPOIS"), rx + 36, ay + 28, UI_TEXT_3, ALIGN_LEFT, 0);
  singer_t *ns[3];
  qsong_t *nq[3];
  int n = queue_upcoming(&a->queue, ns, nq, 3);
  if (n == 0)
    ui_text(ui, FONT_SMALL, TR("No more songs in queue.", "Nenhuma outra música na fila."), rx + 36, ay + 96, UI_TEXT_3, ALIGN_LEFT, rw - 72);
  for (int i = 0; i < n; i++) {
    int ry = ay + 84 + i * 100;
    char s[512], num[16];
    song_line(nq[i], s, sizeof s);
    snprintf(num, sizeof num, "#%d  %s", i + 1, ns[i]->name);
    ui_text(ui, FONT_BODY_B, num, rx + 36, ry, UI_ACCENT, ALIGN_LEFT, rw - 72);
    ui_text(ui, FONT_SMALL, s, rx + 36, ry + 42, UI_TEXT_2, ALIGN_LEFT, rw - 72);
  }

  static const ui_button_t b[] = {BTN_CROSS, BTN_CIRCLE, BTN_TRIANGLE, BTN_OPTIONS};
  const char *const l[] = {TR("Start now", "Começar agora"), TR("Skip turn", "Pular a vez"), TR("Search songs", "Buscar música"), TR("Queue", "Fila")};
  ui_footer(ui, b, l, 4);
  draw_toast(a);
}

static void draw_confirm_exit(app_t *a) {
  ui_t *ui = &a->ui;
  draw_idle(a);
  ui_box(ui, 0, 0, UI_W, UI_H, 0, 0x000000, 160);
  const int w = 900, h = 300, x = (UI_W - w) / 2, y = (UI_H - h) / 2;
  ui_box(ui, x, y, w, h, 28, UI_PANEL, 255);
  ui_text(ui, FONT_HEADING, TR("Quit PlayKaraoke?", "Sair do PlayKaraoke?"), UI_W / 2, y + 50, UI_TEXT, ALIGN_CENTER, 0);
  ui_text(ui, FONT_BODY, TR("This session's queue and singers will be cleared.", "A fila e os cantores desta sessão serão apagados."), UI_W / 2, y + 120,
          UI_TEXT_2, ALIGN_CENTER, w - 80);
  ui_hint(ui, x + 230, y + 210, BTN_CROSS, TR("Quit", "Sair"));
  ui_hint(ui, x + 520, y + 210, BTN_CIRCLE, TR("Cancel", "Cancelar"));
}

static void draw(app_t *a) {
  switch (a->state) {
    case ST_IDLE: draw_idle(a); draw_toast(a); break;
    case ST_SEARCH: draw_search(a); break;
    case ST_BROWSER: draw_browser(a, 0); break;
    case ST_SETTINGS:
      settings_view_draw(&a->ui, &a->cfg, &a->settings_view, a->admin_url,
                         a->library.scanning, a->library.scan_found, library_count(&a->library));
      draw_toast(a);
      break;
    case ST_PICK_DIR: draw_browser(a, 1); break;
    case ST_COUNTDOWN: draw_countdown(a); break;
    case ST_QUEUE: queue_view_draw(&a->ui, &a->queue, &a->queue_view, 0); break;
    case ST_CONFIRM_EXIT: draw_confirm_exit(a); break;
    default: return;
  }
  ui_present(&a->ui);
}

/* ---------- Ações por tela ---------- */

static void on_idle(app_t *a, action_t act) {
  if (act == ACT_L1) i18n_set(LANG_PT);
  else if (act == ACT_R1) i18n_set(LANG_EN);
  else if (act == ACT_TRIANGLE) open_search(a);
  else if (act == ACT_SQUARE) open_browser(a);
  else if (act == ACT_TOUCH) open_settings(a);
  else if (act == ACT_CROSS && queue_current(&a->queue, NULL)) start_countdown(a);
  else if (act == ACT_CIRCLE) a->state = ST_CONFIRM_EXIT;
}

static void on_browser(app_t *a, action_t act) {
  browser_t *b = &a->browser;
  const bentry_t *sel = browser_selected(b);
  switch (act) {
    case ACT_UP: browser_move(b, -1); break;
    case ACT_DOWN: browser_move(b, 1); break;
    case ACT_LEFT: browser_move(b, -ROWS); break;
    case ACT_RIGHT: browser_move(b, ROWS); break;
    case ACT_CROSS:
      if (!sel) break;
      if (sel->is_dir) {
        char path[1024];
        snprintf(path, sizeof path, "%s", sel->path);
        if (browser_open(b, path) != 0) show_toast(a, TR("Couldn't open that folder.", "Não consegui abrir essa pasta."));
      } else {
        toggle_in_queue(a, sel->path, NULL);
      }
      break;
    case ACT_SQUARE: start_show(a); break;
    case ACT_CIRCLE:
      if (browser_up(b) != 0) a->state = a->back_state;
      break;
    default:
      break;
  }
}

static void on_pick_dir(app_t *a, action_t act) {
  browser_t *b = &a->browser;
  const bentry_t *sel = browser_selected(b);
  switch (act) {
    case ACT_UP: browser_move(b, -1); break;
    case ACT_DOWN: browser_move(b, 1); break;
    case ACT_LEFT: browser_move(b, -ROWS); break;
    case ACT_RIGHT: browser_move(b, ROWS); break;
    case ACT_CROSS:
      if (sel && sel->is_dir) {
        char path[1024];
        snprintf(path, sizeof path, "%s", sel->path);
        if (browser_open(b, path) != 0) show_toast(a, TR("Couldn't open that folder.", "Não consegui abrir essa pasta."));
      }
      break;
    case ACT_SQUARE: {
      const char *chosen = !browser_is_root(b) ? b->path : (sel ? sel->path : "");
      if (!chosen[0]) {
        show_toast(a, TR("Select a drive or open a folder first.", "Escolha um HD ou abra uma pasta primeiro."));
        break;
      }
      b->dirs_only = 0;
      if (a->pick_for_ambient) {
        snprintf(a->cfg.ambient_folder, sizeof a->cfg.ambient_folder, "%s", chosen);
        a->cfg.ambient_use_folder = 1;
        save_config(a);
        show_toast(a, TR("Ambient music folder updated.", "Pasta de música ambiente atualizada."));
      } else {
        snprintf(a->cfg.scan_root, sizeof a->cfg.scan_root, "%s", chosen);
        save_config(a);
        if (start_library_scan(a) == 0)
          show_toast(a, TR("Music folder updated: rescanning...", "Pasta das músicas atualizada: buscando..."));
        else
          show_toast(a, TR("Folder saved. Rescan again once current scan finishes.", "Pasta salva. Reescaneie quando a busca atual terminar."));
      }
      a->state = ST_SETTINGS;
      break;
    }
    case ACT_TRIANGLE:
      b->dirs_only = 0;
      if (a->pick_for_ambient) {
        a->cfg.ambient_use_folder = 0;
        save_config(a);
        show_toast(a, TR("Using built-in ambient tracks.", "Usando faixas ambiente embutidas."));
      } else {
        a->cfg.scan_root[0] = '\0';
        save_config(a);
        if (start_library_scan(a) == 0)
          show_toast(a, TR("Using all drives: rescanning...", "Usando todos os HDs: buscando..."));
        else
          show_toast(a, TR("Using all drives saved. Rescan once current scan finishes.", "Todos os HDs salvo. Reescaneie quando a busca atual terminar."));
      }
      a->state = ST_SETTINGS;
      break;
    case ACT_CIRCLE:
      if (browser_up(b) != 0) {
        b->dirs_only = 0;
        a->state = ST_SETTINGS;
      }
      break;
    default:
      break;
  }
}

static void on_settings(app_t *a, action_t act) {
  if (act == ACT_TEXT_ENTER && a->ime_for_pin) {
    char pin[256];
    snprintf(pin, sizeof pin, "%s", a->ime_text);
    close_keyboard(a);
    trim_spaces(pin);
    if (config_valid_pin(pin)) {
      snprintf(a->cfg.admin_pin, sizeof a->cfg.admin_pin, "%s", pin);
      save_config(a);
      show_toast(a, TR("Admin PIN updated.", "PIN do Admin atualizado."));
    } else {
      show_toast(a, TR("PIN must be 4 digits (e.g. 1234).", "O PIN precisa ter 4 números (ex.: 1234)."));
    }
    return;
  }
  sv_result_t r = settings_view_act(&a->cfg, &a->settings_view, to_settings_action(act));
  if (r == SV_RES_CLOSE) {
    a->state = ST_IDLE;
  } else if (r == SV_RES_SAVED) {
    save_config(a);
    refresh_wifi_qr(a);
  } else if (r == SV_RES_PICK_SCAN_ROOT) {
    a->pick_for_ambient = 0;
    open_dir_picker(a);
  } else if (r == SV_RES_PICK_AMBIENT_FOLDER) {
    a->pick_for_ambient = 1;
    open_dir_picker(a);
  } else if (r == SV_RES_RESCAN) {
    if (start_library_scan(a) == 0) show_toast(a, TR("Rescanning library...", "Reescaneando biblioteca..."));
    else show_toast(a, TR("Library scan already in progress.", "Varredura da biblioteca já está em andamento."));
  } else if (r == SV_RES_EDIT_PIN) {
    a->ime_for_pin = 1;
    open_keyboard(a);
  }
}

static void on_search(app_t *a, action_t act) {
  if (a->version_open && a->result_sel < a->result_count) {
    const library_group_t *g = &a->results[a->result_sel];
    switch (act) {
      case ACT_UP:
        if (g->stored > 0) a->version_sel = (a->version_sel + g->stored - 1) % g->stored;
        break;
      case ACT_DOWN:
        if (g->stored > 0) a->version_sel = (a->version_sel + 1) % g->stored;
        break;
      case ACT_CROSS:
        if (a->version_sel < g->stored) toggle_in_queue(a, g->paths[a->version_sel], NULL);
        break;
      case ACT_CIRCLE:
        a->version_open = 0;
        break;
      default: break;
    }
    return;
  }
  const library_group_t *sel = a->result_count ? &a->results[a->result_sel] : NULL;
  switch (act) {
    case ACT_UP:
      if (a->result_count) a->result_sel = (a->result_sel + a->result_count - 1) % a->result_count;
      break;
    case ACT_DOWN:
      if (a->result_count) a->result_sel = (a->result_sel + 1) % a->result_count;
      break;
    case ACT_LEFT:
      a->result_sel = a->result_sel > SEARCH_ROWS ? a->result_sel - SEARCH_ROWS : 0;
      break;
    case ACT_RIGHT:
      if (a->result_count)
        a->result_sel = a->result_sel + SEARCH_ROWS < a->result_count ? a->result_sel + SEARCH_ROWS
                                                                        : a->result_count - 1;
      break;
    case ACT_CROSS:
      if (sel) {
        if (sel->stored > 1) {
          a->version_open = 1;
          a->version_sel = a->version_scroll = 0;
        } else {
          toggle_in_queue(a, sel->paths[0], NULL);
        }
      }
      break;
    case ACT_SQUARE: start_show(a); break;
    case ACT_TRIANGLE: open_keyboard(a); break;
    case ACT_L1:
      if (a->cfg.youtube_mode >= 1) {
        a->search_yt = !a->search_yt;
        a->version_open = 0;
        a->result_count = a->result_total = 0;
        a->result_sel = a->result_scroll = 0;
        if (!a->search_yt || a->query[0]) run_search(a);
        else { stop_tv_yt_search(a); clear_yt_thumbs(a); }
      }
      break;
    case ACT_R1:
      if (!a->search_yt) {
        a->filter = (a->filter + 1) % 3;
        run_search(a);
      }
      break;
    case ACT_TEXT_ENTER:
      close_keyboard(a);
      snprintf(a->query, sizeof a->query, "%s", a->ime_text);
      run_search(a);
      break;
    case ACT_CIRCLE: a->state = a->back_state; break;
    default: break;
  }
}

static void on_countdown(app_t *a, action_t act) {
  if (act == ACT_CROSS) {
    a->state = ST_PLAYING;
  } else if (act == ACT_CIRCLE) {
    singer_t *who;
    if (queue_current(&a->queue, &who)) {
      char msg[128];
      snprintf(msg, sizeof msg, TR("Skipped %s's turn.", "Vez de %s pulada."), who->name);
      show_toast(a, msg);
    }
    queue_skip_turn(&a->queue);
    after_turn(a);
  } else if (act == ACT_TRIANGLE) {
    open_search(a);
  }
}

static void draw_downloading(app_t *a, const char *singer_name, const char *display, int pct) {
  ui_t *ui = &a->ui;
  draw_header(a, "", NULL);
  const int w = 1120, h = 440, x = (UI_W - w) / 2, y = (UI_H - h) / 2 - 20;
  ui_card(ui, x, y, w, h, 24);
  ui_badge(ui, x + 48, y + 40, "YOUTUBE", UI_BRAND_2, 0xFFFFFF, 0);
  ui_text(ui, FONT_HEADING, singer_name, x + 48, y + 104, UI_TEXT, ALIGN_LEFT, w - 96);
  ui_text(ui, FONT_BODY, display, x + 48, y + 168, UI_TEXT_2, ALIGN_LEFT, w - 96);

  char ptxt[96];
  snprintf(ptxt, sizeof ptxt, TR("Downloading from YouTube... %d%%", "Baixando do YouTube... %d%%"), pct);
  ui_text(ui, FONT_BODY_B, ptxt, x + 48, y + 258, UI_ACCENT, ALIGN_LEFT, w - 96);

  const int bx = x + 48, by = y + 322, bw = w - 96, bh = 22;
  ui_box(ui, bx, by, bw, bh, 11, UI_FIELD, 255);
  int fill = bw * pct / 100;
  if (fill < 22) fill = 22;
  if (fill > bw) fill = bw;
  ui_gradient_box(ui, bx, by, fill, bh, 11);

  static const ui_button_t b[] = {BTN_CIRCLE};
  const char *const l[] = {TR("Cancel", "Cancelar")};
  ui_footer(ui, b, l, 1);
  ui_present(ui);
}

static void play_current(app_t *a) {
  singer_t *who;
  qsong_t *song = queue_current(&a->queue, &who);
  if (!song) {
    a->state = ST_IDLE;
    return;
  }
  char path[1024], play_path[1024], error[256], display[512], singer_name[64];
  snprintf(path, sizeof path, "%s", song->path);
  snprintf(play_path, sizeof play_path, "%s", path);
  snprintf(singer_name, sizeof singer_name, "%s", who->name);
  songinfo_display(&song->info, display, sizeof display);
  int id = song->id;
  int semitones = song->semitones;
  printf("[app] vez de %s: %s\n", singer_name, path);

  /* Se for YouTube (yt://), garante o .mp4 no cache local (com tela de progresso se faltar). */
  char yt_id[12] = "";
  int is_yt = yt_extract_id(path, yt_id);
  if (is_yt) {
    char cached[512];
    snprintf(cached, sizeof cached, "%s/%s.mp4", YT_CACHE_DIR, yt_id);
    struct stat cst;
    if (stat(cached, &cst) == 0 && S_ISREG(cst.st_mode) && cst.st_size > 0) {
      utime(cached, NULL);
      snprintf(play_path, sizeof play_path, "%s", cached);
    } else {
      yt_prefetch_request(&a->yt_pre, yt_id, g_lang);
      a->downloading_id = id;
      a->downloading_pct = 0;
      a->download_abort = 0;
      publish_state(a);
      int last_pct = -1;
      int ready = 0;
      error[0] = '\0';
      while (!a->download_abort) {
        int pct = 0;
        yt_prefetch_state_t pst = yt_prefetch_status(&a->yt_pre, yt_id, &pct,
                                                     play_path, sizeof play_path,
                                                     error, sizeof error);
        if (pst == YT_PREFETCH_READY && play_path[0]) {
          ready = 1;
          break;
        }
        if (pst == YT_PREFETCH_FAILED || pst == YT_PREFETCH_IDLE) break;
        if (pct != last_pct) {
          last_pct = pct;
          a->downloading_pct = pct;
          draw_downloading(a, singer_name, display, pct);
          publish_state(a);
        }
        mixer_ambient_tick(a->mixer);
        service_phones(a, NULL);
        action_t act = poll_action(a, 30);
        if (act == ACT_CIRCLE) a->download_abort = 1;
        else if (act == ACT_QUIT) { a->download_abort = 1; a->state = ST_EXIT; }
      }
      int abort_kind = a->download_abort;
      a->downloading_id = 0;
      a->downloading_pct = 0;
      a->download_abort = 0;
      if (!ready) {
        yt_prefetch_cancel(&a->yt_pre, yt_id);
        int skip_idx = -1;
        (void)queue_find_song(&a->queue, id, &skip_idx, NULL);
        if (a->state == ST_EXIT) return;
        if (abort_kind == 2) {
          queue_skip_turn_from(&a->queue, skip_idx);
        } else {
          if (abort_kind == 0)
            show_toast(a, error[0] ? error : TR("Couldn't download from YouTube.", "Não consegui baixar do YouTube."));
          queue_complete(&a->queue, id);
        }
        after_turn(a);
        return;
      }
    }
  }

  static const playback_overlay_t overlay_fns = {
    NULL, overlay_open, overlay_draw, overlay_event, overlay_animating,
    overlay_tick, overlay_decorate, overlay_decorate_dirty, overlay_decorate_ticker, overlay_progress
  };
  playback_overlay_t overlay = overlay_fns;
  overlay.ctx = a;

  reset_nav(a);
  a->playing_id = id;
  a->playing_semitones = semitones;
  a->playing_paused = 0;
  a->ending_soon = 0;
  a->ticker.cache_key[0] = '\0';
  a->last_ticker_h = 0;
  a->prepare_cache_key[0] = '\0';
  publish_state(a);
  if (is_yt) yt_prefetch_set_playing(&a->yt_pre, yt_id);
  prefetch_next_yt(a);
  mixer_ambient_set_allowed(a->mixer, 0);
  playback_result_t r = playback_play(a->win, &a->osd, a->mixer, &overlay, play_path, display,
                                      &a->playing_semitones, &a->volume, &a->cfg.av_offset_ms,
                                      &a->cfg.applause_enabled, error, sizeof error);
  if (is_yt) yt_prefetch_set_playing(&a->yt_pre, NULL);
  mixer_ambient_set_allowed(a->mixer, 1);
  a->playing_id = 0;
  a->playing_semitones = 0;
  a->playing_paused = 0;
  a->ending_soon = 0;
  a->last_ticker_h = 0;
  osd_set_bottom_inset(&a->osd, 0);
  reset_nav(a);

  int skip_idx = -1;
  (void)queue_find_song(&a->queue, id, &skip_idx, NULL);
  if (r == PLAYBACK_SKIPPED) queue_skip_turn_from(&a->queue, skip_idx);
  else queue_complete(&a->queue, id);
  if (r == PLAYBACK_FAILED) show_toast(a, error);
  after_turn(a);
}

/* ---------- Principal ---------- */

int sceUserServiceInitialize(void *params);
int sceSystemServiceLoadExec(const char *path, const char *const *argv);

static void setup_native_log(void) {
  struct stat st;
  if (fstat(STDOUT_FILENO, &st) == 0 && S_ISREG(st.st_mode)) return; /* já redirecionado pelo launcher */
  if (isatty(STDOUT_FILENO)) return;
  rename(LOG_DIR "/app.log", LOG_DIR "/app.prev.log");
  if (freopen(LOG_DIR "/app.log", "w", stdout)) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    (void)dup2(fileno(stdout), STDERR_FILENO);
  }
}

int main(void) {
  mkdir(DATA_DIR, 0755);
  mkdir(LOG_DIR, 0755);
  mkdir(CACHE_DIR, 0755);
  mkdir(SONGS_DIR, 0755);
  setup_native_log();
  printf("[app] iniciando\n");

  static app_t app;
  app_t *a = &app;
  config_load_file(&a->cfg, CONFIG_FILE);
  g_lang = a->cfg.lang;
  i18n_set_saver(on_lang_saved, a);

  int us = sceUserServiceInitialize(NULL);
  if (us) printf("[app] sceUserServiceInitialize: 0x%08x\n", (unsigned)us);

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
    printf("[app] SDL_Init falhou: %s\n", SDL_GetError());
    return 1;
  }

  SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "software");

  a->win = SDL_CreateWindow("PlayKaraoke", 0, 0, UI_W, UI_H, 0);
  if (!a->win || ui_init(&a->ui, a->win) != 0) {
    printf("[app] janela/interface falhou: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
  }

  osd_init(&a->osd, &a->ui);
  ticker_init(&a->ticker);
  (void)net_http_global_init();
  mkdir(YT_CACHE_DIR, 0755);
  yt_cache_clean_temps(YT_CACHE_DIR);
  yt_prefetch_start(&a->yt_pre, YT_CACHE_DIR);
  pthread_mutex_init(&a->yt_search_lock, NULL);
  queue_init(&a->queue);
  browser_init(&a->browser);
  library_init(&a->library);
  a->results = calloc(LIBRARY_MAX_RESULTS, sizeof *a->results);
  if (!a->results) return 1;
  printf("[app] biblioteca: %d musicas no indice salvo\n", library_load(&a->library, INDEX_FILE));
  start_library_scan(a);
  a->volume = VOLUME_DEFAULT;
  a->mixer = mixer_init();
  if (a->mixer) {
    mixer_karaoke_set_volume(a->mixer, a->volume / 100.0f);
    apply_mixer_config(a);
    mixer_ambient_set_allowed(a->mixer, 1);
  }
  a->state = a->back_state = ST_IDLE;

  /* Celulares e admin: servidor, IP offline-first e QRs. */
  a->wake_event = SDL_RegisterEvents(1);
  a->state_json = malloc(STATE_MAX);
  a->admin_json = malloc(STATE_MAX);
  refresh_network(a);
  refresh_wifi_qr(a);
  if (a->state_json && a->admin_json) {
    a->server = server_start(SERVER_PORT, &a->library, www_index_html, www_index_html_size, wake_main, a);
    if (a->server) {
      server_set_admin_pin(a->server, a->cfg.admin_pin);
      server_set_youtube_mode(a->server, a->cfg.youtube_mode);
    }
  }
  printf("[app] celulares: %s (%s)\n", a->url, a->server ? "servidor ok" : "servidor falhou");

  Uint32 last_draw = 0;
  int dirty = 1;
  int was_scanning = a->library.scanning;
  while (a->state != ST_EXIT) {
    if (a->state == ST_PLAYING) {
      play_current(a);
      dirty = 1;
      continue;
    }

    if (dirty) {
      draw(a);
      last_draw = SDL_GetTicks();
      dirty = 0;
    }

    mixer_ambient_tick(a->mixer);
    action_t act = poll_action(a, mixer_ambient_is_busy(a->mixer) ? 20 : 100);
    if (act == ACT_QUIT) break;
    if (act != ACT_NONE) dirty = 1;

    /* Recheca IP na Home se ainda estiver 0.0.0.0 (rede conectou após abrir o app). */
    if ((a->state == ST_IDLE || a->state == ST_SETTINGS) && strcmp(a->ip, "0.0.0.0") == 0) {
      Uint32 now = SDL_GetTicks();
      if (now - a->last_ip_check >= 3000) {
        a->last_ip_check = now;
        if (refresh_network(a)) dirty = 1;
      }
    }

    unsigned version = a->queue.version;
    state_t before = a->state;
    int had_cmd = a->server && server_pending(a->server);
    service_phones(a, NULL);
    if (collect_tv_yt_search(a)) dirty = 1;
    if (had_cmd || a->queue.version != version || a->state != before) dirty = 1;

    /* Teclado do PS5 fechado sem OK = cancelado. */
    if (a->ime_active) {
      if (SDL_IsScreenKeyboardShown(a->win)) a->ime_seen = 1;
      else if (a->ime_seen && act != ACT_TEXT_ENTER) {
        close_keyboard(a);
        dirty = 1;
      }
    }

    /* OPTIONS abre a fila de qualquer tela (exceto Config/Seletor/Sair). */
    if (act == ACT_OPTIONS && a->state != ST_QUEUE && a->state != ST_CONFIRM_EXIT &&
        a->state != ST_SETTINGS && a->state != ST_PICK_DIR) {
      open_queue(a);
      continue;
    }

    switch (a->state) {
      case ST_IDLE: on_idle(a, act); break;
      case ST_SEARCH:
        on_search(a, act);
        if (!a->search_yt && !a->library.scanning && library_count(&a->library) != a->result_library_count) {
          run_search(a);
          dirty = 1;
        }
        break;
      case ST_BROWSER: on_browser(a, act); break;
      case ST_SETTINGS: on_settings(a, act); break;
      case ST_PICK_DIR: on_pick_dir(a, act); break;
      case ST_QUEUE:
        if (queue_view_act(&a->queue, &a->queue_view, to_queue_action(act), 0)) close_queue(a);
        break;
      case ST_COUNTDOWN:
        on_countdown(a, act);
        if (a->state == ST_COUNTDOWN && (Sint32)(SDL_GetTicks() - a->countdown_end) >= 0)
          a->state = ST_PLAYING;
        break;
      case ST_CONFIRM_EXIT:
        if (act == ACT_CROSS) a->state = ST_EXIT;
        else if (act == ACT_CIRCLE) a->state = ST_IDLE;
        break;
      default:
        break;
    }

    int now_scanning = a->library.scanning;
    if (was_scanning && !now_scanning) dirty = 1;
    was_scanning = now_scanning;
    int animating = a->state == ST_COUNTDOWN || toast_visible(a) || a->toast[0] ||
                    ((a->state == ST_IDLE || a->state == ST_SEARCH || a->state == ST_SETTINGS) && now_scanning) ||
                    (a->state == ST_QUEUE && queue_view_has_toast(&a->queue_view));
    if (animating && SDL_GetTicks() - last_draw >= 250) {
      dirty = 1;
      if (!toast_visible(a)) a->toast[0] = '\0';
    }
  }

  printf("[app] fim\n");
  fflush(stdout);
  if (a->qr_surf) SDL_FreeSurface(a->qr_surf);
  ticker_free(&a->ticker);
  if (a->prepare_surf) SDL_FreeSurface(a->prepare_surf);
  server_stop(a->server);
  stop_tv_yt_search(a);
  clear_yt_thumbs(a);
  pthread_mutex_destroy(&a->yt_search_lock);
  yt_prefetch_stop(&a->yt_pre);
  net_http_global_cleanup();
  mixer_free(a->mixer);
  free(a->state_json);
  free(a->admin_json);
  free(a->results);
  library_free(&a->library);
  ui_free(&a->ui);
  SDL_DestroyWindow(a->win);
  SDL_Quit();
  sceSystemServiceLoadExec("exit", NULL);
  _exit(0);
}
