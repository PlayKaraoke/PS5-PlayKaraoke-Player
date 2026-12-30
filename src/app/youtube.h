/* PlayKaraoke PS5 — busca e cache local de karaokês do YouTube (InnerTube).
 *
 * Parte pura (query builder, parsers JSON com yyjson, validador yt:// e cache
 * LRU em disco) compila no host sem curl/FFmpeg com -DYT_PURE_ONLY. */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "i18n.h"

#define YT_MAX_RESULTS 20
#define YT_CACHE_MAX_BYTES (300ULL * 1024ULL * 1024ULL)

typedef struct yt_result {
  char video_id[12];
  char title[256];
  char channel[128];
  char duration[24];
  char path[512]; /* yt://<11-char-id>/<Canal> - <Título>.mp4 */
} yt_result_t;

typedef struct yt_streams {
  int is_progressive;
  char video_url[4096];
  char audio_url[4096];
  uint64_t video_bytes;
  uint64_t audio_bytes;
  char error[128];
} yt_streams_t;

/* Acrescenta " karaoke" se a consulta ainda não tiver karaoke/instrumental/playback. */
void yt_build_search_query(const char *in, char *out, size_t size);

int yt_valid_id(const char *id);
int yt_is_path(const char *path);
int yt_extract_id(const char *path, char id_out[12]);
int yt_make_path(const char *video_id, const char *channel, const char *title,
                 char *out, size_t size);

/* Parsers JSON InnerTube (usam vendor/yyjson). */
int yt_parse_search_json(const char *json, size_t len, yt_result_t *out, int max_out,
                         char *visitor_out, size_t visitor_size);
int yt_parse_player_json(const char *json, size_t len, yt_streams_t *out);

/* Limpeza de temporários (.part/.tmp) no boot e remoção LRU (.mp4) acima de max_bytes.
 * `keep_id` e `protect_id` (opcionais) nunca são removidos (ex.: próximo prefetch + faixa tocando). */
void yt_cache_clean_temps(const char *cache_dir);
void yt_cache_evict(const char *cache_dir, uint64_t max_bytes,
                    const char *keep_id, const char *protect_id);

#ifndef YT_PURE_ONLY
#include <pthread.h>

typedef enum {
  YT_PREFETCH_IDLE = 0,
  YT_PREFETCH_RUNNING,
  YT_PREFETCH_READY,
  YT_PREFETCH_FAILED,
} yt_prefetch_state_t;

typedef struct yt_prefetch {
  pthread_mutex_t lock;
  pthread_cond_t cond;
  pthread_t thread;
  int started;
  int stop_flag;

  char cache_dir[512];
  char want_id[12];
  lang_t want_lang;
  int has_job;

  char cur_id[12];
  char playing_id[12];
  int cancel_cur; /* acessado atomicamente (__atomic_load_n / __atomic_store_n) */
  yt_prefetch_state_t state;
  int pct;
  char mp4_path[512];
  char error[160];
} yt_prefetch_t;

/* Busca no YouTube via InnerTube /search (thread-safe). Devolve quantidade ou -1 em erro (-2 cancelado). */
int yt_search(const char *query, lang_t lang, yt_result_t *out, int max_out,
              char *err, size_t err_size);
int yt_search_cancellable(const char *query, lang_t lang, yt_result_t *out, int max_out,
                          int *cancel, char *err, size_t err_size);

/* Baixa a miniatura JPEG (mqdefault 320x180) em memória (chamador dá free em *out_buf). */
int yt_fetch_thumb(const char *video_id, unsigned char **out_buf, size_t *out_len, int *cancel);

/* Garante <cache_dir>/<video_id>.mp4 pronto em disco (cache hit ou download + remux). */
int yt_ensure_cached(const char *cache_dir, const char *video_id, const char *protect_id,
                     lang_t lang, char *out_mp4, size_t out_size,
                     int (*progress_cb)(void *ctx, int pct), void *ctx,
                     int *cancel, char *err, size_t err_size);

void yt_prefetch_start(yt_prefetch_t *p, const char *cache_dir);
void yt_prefetch_stop(yt_prefetch_t *p);
void yt_prefetch_set_playing(yt_prefetch_t *p, const char *video_id);
void yt_prefetch_request(yt_prefetch_t *p, const char *video_id, lang_t lang);
void yt_prefetch_cancel(yt_prefetch_t *p, const char *video_id);
yt_prefetch_state_t yt_prefetch_status(yt_prefetch_t *p, const char *video_id,
                                       int *pct, char *mp4_out, size_t mp4_size,
                                       char *err_out, size_t err_size);
#endif
