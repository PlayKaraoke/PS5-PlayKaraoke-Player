/* PlayKaraoke PS5 — servidor web para os celulares e /admin. Ver server.h. */

#include "server.h"
#include "i18n.h"
#include "config.h"
#include "jbuf.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <microhttpd.h>
#include <SDL.h>

#include "songinfo.h"
#include "youtube.h"

#define SEARCH_MAX 60
#define YT_MAX_INFLIGHT 2
#define CMD_TIMEOUT_SEC 3

struct server {
  struct MHD_Daemon *daemon;
  library_t *lib;
  const uint8_t *page;
  size_t page_size;
  void (*wake)(void *ctx);
  void *wake_ctx;

  pthread_mutex_t lock;
  pthread_cond_t cond;
  char *state;       /* último retrato público */
  char *admin_state; /* último retrato completo do /admin */
  char admin_pin[8];
  int youtube_mode;
  int yt_inflight;
  server_cmd_t *head, *tail;
};

/* ---------- JSON ---------- */

void json_append_string(char *out, size_t size, const char *text) {
  size_t o = strlen(out);
  jbuf_t j = {out, o, size};
  jbuf_str(&j, text);
}

void server_client_tag(const char *client, char out[9]) {
  uint32_t h = 2166136261u; /* FNV-1a */
  for (const unsigned char *p = (const unsigned char *)client; *p; p++) h = (h ^ *p) * 16777619u;
  snprintf(out, 9, "%08x", h);
}

/* ---------- Respostas ---------- */

static enum MHD_Result reply(struct MHD_Connection *conn, unsigned status, const char *type,
                             const void *data, size_t size, enum MHD_ResponseMemoryMode mode) {
  struct MHD_Response *r = MHD_create_response_from_buffer(size, (void *)data, mode);
  if (!r) return MHD_NO;
  MHD_add_response_header(r, MHD_HTTP_HEADER_CONTENT_TYPE, type);
  MHD_add_response_header(r, MHD_HTTP_HEADER_CACHE_CONTROL, "no-store");
  enum MHD_Result ret = MHD_queue_response(conn, status, r);
  MHD_destroy_response(r);
  return ret;
}

static enum MHD_Result reply_json(struct MHD_Connection *conn, unsigned status, const char *json) {
  char *copy = strdup(json);
  if (!copy) return MHD_NO;
  return reply(conn, status, "application/json; charset=utf-8", copy, strlen(copy), MHD_RESPMEM_MUST_FREE);
}

static const char *arg(struct MHD_Connection *conn, const char *name) {
  const char *v = MHD_lookup_connection_value(conn, MHD_GET_ARGUMENT_KIND, name);
  return v ? v : "";
}

static int check_pin(server_t *s, struct MHD_Connection *conn) {
  const char *pin = arg(conn, "pin");
  pthread_mutex_lock(&s->lock);
  int ok = s->admin_pin[0] && strcmp(pin, s->admin_pin) == 0;
  pthread_mutex_unlock(&s->lock);
  return ok;
}

static enum MHD_Result reply_unauthorized(struct MHD_Connection *conn) {
  return reply_json(conn, 401, TR("{\"error\":\"Incorrect PIN.\"}", "{\"error\":\"PIN incorreto.\"}"));
}

/* ---------- Rotas ---------- */

static enum MHD_Result handle_state(server_t *s, struct MHD_Connection *conn) {
  pthread_mutex_lock(&s->lock);
  char *copy = strdup(s->state ? s->state : "{}");
  pthread_mutex_unlock(&s->lock);
  if (!copy) return MHD_NO;
  return reply(conn, 200, "application/json; charset=utf-8", copy, strlen(copy), MHD_RESPMEM_MUST_FREE);
}

