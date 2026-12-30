/* PlayKaraoke PS5 — servidor web para os celulares e painel /admin (libmicrohttpd).
 *
 * Roda na thread pool do libmicrohttpd e NÃO mexe na fila: os pedidos que
 * mudam algo viram comandos que o laço principal do app executa
 * (server_take / server_done), e o estado é um retrato JSON publicado pelo app. */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "library.h"

typedef enum {
  CMD_ADD,
  CMD_CANCEL,
  CMD_PITCH,
  CMD_FINISH,
  CMD_SHOT,
  CMD_ADMIN_PLAYBACK,
  CMD_ADMIN_VOLUME,
  CMD_ADMIN_PITCH,
  CMD_ADMIN_AV_OFFSET,
  CMD_ADMIN_MOVE_SINGER,
  CMD_ADMIN_MOVE_SONG,
  CMD_ADMIN_REMOVE_SONG,
  CMD_ADMIN_REMOVE_SINGER,
  CMD_ADMIN_AWAY,
  CMD_ADMIN_ADD,
  CMD_ADMIN_CONFIG,
  CMD_ADMIN_RESCAN,
} server_cmd_type_t;

typedef struct server_cmd {
  server_cmd_type_t type;
  char client[48];
  char name[64];
  char path[1024];
  int song_id;
  int semitones;
  int singer_id;
  int from, to;
  int val;
  char arg_str[32];
  char cfg_val[512];

  /* resposta, preenchida pelo app */
  int status;     /* HTTP: 200, 400, 401, 403, 409... */
  char body[512]; /* JSON */

  int done, abandoned;
  struct server_cmd *next;
} server_cmd_t;

typedef struct server server_t;

server_t *server_start(int port, library_t *lib, const uint8_t *page, size_t page_size,
                       void (*wake)(void *ctx), void *wake_ctx);
void server_stop(server_t *s);

void server_set_state(server_t *s, const char *json);
void server_set_admin_state(server_t *s, const char *json);
void server_set_admin_pin(server_t *s, const char *pin);
void server_set_youtube_mode(server_t *s, int mode);

server_cmd_t *server_take(server_t *s);
int server_pending(server_t *s);
void server_done(server_t *s, server_cmd_t *cmd);

void json_append_string(char *out, size_t size, const char *text);
void server_client_tag(const char *client, char out[9]);