static enum MHD_Result handle_admin_state(server_t *s, struct MHD_Connection *conn) {
  if (!check_pin(s, conn)) return reply_unauthorized(conn);
  pthread_mutex_lock(&s->lock);
  char *copy = strdup(s->admin_state ? s->admin_state : "{}");
  pthread_mutex_unlock(&s->lock);
  if (!copy) return MHD_NO;
  return reply(conn, 200, "application/json; charset=utf-8", copy, strlen(copy), MHD_RESPMEM_MUST_FREE);
}

static enum MHD_Result handle_search(server_t *s, struct MHD_Connection *conn) {
  const char *q = arg(conn, "q");
  int f = atoi(arg(conn, "f"));
  if (f < 0 || f > 2) f = 0;
  library_group_t *groups = calloc(SEARCH_MAX, sizeof *groups);
  if (!groups) return MHD_NO;
  int total = 0;
  int n = library_search_grouped(s->lib, q, (library_filter_t)f, groups, SEARCH_MAX, &total);

  size_t total_vers = 0;
  for (int i = 0; i < n; i++) total_vers += (size_t)groups[i].stored;
  size_t size = 512 + (size_t)n * 1024 + total_vers * 1600;
  char *json = malloc(size);
  if (!json) {
    free(groups);
    return MHD_NO;
  }
  jbuf_t j;
  jbuf_init(&j, json, size);
  jbuf_printf(&j, "{\"total\":%d,\"scanning\":%s,\"results\":[", total,
              s->lib->scanning ? "true" : "false");
  for (int i = 0; i < n; i++) {
    const library_group_t *g = &groups[i];
    const char *first = g->paths[0];
    const char *slash = strrchr(first, '/');
    songinfo_t info;
    songinfo_parse(slash ? slash + 1 : first, &info);
    const char *fmt = songinfo_format_label(first);
    jbuf_raw(&j, i ? ",{\"path\":" : "{\"path\":");
    jbuf_str(&j, first);
    jbuf_raw(&j, ",\"artist\":");
    jbuf_str(&j, g->artist);
    jbuf_raw(&j, ",\"title\":");
    jbuf_str(&j, g->title);
    jbuf_raw(&j, ",\"code\":");
    jbuf_str(&j, info.code);
    jbuf_printf(&j, ",\"format\":\"%s\",\"count\":%d", fmt, g->count);
    if (g->stored > 1) {
      jbuf_raw(&j, ",\"versions\":[");
      for (int v = 0; v < g->stored; v++) {
        const char *vp = g->paths[v];
        const char *vsl = strrchr(vp, '/');
        songinfo_t vi;
        songinfo_parse(vsl ? vsl + 1 : vp, &vi);
        char vlbl[160];
        library_version_label(vp, vlbl, sizeof vlbl);
        jbuf_raw(&j, v ? ",{\"path\":" : "{\"path\":");
        jbuf_str(&j, vp);
        jbuf_raw(&j, ",\"code\":");
        jbuf_str(&j, vi.code);
        jbuf_raw(&j, ",\"label\":");
        jbuf_str(&j, vlbl);
        jbuf_printf(&j, ",\"format\":\"%s\"}", songinfo_format_label(vp));
      }
      jbuf_raw(&j, "]");
    }
    jbuf_raw(&j, "}");
  }
  jbuf_raw(&j, "]}");
  free(groups);
  return reply(conn, 200, "application/json; charset=utf-8", json, j.len, MHD_RESPMEM_MUST_FREE);
}

static enum MHD_Result handle_yt_search(server_t *s, struct MHD_Connection *conn) {
  pthread_mutex_lock(&s->lock);
  int mode = s->youtube_mode;
  pthread_mutex_unlock(&s->lock);

  if (mode <= 0)
    return reply_json(conn, 403, TR("{\"error\":\"YouTube search is disabled.\"}",
                                    "{\"error\":\"Busca no YouTube está desativada.\"}"));
  const char *pin = arg(conn, "pin");
  if (!pin[0])
    return reply_json(conn, 403, TR("{\"error\":\"YouTube search is Admin-only.\"}",
                                    "{\"error\":\"Busca no YouTube liberada só para o Admin.\"}"));
  if (!check_pin(s, conn)) return reply_unauthorized(conn);

  const char *q = arg(conn, "q");
  if (!q[0]) return reply_json(conn, 200, "{\"results\":[]}");

  pthread_mutex_lock(&s->lock);
  if (s->yt_inflight >= YT_MAX_INFLIGHT) {
    pthread_mutex_unlock(&s->lock);
    return reply_json(conn, 503, TR("{\"error\":\"Busy searching YouTube, try again.\"}",
                                    "{\"error\":\"Muitas buscas no YouTube agora, tente de novo.\"}"));
  }
  s->yt_inflight++;
  pthread_mutex_unlock(&s->lock);

  yt_result_t *res = calloc(YT_MAX_RESULTS, sizeof *res);
  char err[160] = "";
  int n = res ? yt_search(q, g_lang, res, YT_MAX_RESULTS, err, sizeof err) : -1;

  pthread_mutex_lock(&s->lock);
  s->yt_inflight--;
  pthread_mutex_unlock(&s->lock);

  if (!res) return MHD_NO;
  if (n < 0) {
    free(res);
    char body[256];
    jbuf_t j;
    jbuf_init(&j, body, sizeof body);
    jbuf_raw(&j, "{\"error\":");
    jbuf_str(&j, err[0] ? err : TR("YouTube search failed.", "Erro ao buscar no YouTube."));
    jbuf_raw(&j, "}");
    return reply_json(conn, 502, body);
  }

  size_t size = 256 + (size_t)n * 3072;
  char *json = malloc(size);
  if (!json) { free(res); return MHD_NO; }
  jbuf_t j;
  jbuf_init(&j, json, size);
  jbuf_raw(&j, "{\"results\":[");
  for (int i = 0; i < n; i++) {
    jbuf_raw(&j, i ? ",{\"id\":" : "{\"id\":");
    jbuf_str(&j, res[i].video_id);
    jbuf_raw(&j, ",\"path\":");
    jbuf_str(&j, res[i].path);
    jbuf_raw(&j, ",\"title\":");
    jbuf_str(&j, res[i].title);
    jbuf_raw(&j, ",\"artist\":");
    jbuf_str(&j, res[i].channel);
    jbuf_raw(&j, ",\"duration\":");
    jbuf_str(&j, res[i].duration);
    jbuf_raw(&j, ",\"format\":\"YOUTUBE\"}");
  }
  jbuf_raw(&j, "]}");
  free(res);
  return reply(conn, 200, "application/json; charset=utf-8", json, j.len, MHD_RESPMEM_MUST_FREE);
}

/* Entrega o comando ao app e espera a resposta (até CMD_TIMEOUT_SEC). */
static enum MHD_Result run_command(server_t *s, struct MHD_Connection *conn, server_cmd_t *cmd) {
  pthread_mutex_lock(&s->lock);
  if (s->tail) s->tail->next = cmd;
  else s->head = cmd;
  s->tail = cmd;
  pthread_mutex_unlock(&s->lock);
  if (s->wake) s->wake(s->wake_ctx);

  struct timespec until;
  clock_gettime(CLOCK_REALTIME, &until);
  until.tv_sec += CMD_TIMEOUT_SEC;
  pthread_mutex_lock(&s->lock);
  while (!cmd->done) {
    if (pthread_cond_timedwait(&s->cond, &s->lock, &until) == ETIMEDOUT) break;
  }
  if (!cmd->done) {
    cmd->abandoned = 1; /* o app libera quando terminar */
    pthread_mutex_unlock(&s->lock);
    return reply_json(conn, 503, "{\"error\":\"The PS5 is busy, try again.\"}");
  }
  pthread_mutex_unlock(&s->lock);
  enum MHD_Result r = reply_json(conn, (unsigned)cmd->status, cmd->body);
  free(cmd);
  return r;
}

static enum MHD_Result handle_command(server_t *s, struct MHD_Connection *conn, server_cmd_type_t type) {
  server_cmd_t *cmd = calloc(1, sizeof *cmd);
  if (!cmd) return MHD_NO;
  cmd->type = type;
  snprintf(cmd->client, sizeof cmd->client, "%s", arg(conn, "client"));
  snprintf(cmd->name, sizeof cmd->name, "%s", arg(conn, "name"));
  snprintf(cmd->path, sizeof cmd->path, "%s", arg(conn, "path"));
  cmd->song_id = atoi(arg(conn, "id"));
  cmd->semitones = atoi(arg(conn, "semitones"));
  if (!cmd->client[0]) {
    free(cmd);
    return reply_json(conn, 400, "{\"error\":\"Phone without an ID.\"}");
  }
  return run_command(s, conn, cmd);
}

static enum MHD_Result handle_admin_cmd(server_t *s, struct MHD_Connection *conn, server_cmd_type_t type) {
  if (!check_pin(s, conn)) return reply_unauthorized(conn);
  server_cmd_t *cmd = calloc(1, sizeof *cmd);
  if (!cmd) return MHD_NO;
  cmd->type = type;
  snprintf(cmd->name, sizeof cmd->name, "%s", arg(conn, "name"));
  snprintf(cmd->path, sizeof cmd->path, "%s", arg(conn, "path"));
  cmd->song_id = atoi(arg(conn, "id"));
  cmd->semitones = atoi(arg(conn, "semitones"));
  cmd->singer_id = atoi(arg(conn, "singer_id"));
  cmd->from = atoi(arg(conn, "from"));
  cmd->to = atoi(arg(conn, "to"));
  if (type == CMD_ADMIN_PLAYBACK) snprintf(cmd->arg_str, sizeof cmd->arg_str, "%s", arg(conn, "action"));
  else if (type == CMD_ADMIN_VOLUME) cmd->val = atoi(arg(conn, "value"));
  else if (type == CMD_ADMIN_AV_OFFSET) cmd->val = atoi(arg(conn, "ms"));
  else if (type == CMD_ADMIN_AWAY) cmd->val = atoi(arg(conn, "away"));
  else if (type == CMD_ADMIN_CONFIG) {
    snprintf(cmd->arg_str, sizeof cmd->arg_str, "%s", arg(conn, "k"));
    config_copy_utf8_clean(cmd->cfg_val, sizeof cmd->cfg_val, arg(conn, "v"));
  }
  return run_command(s, conn, cmd);
}

#ifdef PK_DEV_TOOLS
static enum MHD_Result handle_dev_input(struct MHD_Connection *conn) {
  static const struct { const char *name; SDL_GameControllerButton button; } keys[] = {
    {"cross", SDL_CONTROLLER_BUTTON_A},          {"circle", SDL_CONTROLLER_BUTTON_B},
    {"square", SDL_CONTROLLER_BUTTON_X},         {"triangle", SDL_CONTROLLER_BUTTON_Y},
    {"options", SDL_CONTROLLER_BUTTON_BACK},     {"touch", SDL_CONTROLLER_BUTTON_START},
    {"l1", SDL_CONTROLLER_BUTTON_LEFTSHOULDER},  {"r1", SDL_CONTROLLER_BUTTON_RIGHTSHOULDER},
    {"up", SDL_CONTROLLER_BUTTON_DPAD_UP},       {"down", SDL_CONTROLLER_BUTTON_DPAD_DOWN},
    {"left", SDL_CONTROLLER_BUTTON_DPAD_LEFT},   {"right", SDL_CONTROLLER_BUTTON_DPAD_RIGHT},
  };
  const char *k = arg(conn, "k"), *text = arg(conn, "text");
  SDL_Event e;
  if (text[0]) {
    SDL_zero(e);
    e.type = SDL_TEXTINPUT;
    snprintf(e.text.text, sizeof e.text.text, "%s", text);
    SDL_PushEvent(&e);
    SDL_zero(e);
    e.type = SDL_KEYDOWN;
    e.key.keysym.sym = SDLK_RETURN;
    SDL_PushEvent(&e);
    return reply_json(conn, 200, "{\"ok\":true}");
  }
  for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
    if (strcmp(k, keys[i].name) != 0) continue;
    SDL_zero(e);
    e.type = SDL_CONTROLLERBUTTONDOWN;
    e.cbutton.button = (Uint8)keys[i].button;
    SDL_PushEvent(&e);
    e.type = SDL_CONTROLLERBUTTONUP;
    SDL_PushEvent(&e);
    return reply_json(conn, 200, "{\"ok\":true}");
  }
  return reply_json(conn, 400, "{\"error\":\"unknown key\"}");
}
#endif

static enum MHD_Result on_request(void *cls, struct MHD_Connection *conn, const char *url,
                                  const char *method, const char *version, const char *upload_data,
                                  size_t *upload_data_size, void **req_cls) {
  (void)version;
  (void)upload_data;
  server_t *s = cls;
  static int marker;
  if (!*req_cls) {
    *req_cls = &marker;
    return MHD_YES;
  }
  if (*upload_data_size) {
    *upload_data_size = 0;
    return MHD_YES;
  }

  int is_get = strcmp(method, "GET") == 0, is_post = strcmp(method, "POST") == 0;
  if (is_get && (strcmp(url, "/") == 0 || strcmp(url, "/index.html") == 0 || strcmp(url, "/admin") == 0))
    return reply(conn, 200, "text/html; charset=utf-8", s->page, s->page_size, MHD_RESPMEM_PERSISTENT);
  if (is_get && strcmp(url, "/api/state") == 0) return handle_state(s, conn);
  if (is_get && strcmp(url, "/api/search") == 0) return handle_search(s, conn);
  if (is_get && strcmp(url, "/api/yt/search") == 0) return handle_yt_search(s, conn);
  if (is_get && strcmp(url, "/api/admin/state") == 0) return handle_admin_state(s, conn);
  if (is_post && strcmp(url, "/api/queue") == 0) return handle_command(s, conn, CMD_ADD);
  if (is_post && strcmp(url, "/api/cancel") == 0) return handle_command(s, conn, CMD_CANCEL);
  if (is_post && strcmp(url, "/api/pitch") == 0) return handle_command(s, conn, CMD_PITCH);
  if (is_post && strcmp(url, "/api/finish") == 0) return handle_command(s, conn, CMD_FINISH);
  if (is_post && strcmp(url, "/api/admin/playback") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_PLAYBACK);
  if (is_post && strcmp(url, "/api/admin/volume") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_VOLUME);
  if (is_post && strcmp(url, "/api/admin/pitch") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_PITCH);
  if (is_post && strcmp(url, "/api/admin/av_offset") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_AV_OFFSET);
  if (is_post && strcmp(url, "/api/admin/queue/move_singer") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_MOVE_SINGER);
  if (is_post && strcmp(url, "/api/admin/queue/move_song") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_MOVE_SONG);
  if (is_post && strcmp(url, "/api/admin/queue/remove_song") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_REMOVE_SONG);
  if (is_post && strcmp(url, "/api/admin/queue/remove_singer") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_REMOVE_SINGER);
  if (is_post && strcmp(url, "/api/admin/queue/away") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_AWAY);
  if (is_post && strcmp(url, "/api/admin/queue/add") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_ADD);
  if (is_post && strcmp(url, "/api/admin/config") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_CONFIG);
  if (is_post && strcmp(url, "/api/admin/rescan") == 0) return handle_admin_cmd(s, conn, CMD_ADMIN_RESCAN);
#ifdef PK_DEV_TOOLS
  if (is_post && strcmp(url, "/api/dev/input") == 0) return handle_dev_input(conn);
  if (is_post && strcmp(url, "/api/dev/shot") == 0) {
    server_cmd_t *cmd = calloc(1, sizeof *cmd);
    if (!cmd) return MHD_NO;
    cmd->type = CMD_SHOT;
    return run_command(s, conn, cmd);
  }
#endif
  return reply_json(conn, 404, "{\"error\":\"not_found\"}");
}

/* ---------- Ciclo de vida ---------- */

server_t *server_start(int port, library_t *lib, const uint8_t *page, size_t page_size,
                       void (*wake)(void *ctx), void *wake_ctx) {
  server_t *s = calloc(1, sizeof *s);
  if (!s) return NULL;
  s->lib = lib;
  s->page = page;
  s->page_size = page_size;
  s->wake = wake;
  s->wake_ctx = wake_ctx;
  snprintf(s->admin_pin, sizeof s->admin_pin, "1234");
  s->youtube_mode = 1;
  pthread_mutex_init(&s->lock, NULL);
  pthread_cond_init(&s->cond, NULL);
  s->daemon = MHD_start_daemon(MHD_USE_INTERNAL_POLLING_THREAD, (uint16_t)port, NULL, NULL,
                               on_request, s,
                               MHD_OPTION_THREAD_POOL_SIZE, (unsigned int)8,
                               MHD_OPTION_CONNECTION_LIMIT, (unsigned int)64,
                               MHD_OPTION_CONNECTION_TIMEOUT, (unsigned int)30,
                               MHD_OPTION_END);
  if (!s->daemon) {
    printf("[server] nao abriu a porta %d\n", port);
    server_stop(s);
    return NULL;
  }
  printf("[server] ouvindo na porta %d (pool 8 threads)\n", port);
  return s;
}

void server_stop(server_t *s) {
  if (!s) return;
  if (s->daemon) MHD_stop_daemon(s->daemon);
  for (server_cmd_t *c = s->head, *n; c; c = n) {
    n = c->next;
    free(c);
  }
  free(s->state);
  free(s->admin_state);
  pthread_cond_destroy(&s->cond);
  pthread_mutex_destroy(&s->lock);
  free(s);
}

void server_set_state(server_t *s, const char *json) {
  char *copy = strdup(json);
  if (!copy) return;
  pthread_mutex_lock(&s->lock);
  free(s->state);
  s->state = copy;
  pthread_mutex_unlock(&s->lock);
}

void server_set_admin_state(server_t *s, const char *json) {
  char *copy = strdup(json);
  if (!copy) return;
  pthread_mutex_lock(&s->lock);
  free(s->admin_state);
  s->admin_state = copy;
  pthread_mutex_unlock(&s->lock);
}

void server_set_admin_pin(server_t *s, const char *pin) {
  if (!s || !pin) return;
  pthread_mutex_lock(&s->lock);
  snprintf(s->admin_pin, sizeof s->admin_pin, "%s", pin);
  pthread_mutex_unlock(&s->lock);
}

void server_set_youtube_mode(server_t *s, int mode) {
  if (!s) return;
  pthread_mutex_lock(&s->lock);
  s->youtube_mode = mode ? 1 : 0;
  pthread_mutex_unlock(&s->lock);
}

server_cmd_t *server_take(server_t *s) {
  pthread_mutex_lock(&s->lock);
  server_cmd_t *list = s->head;
  s->head = s->tail = NULL;
  pthread_mutex_unlock(&s->lock);
  return list;
}

int server_pending(server_t *s) {
  pthread_mutex_lock(&s->lock);
  int pending = s->head != NULL;
  pthread_mutex_unlock(&s->lock);
  return pending;
}

void server_done(server_t *s, server_cmd_t *cmd) {
  pthread_mutex_lock(&s->lock);
  cmd->next = NULL;
  if (cmd->abandoned) {
    pthread_mutex_unlock(&s->lock);
    free(cmd);
    return;
  }
  cmd->done = 1;
  pthread_cond_broadcast(&s->cond);
  pthread_mutex_unlock(&s->lock);
}
