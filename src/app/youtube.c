/* PlayKaraoke PS5 — YouTube InnerTube, remux MP4 e cache LRU. Ver youtube.h. */

#include "youtube.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "library.h"
#include "yyjson.h"

/* ---------- Consulta e validação de IDs/caminhos ---------- */

void yt_build_search_query(const char *in, char *out, size_t size) {
  if (!out || size == 0) return;
  out[0] = '\0';
  if (!in) return;
  while (*in && isspace((unsigned char)*in)) in++;
  size_t len = strlen(in);
  while (len > 0 && isspace((unsigned char)in[len - 1])) len--;
  if (len == 0) return;

  char trimmed[256];
  if (len >= sizeof trimmed) len = sizeof trimmed - 1;
  memcpy(trimmed, in, len);
  trimmed[len] = '\0';

  char folded[256];
  library_fold(trimmed, folded, sizeof folded);
  int has_kw = strstr(folded, "karaoke") != NULL ||
               strstr(folded, "instrumental") != NULL ||
               strstr(folded, "playback") != NULL;
  if (has_kw) snprintf(out, size, "%s", trimmed);
  else snprintf(out, size, "%s karaoke", trimmed);
}

int yt_valid_id(const char *id) {
  if (!id) return 0;
  for (int i = 0; i < 11; i++) {
    unsigned char c = (unsigned char)id[i];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') || c == '-' || c == '_'))
      return 0;
  }
  return id[11] == '\0';
}

int yt_is_path(const char *path) {
  if (!path || strncmp(path, "yt://", 5) != 0) return 0;
  if (strlen(path) < 17 || path[16] != '/') return 0;
  char id[12];
  memcpy(id, path + 5, 11);
  id[11] = '\0';
  if (!yt_valid_id(id)) return 0;
  if (strstr(path, "..") != NULL) return 0;
  return 1;
}

int yt_extract_id(const char *path, char id_out[12]) {
  if (!yt_is_path(path)) return 0;
  if (id_out) {
    memcpy(id_out, path + 5, 11);
    id_out[11] = '\0';
  }
  return 1;
}

static void sanitize_label(const char *src, char *dst, size_t size) {
  if (!dst || size == 0) return;
  size_t o = 0;
  int prev_space = 1;
  int prev_dot = 0;
  for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p && o + 1 < size; p++) {
    unsigned char c = *p;
    if (c < 0x20 || c == '/' || c == '\\') {
      if (!prev_space && o + 1 < size) dst[o++] = ' ';
      prev_space = 1;
      prev_dot = 0;
      continue;
    }
    if (c == '.') {
      if (prev_dot) continue; /* evita ".." */
      prev_dot = 1;
      prev_space = 0;
      dst[o++] = '.';
      continue;
    }
    prev_dot = 0;
    if (c == ' ') {
      if (prev_space) continue;
      prev_space = 1;
    } else {
      prev_space = 0;
    }
    dst[o++] = (char)c;
  }
  while (o > 0 && dst[o - 1] == ' ') o--;
  dst[o] = '\0';
}

int yt_make_path(const char *video_id, const char *channel, const char *title,
                 char *out, size_t size) {
  if (!yt_valid_id(video_id) || !out || size < 32) return -1;
  char ch[128], ti[256];
  sanitize_label(channel, ch, sizeof ch);
  sanitize_label(title, ti, sizeof ti);
  if (!ti[0]) snprintf(ti, sizeof ti, "%s", video_id);
  if (ch[0]) snprintf(out, size, "yt://%s/%s - %s.mp4", video_id, ch, ti);
  else snprintf(out, size, "yt://%s/%s.mp4", video_id, ti);
  return yt_is_path(out) ? 0 : -1;
}

/* ---------- Parsers JSON InnerTube (yyjson) ---------- */

static void read_yt_text(yyjson_val *obj, char *out, size_t size) {
  if (!out || size == 0) return;
  out[0] = '\0';
  if (!obj || !yyjson_is_obj(obj)) return;
  yyjson_val *simple = yyjson_obj_get(obj, "simpleText");
  if (simple && yyjson_is_str(simple)) {
    snprintf(out, size, "%s", yyjson_get_str(simple));
    return;
  }
  yyjson_val *runs = yyjson_obj_get(obj, "runs");
  if (runs && yyjson_is_arr(runs)) {
    size_t o = 0;
    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(runs, idx, max, item) {
      yyjson_val *t = yyjson_obj_get(item, "text");
      if (!t || !yyjson_is_str(t)) continue;
      const char *s = yyjson_get_str(t);
      size_t sl = yyjson_get_len(t);
      if (o + sl >= size) sl = size - 1 - o;
      if (sl > 0) {
        memcpy(out + o, s, sl);
        o += sl;
        out[o] = '\0';
      }
      if (o + 1 >= size) break;
    }
  }
}

static int is_ad_key(const char *key) {
  if (!key) return 0;
  return strcasestr(key, "adslot") != NULL ||
         strcasestr(key, "advideo") != NULL ||
         strcasestr(key, "promoted") != NULL ||
         strcasestr(key, "adplacement") != NULL ||
         strcasestr(key, "infeedad") != NULL;
}

typedef struct search_ctx {
  yt_result_t *out;
  int max_out;
  int count;
} search_ctx_t;

static void try_collect_video(yyjson_val *vr, search_ctx_t *ctx) {
  if (!vr || !yyjson_is_obj(vr) || ctx->count >= ctx->max_out) return;
  yyjson_val *vid_v = yyjson_obj_get(vr, "videoId");
  if (!vid_v || !yyjson_is_str(vid_v)) return;
  const char *vid = yyjson_get_str(vid_v);
  if (!yt_valid_id(vid)) return;

  for (int i = 0; i < ctx->count; i++)
    if (strcmp(ctx->out[i].video_id, vid) == 0) return;

  char dur[24] = "";
  read_yt_text(yyjson_obj_get(vr, "lengthText"), dur, sizeof dur);
  if (!dur[0]) return; /* pula lives/estreias sem duração */

  char title[256] = "";
  read_yt_text(yyjson_obj_get(vr, "title"), title, sizeof title);
  if (!title[0]) return;

  char channel[128] = "";
  read_yt_text(yyjson_obj_get(vr, "ownerText"), channel, sizeof channel);
  if (!channel[0]) read_yt_text(yyjson_obj_get(vr, "longBylineText"), channel, sizeof channel);
  if (!channel[0]) read_yt_text(yyjson_obj_get(vr, "shortBylineText"), channel, sizeof channel);

  yt_result_t *r = &ctx->out[ctx->count];
  memset(r, 0, sizeof *r);
  snprintf(r->video_id, sizeof r->video_id, "%s", vid);
  snprintf(r->title, sizeof r->title, "%s", title);
  snprintf(r->channel, sizeof r->channel, "%s", channel);
  snprintf(r->duration, sizeof r->duration, "%s", dur);
  if (yt_make_path(r->video_id, r->channel, r->title, r->path, sizeof r->path) == 0)
    ctx->count++;
}

static void walk_search(yyjson_val *val, search_ctx_t *ctx, int depth) {
  if (!val || ctx->count >= ctx->max_out || depth > 48) return;
  if (yyjson_is_obj(val)) {
    size_t idx, max;
    yyjson_val *k, *v;
    yyjson_obj_foreach(val, idx, max, k, v) {
      const char *ks = yyjson_get_str(k);
      if (is_ad_key(ks)) continue;
      if (ks && strcmp(ks, "videoRenderer") == 0) {
        try_collect_video(v, ctx);
        continue;
      }
      walk_search(v, ctx, depth + 1);
      if (ctx->count >= ctx->max_out) return;
    }
  } else if (yyjson_is_arr(val)) {
    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(val, idx, max, item) {
      walk_search(item, ctx, depth + 1);
      if (ctx->count >= ctx->max_out) return;
    }
  }
}

int yt_parse_search_json(const char *json, size_t len, yt_result_t *out, int max_out,
                         char *visitor_out, size_t visitor_size) {
  if (visitor_out && visitor_size > 0) visitor_out[0] = '\0';
  if (!json || len == 0 || !out || max_out <= 0) return -1;
  yyjson_doc *doc = yyjson_read(json, len, 0);
  if (!doc) return -1;
  yyjson_val *root = yyjson_doc_get_root(doc);

  yyjson_val *rc = yyjson_obj_get(root, "responseContext");
  yyjson_val *vd = rc ? yyjson_obj_get(rc, "visitorData") : NULL;
  if (visitor_out && visitor_size > 0 && vd && yyjson_is_str(vd))
    snprintf(visitor_out, visitor_size, "%s", yyjson_get_str(vd));

  search_ctx_t ctx = {out, max_out, 0};
  walk_search(root, &ctx, 0);
  yyjson_doc_free(doc);
  return ctx.count;
}

static uint64_t read_u64_field(yyjson_val *obj, const char *key) {
  yyjson_val *v = yyjson_obj_get(obj, key);
  if (!v) return 0;
  if (yyjson_is_str(v)) return strtoull(yyjson_get_str(v), NULL, 10);
  if (yyjson_is_uint(v)) return yyjson_get_uint(v);
  if (yyjson_is_sint(v) && yyjson_get_sint(v) > 0) return (uint64_t)yyjson_get_sint(v);
  return 0;
}

static uint64_t url_clen(const char *url) {
  if (!url) return 0;
  const char *p = strstr(url, "&clen=");
  if (!p) p = strstr(url, "?clen=");
  return p ? strtoull(p + 6, NULL, 10) : 0;
}

static int video_itag_rank(int itag) {
  switch (itag) {
    case 136: return 3; /* 720p H.264 MP4 (teto máximo) */
    case 135: return 2; /* 480p H.264 MP4 */
    case 134: return 1; /* 360p H.264 MP4 */
    default: return 0;  /* nunca baixa 1080p (137) */
  }
}

static int audio_itag_rank(int itag) {
  switch (itag) {
    case 140: return 2; /* AAC 128 kbps M4A (preferido) */
    case 139: return 1; /* AAC 48 kbps M4A */
    default: return 0;  /* exclui Opus/WebM (251) para manter remux MP4 100% padrão */
  }
}

int yt_parse_player_json(const char *json, size_t len, yt_streams_t *out) {
  if (!out) return -1;
  memset(out, 0, sizeof *out);
  if (!json || len == 0) {
    snprintf(out->error, sizeof out->error, "empty response");
    return -1;
  }
  yyjson_doc *doc = yyjson_read(json, len, 0);
  if (!doc) {
    snprintf(out->error, sizeof out->error, "invalid json");
    return -1;
  }
  yyjson_val *root = yyjson_doc_get_root(doc);
  yyjson_val *ps = yyjson_obj_get(root, "playabilityStatus");
  yyjson_val *st = ps ? yyjson_obj_get(ps, "status") : NULL;
  if (!st || !yyjson_is_str(st) || strcmp(yyjson_get_str(st), "OK") != 0) {
    yyjson_val *rs = ps ? yyjson_obj_get(ps, "reason") : NULL;
    snprintf(out->error, sizeof out->error, "%s",
             (rs && yyjson_is_str(rs)) ? yyjson_get_str(rs)
             : (st && yyjson_is_str(st)) ? yyjson_get_str(st) : "unplayable");
    yyjson_doc_free(doc);
    return -1;
  }

  yyjson_val *sd = yyjson_obj_get(root, "streamingData");
  if (!sd || !yyjson_is_obj(sd)) {
    snprintf(out->error, sizeof out->error, "no streamingData");
    yyjson_doc_free(doc);
    return -1;
  }

  int best_vr = 0, best_ar = 0;
  yyjson_val *afmts = yyjson_obj_get(sd, "adaptiveFormats");
  if (afmts && yyjson_is_arr(afmts)) {
    size_t idx, max;
    yyjson_val *f;
    yyjson_arr_foreach(afmts, idx, max, f) {
      yyjson_val *url_v = yyjson_obj_get(f, "url");
      yyjson_val *mime_v = yyjson_obj_get(f, "mimeType");
      yyjson_val *itag_v = yyjson_obj_get(f, "itag");
      if (!url_v || !yyjson_is_str(url_v) || !mime_v || !yyjson_is_str(mime_v) || !itag_v) continue;
      if (yyjson_obj_get(f, "signatureCipher")) continue;
      const char *url = yyjson_get_str(url_v);
      size_t url_len = yyjson_get_len(url_v);
      const char *mime = yyjson_get_str(mime_v);
      int itag = (int)yyjson_get_sint(itag_v);
      if (url_len == 0) continue;

      if (strncmp(mime, "video/mp4", 9) == 0) {
        if (url_len >= sizeof out->video_url) continue;
        int r = video_itag_rank(itag);
        if (r > best_vr) {
          best_vr = r;
          memcpy(out->video_url, url, url_len + 1);
          out->video_bytes = read_u64_field(f, "contentLength");
          if (!out->video_bytes) out->video_bytes = url_clen(url);
        }
      } else if (strncmp(mime, "audio/mp4", 9) == 0) {
        if (url_len >= sizeof out->audio_url) continue;
        int r = audio_itag_rank(itag);
        if (r > best_ar) {
          best_ar = r;
          memcpy(out->audio_url, url, url_len + 1);
          out->audio_bytes = read_u64_field(f, "contentLength");
          if (!out->audio_bytes) out->audio_bytes = url_clen(url);
        }
      }
    }
  }

  if (best_vr > 0 && best_ar > 0) {
    out->is_progressive = 0;
    yyjson_doc_free(doc);
    return 0;
  }

  /* Último fallback: MP4 progressivo muxado em formats[] (ex.: itag 22 ou 18). */
  int best_pr = 0;
  yyjson_val *fmts = yyjson_obj_get(sd, "formats");
  if (fmts && yyjson_is_arr(fmts)) {
    size_t idx, max;
    yyjson_val *f;
    yyjson_arr_foreach(fmts, idx, max, f) {
      yyjson_val *url_v = yyjson_obj_get(f, "url");
      yyjson_val *mime_v = yyjson_obj_get(f, "mimeType");
      yyjson_val *itag_v = yyjson_obj_get(f, "itag");
      if (!url_v || !yyjson_is_str(url_v) || !mime_v || !yyjson_is_str(mime_v)) continue;
      if (yyjson_obj_get(f, "signatureCipher")) continue;
      const char *url = yyjson_get_str(url_v);
      size_t url_len = yyjson_get_len(url_v);
      const char *mime = yyjson_get_str(mime_v);
      int itag = itag_v ? (int)yyjson_get_sint(itag_v) : 0;
      if (url_len == 0 || url_len >= sizeof out->video_url || strncmp(mime, "video/mp4", 9) != 0) continue;
      int r = (itag == 22) ? 3 : (itag == 18) ? 2 : 1;
      if (r > best_pr) {
        best_pr = r;
        out->is_progressive = 1;
        memcpy(out->video_url, url, url_len + 1);
        out->audio_url[0] = '\0';
        out->video_bytes = read_u64_field(f, "contentLength");
        if (!out->video_bytes) out->video_bytes = url_clen(url);
        out->audio_bytes = 0;
      }
    }
  }

  yyjson_doc_free(doc);
  if (best_pr > 0) return 0;
  snprintf(out->error, sizeof out->error, "no direct mp4 stream");
  return -1;
}

/* ---------- Cache LRU em disco ---------- */

static int ends_with(const char *s, const char *suf) {
  size_t sl = strlen(s), fl = strlen(suf);
  return sl >= fl && strcasecmp(s + sl - fl, suf) == 0;
}

void yt_cache_clean_temps(const char *cache_dir) {
  if (!cache_dir || !cache_dir[0]) return;
  DIR *d = opendir(cache_dir);
  if (!d) return;
  struct dirent *de;
  while ((de = readdir(d))) {
    if (de->d_name[0] == '.') continue;
    if (!ends_with(de->d_name, ".part") && !ends_with(de->d_name, ".tmp")) continue;
    char full[1024];
    snprintf(full, sizeof full, "%s/%s", cache_dir, de->d_name);
    unlink(full);
  }
  closedir(d);
}

typedef struct cache_item {
  char path[1024];
  uint64_t size;
  time_t mtime;
  int keep;
} cache_item_t;

static int cmp_cache_oldest(const void *a, const void *b) {
  const cache_item_t *ca = a, *cb = b;
  if (ca->mtime < cb->mtime) return -1;
  if (ca->mtime > cb->mtime) return 1;
  return strcmp(ca->path, cb->path);
}

void yt_cache_evict(const char *cache_dir, uint64_t max_bytes,
                    const char *keep_id, const char *protect_id) {
  if (!cache_dir || !cache_dir[0]) return;
  DIR *d = opendir(cache_dir);
  if (!d) return;

  cache_item_t *items = NULL;
  int count = 0, cap = 0;
  uint64_t total = 0;
  char keep_name[32] = "", prot_name[32] = "";
  if (keep_id && keep_id[0]) snprintf(keep_name, sizeof keep_name, "%s.mp4", keep_id);
  if (protect_id && protect_id[0]) snprintf(prot_name, sizeof prot_name, "%s.mp4", protect_id);

  struct dirent *de;
  while ((de = readdir(d))) {
    if (de->d_name[0] == '.' || !ends_with(de->d_name, ".mp4")) continue;
    char full[1024];
    snprintf(full, sizeof full, "%s/%s", cache_dir, de->d_name);
    struct stat st;
    if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
    if (count == cap) {
      int ncap = cap ? cap * 2 : 32;
      cache_item_t *ni = realloc(items, (size_t)ncap * sizeof *ni);
      if (!ni) break;
      items = ni;
      cap = ncap;
    }
    snprintf(items[count].path, sizeof items[count].path, "%s", full);
    items[count].size = (uint64_t)st.st_size;
    items[count].mtime = st.st_mtime;
    items[count].keep = (keep_name[0] && strcmp(de->d_name, keep_name) == 0) ||
                        (prot_name[0] && strcmp(de->d_name, prot_name) == 0);
    total += items[count].size;
    count++;
  }
  closedir(d);

  if (total > max_bytes && count > 0) {
    qsort(items, (size_t)count, sizeof *items, cmp_cache_oldest);
    for (int i = 0; i < count && total > max_bytes; i++) {
      if (items[i].keep) continue;
      if (unlink(items[i].path) == 0)
        total = total > items[i].size ? total - items[i].size : 0;
    }
  }
  free(items);
}

#ifndef YT_PURE_ONLY
#include <utime.h>
#include <libavformat/avformat.h>

#include "jbuf.h"
#include "net_http.h"

#define YT_BASE_URL "https://www.youtube.com/youtubei/v1/"
#define YT_API_KEY "?key=AIzaSyAO_FJ2SlqU8Q4STEHLGCilw_Y9_11qcW8"

#define YT_UA_WEB "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/25.lts.30.1034943-gold (unlike Gecko), Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)"
#define YT_UA_VISIONOS "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15"
#define YT_UA_IOS_PRODUCER "com.google.ios.youtubeproducer/0.147.945 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)"
#define YT_UA_SAMSUNG "Mozilla/5.0 (SMART-TV; Linux; Tizen 2.4.0) AppleWebKit/538.1 (KHTML, like Gecko) Version/2.4.0 TV Safari/538.1"
#define YT_UA_CHROME "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36"

static pthread_mutex_t g_yt_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_visitor_data[256] = "";

static void get_visitor(char *out, size_t size) {
  pthread_mutex_lock(&g_yt_lock);
  snprintf(out, size, "%s", g_visitor_data);
  pthread_mutex_unlock(&g_yt_lock);
}

static void set_visitor(const char *v) {
  if (!v || !v[0]) return;
  pthread_mutex_lock(&g_yt_lock);
  snprintf(g_visitor_data, sizeof g_visitor_data, "%s", v);
  pthread_mutex_unlock(&g_yt_lock);
}

static void remember_visitor_from_json(const char *json, size_t len) {
  if (!json || len == 0) return;
  yyjson_doc *doc = yyjson_read(json, len, 0);
  if (!doc) return;
  yyjson_val *rc = yyjson_obj_get(yyjson_doc_get_root(doc), "responseContext");
  yyjson_val *vd = rc ? yyjson_obj_get(rc, "visitorData") : NULL;
  if (vd && yyjson_is_str(vd)) set_visitor(yyjson_get_str(vd));
  yyjson_doc_free(doc);
}

static int yt_cancelled(int *cancel) {
  return cancel && __atomic_load_n(cancel, __ATOMIC_ACQUIRE) != 0;
}

int yt_search_cancellable(const char *query, lang_t lang, yt_result_t *out, int max_out,
                          int *cancel, char *err, size_t err_size) {
  if (err && err_size > 0) err[0] = '\0';
  if (yt_cancelled(cancel)) return -2;
  char qbuf[300];
  yt_build_search_query(query, qbuf, sizeof qbuf);
  if (!qbuf[0]) return 0;

  char visitor[256];
  get_visitor(visitor, sizeof visitor);

  char body[1536];
  jbuf_t j;
  jbuf_init(&j, body, sizeof body);
  jbuf_printf(&j,
              "{\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":\"2.20260623.01.00\","
              "\"hl\":\"%s\",\"gl\":\"BR\"",
              lang == LANG_PT ? "pt" : "en");
  if (visitor[0]) {
    jbuf_raw(&j, ",\"visitorData\":");
    jbuf_str(&j, visitor);
  }
  jbuf_raw(&j, "}},\"contentCheckOk\":true,\"racyCheckOk\":true,\"query\":");
  jbuf_str(&j, qbuf);
  jbuf_raw(&j, "}");

  const char *hdrs[] = {
    "Content-Type: application/json",
    "User-Agent: " YT_UA_WEB,
    "Cookie: SOCS=CAI",
    NULL,
  };

  char *resp = NULL;
  size_t rlen = 0;
  long status = 0;
  int rc = net_http_request("POST", YT_BASE_URL "search" YT_API_KEY, hdrs,
                            body, j.len, &resp, &rlen, &status, 4u << 20, 10, cancel);
  if (rc == -2) {
    free(resp);
    return -2;
  }
  if (rc != 0 || !resp) {
    free(resp);
    if (err && err_size > 0)
      snprintf(err, err_size, "%s",
               lang == LANG_PT ? "Não consegui acessar o YouTube. Verifique a internet."
                               : "Couldn't reach YouTube. Check the internet connection.");
    return -1;
  }

  char new_vis[256] = "";
  int n = yt_parse_search_json(resp, rlen, out, max_out, new_vis, sizeof new_vis);
  free(resp);
  if (new_vis[0]) set_visitor(new_vis);
  printf("[yt] search '%s' -> %d resultado(s) (vis=%zu)\n", qbuf, n, strlen(new_vis));
  if (n < 0) {
    if (err && err_size > 0)
      snprintf(err, err_size, "%s",
               lang == LANG_PT ? "Resposta inválida do YouTube." : "Invalid YouTube response.");
    return -1;
  }
  return n;
}

int yt_search(const char *query, lang_t lang, yt_result_t *out, int max_out,
              char *err, size_t err_size) {
  return yt_search_cancellable(query, lang, out, max_out, NULL, err, err_size);
}

int yt_fetch_thumb(const char *video_id, unsigned char **out_buf, size_t *out_len, int *cancel) {
  if (out_buf) *out_buf = NULL;
  if (out_len) *out_len = 0;
  if (!yt_valid_id(video_id) || !out_buf || !out_len) return -1;
  char url[128];
  snprintf(url, sizeof url, "https://i.ytimg.com/vi/%s/mqdefault.jpg", video_id);
  const char *hdrs[] = {"User-Agent: " YT_UA_CHROME, NULL};
  char *data = NULL;
  size_t len = 0;
  long status = 0;
  int rc = net_http_request("GET", url, hdrs, NULL, 0, &data, &len, &status, 256u << 10, 6, cancel);
  if (rc != 0 || !data || len == 0) {
    free(data);
    return rc == -2 ? -2 : -1;
  }
  *out_buf = (unsigned char *)data;
  *out_len = len;
  return 0;
}

static int ensure_visitor(lang_t lang, int *cancel) {
  if (yt_cancelled(cancel)) return -2;
  char v[256];
  get_visitor(v, sizeof v);
  if (v[0]) return 0;
  yt_result_t dummy[1];
  int rc = yt_search_cancellable("karaoke", lang, dummy, 1, cancel, NULL, 0);
  return rc == -2 ? -2 : 0;
}

typedef struct yt_client_profile {
  const char *name;
  const char *version;
  const char *ua;
  const char *extra_json;
} yt_client_profile_t;

/* Perfis validados no PS5 (mesmo padrão do ytps5-sponsorblock: visitorData no corpo JSON,
 * sem headers Origin / X-YouTube-Client-Name que disparam verificação de bot). */
static const yt_client_profile_t kPlayerProfiles[3] = {
  {
    "VISIONOS", "1.02", YT_UA_VISIONOS,
    "\"deviceMake\":\"Apple\",\"deviceModel\":\"RealityDevice17,1\","
    "\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\",\"userAgent\":\"" YT_UA_VISIONOS "\""
  },
  {
    "IOS_PRODUCER", "0.147.945", YT_UA_IOS_PRODUCER,
    "\"deviceMake\":\"Apple\",\"deviceModel\":\"iPhone16,2\","
    "\"osName\":\"iPhone\",\"osVersion\":\"18.3.2.22D82\",\"userAgent\":\"" YT_UA_IOS_PRODUCER "\""
  },
  {
    "TVHTML5", "5.20260707", YT_UA_SAMSUNG,
    "\"deviceMake\":\"Samsung\",\"deviceModel\":\"UKS9800\","
    "\"osName\":\"Tizen\",\"osVersion\":\"2.4.0\",\"userAgent\":\"" YT_UA_SAMSUNG "\""
  },
};

static int resolve_with_profile(const yt_client_profile_t *prof, const char *video_id,
                                lang_t lang, int *cancel, yt_streams_t *out) {
  if (yt_cancelled(cancel)) return -2;
  char visitor[256];
  get_visitor(visitor, sizeof visitor);

  char body[2048];
  jbuf_t j;
  jbuf_init(&j, body, sizeof body);
  jbuf_printf(&j,
              "{\"context\":{\"client\":{\"clientName\":\"%s\",\"clientVersion\":\"%s\","
              "\"hl\":\"%s\",\"gl\":\"BR\",%s",
              prof->name, prof->version, lang == LANG_PT ? "pt" : "en", prof->extra_json);
  if (visitor[0]) {
    jbuf_raw(&j, ",\"visitorData\":");
    jbuf_str(&j, visitor);
  }
  jbuf_printf(&j,
              "}},\"contentCheckOk\":true,\"racyCheckOk\":true,\"videoId\":\"%s\","
              "\"playbackContext\":{\"contentPlaybackContext\":{\"html5Preference\":\"HTML5_PREF_WANTS\"}}}",
              video_id);

  char h_ua[320];
  snprintf(h_ua, sizeof h_ua, "User-Agent: %s", prof->ua);
  const char *hdrs[] = {
    "Content-Type: application/json",
    h_ua,
    "Cookie: SOCS=CAI",
    NULL,
  };

  char *resp = NULL;
  size_t rlen = 0;
  long status = 0;
  int rc = net_http_request("POST", YT_BASE_URL "player" YT_API_KEY, hdrs,
                            body, j.len, &resp, &rlen, &status, 2u << 20, 12, cancel);
  if (rc == -2) {
    free(resp);
    return -2;
  }
  if (rc != 0 || !resp) {
    free(resp);
    snprintf(out->error, sizeof out->error, "http %ld", status);
    return -1;
  }
  remember_visitor_from_json(resp, rlen);
  int ok = yt_parse_player_json(resp, rlen, out);
  free(resp);
  printf("[yt] player %s %s (vis=%zu) -> %s\n", prof->name, video_id, strlen(visitor),
         ok == 0 ? "ok" : out->error);
  return ok;
}

typedef struct dl_prog {
  int (*cb)(void *ctx, int pct);
  void *ctx;
  int base_pct;
  int span_pct;
  uint64_t expected_bytes;
  int last_sent;
} dl_prog_t;

static int on_dl_progress(void *userdata, uint64_t got, uint64_t total) {
  dl_prog_t *p = userdata;
  if (!p->cb) return 0;
  uint64_t denom = total > 0 ? total : p->expected_bytes;
  int pct = p->base_pct;
  if (denom > 0) {
    uint64_t frac = (got * (uint64_t)p->span_pct) / denom;
    if (frac > (uint64_t)p->span_pct) frac = (uint64_t)p->span_pct;
    pct = p->base_pct + (int)frac;
  }
  if (pct != p->last_sent) {
    p->last_sent = pct;
    return p->cb(p->ctx, pct);
  }
  return 0;
}

static int find_stream(AVFormatContext *fmt, enum AVMediaType type) {
  for (unsigned i = 0; i < fmt->nb_streams; i++)
    if (fmt->streams[i]->codecpar->codec_type == type) return (int)i;
  return -1;
}

/* Remuxa vídeo H.264 MP4 + áudio AAC M4A num único .mp4 sem re-encodar,
 * intercalando leitura por DTS para manter uso de RAM mínimo. */
static int remux_mp4(const char *vpath, const char *apath, const char *outpath,
                     int *cancel) {
  AVFormatContext *vfmt = NULL, *afmt = NULL, *ofmt = NULL;
  AVPacket *vpkt = av_packet_alloc();
  AVPacket *apkt = av_packet_alloc();
  int ret = -1;

  if (!vpkt || !apkt) goto done;
  if (avformat_open_input(&vfmt, vpath, NULL, NULL) < 0 ||
      avformat_find_stream_info(vfmt, NULL) < 0) goto done;
  if (avformat_open_input(&afmt, apath, NULL, NULL) < 0 ||
      avformat_find_stream_info(afmt, NULL) < 0) goto done;

  int vidx = find_stream(vfmt, AVMEDIA_TYPE_VIDEO);
  int aidx = find_stream(afmt, AVMEDIA_TYPE_AUDIO);
  if (vidx < 0 || aidx < 0) goto done;

  if (avformat_alloc_output_context2(&ofmt, NULL, "mp4", outpath) < 0 || !ofmt) goto done;

  AVStream *vin = vfmt->streams[vidx];
  AVStream *ain = afmt->streams[aidx];
  AVStream *vout = avformat_new_stream(ofmt, NULL);
  AVStream *aout = avformat_new_stream(ofmt, NULL);
  if (!vout || !aout) goto done;
  if (avcodec_parameters_copy(vout->codecpar, vin->codecpar) < 0 ||
      avcodec_parameters_copy(aout->codecpar, ain->codecpar) < 0) goto done;
  vout->codecpar->codec_tag = 0;
  aout->codecpar->codec_tag = 0;
  vout->time_base = vin->time_base;
  aout->time_base = ain->time_base;

  if (avio_open(&ofmt->pb, outpath, AVIO_FLAG_WRITE) < 0) goto done;
  if (avformat_write_header(ofmt, NULL) < 0) goto done;

  int have_v = 0, have_a = 0, v_eof = 0, a_eof = 0;
  int writes = 0;
  while (1) {
    if (yt_cancelled(cancel)) { ret = -2; goto done; }
    while (!have_v && !v_eof) {
      int rr = av_read_frame(vfmt, vpkt);
      if (rr == AVERROR_EOF) { v_eof = 1; break; }
      if (rr < 0) goto done;
      if (vpkt->stream_index == vidx) have_v = 1;
      else av_packet_unref(vpkt);
    }
    while (!have_a && !a_eof) {
      int rr = av_read_frame(afmt, apkt);
      if (rr == AVERROR_EOF) { a_eof = 1; break; }
      if (rr < 0) goto done;
      if (apkt->stream_index == aidx) have_a = 1;
      else av_packet_unref(apkt);
    }
    if (!have_v && !have_a) break;

    int pick_v = 0;
    if (have_v && !have_a) {
      pick_v = 1;
    } else if (have_v && have_a) {
      int64_t vt = vpkt->dts != AV_NOPTS_VALUE ? vpkt->dts : (vpkt->pts != AV_NOPTS_VALUE ? vpkt->pts : 0);
      int64_t at = apkt->dts != AV_NOPTS_VALUE ? apkt->dts : (apkt->pts != AV_NOPTS_VALUE ? apkt->pts : 0);
      pick_v = av_compare_ts(vt, vin->time_base, at, ain->time_base) <= 0;
    }

    AVPacket *p = pick_v ? vpkt : apkt;
    AVStream *sin = pick_v ? vin : ain;
    AVStream *sout = pick_v ? vout : aout;
    av_packet_rescale_ts(p, sin->time_base, sout->time_base);
    p->stream_index = sout->index;
    p->pos = -1;
    int werr = av_interleaved_write_frame(ofmt, p);
    av_packet_unref(p);
    if (pick_v) have_v = 0; else have_a = 0;
    if (werr < 0) goto done;
    writes++;
  }

  if (writes > 0 && av_write_trailer(ofmt) >= 0) {
    if (avio_closep(&ofmt->pb) >= 0) ret = 0;
  }

done:
  if (vpkt) av_packet_free(&vpkt);
  if (apkt) av_packet_free(&apkt);
  if (ofmt) {
    if (ofmt->pb) (void)avio_closep(&ofmt->pb);
    avformat_free_context(ofmt);
  }
  if (afmt) avformat_close_input(&afmt);
  if (vfmt) avformat_close_input(&vfmt);
  if (ret != 0) unlink(outpath);
  return ret;
}

int yt_ensure_cached(const char *cache_dir, const char *video_id, const char *protect_id,
                     lang_t lang, char *out_mp4, size_t out_size,
                     int (*progress_cb)(void *ctx, int pct), void *ctx,
                     int *cancel, char *err, size_t err_size) {
  if (err && err_size > 0) err[0] = '\0';
  if (!cache_dir || !yt_valid_id(video_id) || !out_mp4 || out_size == 0) return -1;

  char final_path[512];
  snprintf(final_path, sizeof final_path, "%s/%s.mp4", cache_dir, video_id);
  struct stat st;
  if (stat(final_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
    utime(final_path, NULL); /* atualiza mtime para o LRU */
    snprintf(out_mp4, out_size, "%s", final_path);
    if (progress_cb) (void)progress_cb(ctx, 100);
    return 0;
  }

  mkdir(cache_dir, 0755);
  yt_cache_evict(cache_dir, YT_CACHE_MAX_BYTES, video_id, protect_id);
  if (ensure_visitor(lang, cancel) == -2) return -2;

  char vpart[540], apart[540], tmp_mp4[540];
  snprintf(vpart, sizeof vpart, "%s/%s.v.part", cache_dir, video_id);
  snprintf(apart, sizeof apart, "%s/%s.a.part", cache_dir, video_id);
  snprintf(tmp_mp4, sizeof tmp_mp4, "%s/%s.mp4.tmp", cache_dir, video_id);

  for (int attempt = 0; attempt < 3; attempt++) {
    if (yt_cancelled(cancel)) return -2;
    const yt_client_profile_t *prof = &kPlayerProfiles[attempt];
    yt_streams_t streams;
    int rrc0 = resolve_with_profile(prof, video_id, lang, cancel, &streams);
    if (rrc0 == -2) return -2;
    if (rrc0 != 0) continue;

    char h_ua[320];
    snprintf(h_ua, sizeof h_ua, "User-Agent: %s", prof->ua);
    const char *dl_hdrs[] = {h_ua, NULL};
    long http_code = 0;

    if (streams.is_progressive) {
      dl_prog_t dp = {progress_cb, ctx, 0, 99, streams.video_bytes, -1};
      int drc = net_http_download_file(streams.video_url, dl_hdrs, tmp_mp4,
                                       streams.video_bytes,
                                       on_dl_progress, &dp, cancel, &http_code);
      if (drc == -2) return -2;
      if (drc == 0) {
        if (rename(tmp_mp4, final_path) == 0) {
          snprintf(out_mp4, out_size, "%s", final_path);
          if (progress_cb) (void)progress_cb(ctx, 100);
          return 0;
        }
        unlink(tmp_mp4);
      }
      continue;
    }

    /* Baixa vídeo H.264 (0..65%) + áudio AAC (65..95%) em blocos Range de 4 MB e remuxa (97..100%). */
    dl_prog_t dpv = {progress_cb, ctx, 0, 65, streams.video_bytes, -1};
    int vrc = net_http_download_file(streams.video_url, dl_hdrs, vpart,
                                     streams.video_bytes,
                                     on_dl_progress, &dpv, cancel, &http_code);
    if (vrc == -2) { unlink(vpart); return -2; }
    if (vrc != 0) { unlink(vpart); continue; }

    dl_prog_t dpa = {progress_cb, ctx, 65, 30, streams.audio_bytes, -1};
    int arc = net_http_download_file(streams.audio_url, dl_hdrs, apart,
                                     streams.audio_bytes,
                                     on_dl_progress, &dpa, cancel, &http_code);
    if (arc == -2) { unlink(vpart); unlink(apart); return -2; }
    if (arc != 0) { unlink(vpart); unlink(apart); continue; }

    if (progress_cb) (void)progress_cb(ctx, 97);
    int rrc = remux_mp4(vpart, apart, tmp_mp4, cancel);
    unlink(vpart);
    unlink(apart);
    if (rrc == -2) return -2;
    if (rrc == 0) {
      if (rename(tmp_mp4, final_path) == 0) {
        snprintf(out_mp4, out_size, "%s", final_path);
        if (progress_cb) (void)progress_cb(ctx, 100);
        return 0;
      }
      unlink(tmp_mp4);
    }
  }

  if (err && err_size > 0)
    snprintf(err, err_size, "%s",
             lang == LANG_PT ? "Não consegui baixar esse vídeo do YouTube."
                             : "Couldn't download this YouTube video.");
  return -1;
}

/* ---------- Prefetcher em segundo plano ---------- */

static int prefetch_prog_cb(void *ctx, int pct) {
  yt_prefetch_t *p = ctx;
  pthread_mutex_lock(&p->lock);
  if (pct > p->pct) p->pct = pct;
  int stop = __atomic_load_n(&p->cancel_cur, __ATOMIC_ACQUIRE) || p->stop_flag;
  pthread_mutex_unlock(&p->lock);
  return stop ? 1 : 0;
}

static void *prefetch_worker(void *arg) {
  yt_prefetch_t *p = arg;
  for (;;) {
    pthread_mutex_lock(&p->lock);
    while (!p->stop_flag && !p->has_job)
      pthread_cond_wait(&p->cond, &p->lock);
    if (p->stop_flag) {
      pthread_mutex_unlock(&p->lock);
      break;
    }
    char id[12], prot[12];
    snprintf(id, sizeof id, "%s", p->want_id);
    snprintf(prot, sizeof prot, "%s", p->playing_id);
    lang_t lang = p->want_lang;
    p->has_job = 0;
    snprintf(p->cur_id, sizeof p->cur_id, "%s", id);
    __atomic_store_n(&p->cancel_cur, 0, __ATOMIC_RELEASE);
    p->state = YT_PREFETCH_RUNNING;
    p->pct = 0;
    p->mp4_path[0] = '\0';
    p->error[0] = '\0';
    pthread_mutex_unlock(&p->lock);

    char mp4[512] = "", err[160] = "";
    int rc = yt_ensure_cached(p->cache_dir, id, prot[0] ? prot : NULL, lang, mp4, sizeof mp4,
                              prefetch_prog_cb, p, &p->cancel_cur, err, sizeof err);

    pthread_mutex_lock(&p->lock);
    if (strcmp(p->cur_id, id) == 0) {
      if (rc == 0) {
        p->state = YT_PREFETCH_READY;
        p->pct = 100;
        snprintf(p->mp4_path, sizeof p->mp4_path, "%s", mp4);
      } else if (rc == -2 || __atomic_load_n(&p->cancel_cur, __ATOMIC_ACQUIRE)) {
        p->state = YT_PREFETCH_IDLE;
        p->cur_id[0] = '\0';
      } else {
        p->state = YT_PREFETCH_FAILED;
        snprintf(p->error, sizeof p->error, "%s", err);
      }
    }
    pthread_mutex_unlock(&p->lock);
  }
  return NULL;
}

void yt_prefetch_start(yt_prefetch_t *p, const char *cache_dir) {
  memset(p, 0, sizeof *p);
  pthread_mutex_init(&p->lock, NULL);
  pthread_cond_init(&p->cond, NULL);
  snprintf(p->cache_dir, sizeof p->cache_dir, "%s", cache_dir ? cache_dir : "");
  if (pthread_create(&p->thread, NULL, prefetch_worker, p) == 0) p->started = 1;
}

void yt_prefetch_stop(yt_prefetch_t *p) {
  if (!p) return;
  if (p->started) {
    pthread_mutex_lock(&p->lock);
    p->stop_flag = 1;
    __atomic_store_n(&p->cancel_cur, 1, __ATOMIC_RELEASE);
    pthread_cond_signal(&p->cond);
    pthread_mutex_unlock(&p->lock);
    pthread_join(p->thread, NULL);
    p->started = 0;
  }
  pthread_cond_destroy(&p->cond);
  pthread_mutex_destroy(&p->lock);
}

void yt_prefetch_set_playing(yt_prefetch_t *p, const char *video_id) {
  if (!p || !p->started) return;
  pthread_mutex_lock(&p->lock);
  if (video_id && yt_valid_id(video_id))
    snprintf(p->playing_id, sizeof p->playing_id, "%s", video_id);
  else
    p->playing_id[0] = '\0';
  pthread_mutex_unlock(&p->lock);
}

void yt_prefetch_request(yt_prefetch_t *p, const char *video_id, lang_t lang) {
  if (!p || !p->started || !yt_valid_id(video_id)) return;
  pthread_mutex_lock(&p->lock);
  if (strcmp(p->cur_id, video_id) == 0 &&
      (p->state == YT_PREFETCH_READY ||
       (p->state == YT_PREFETCH_RUNNING &&
        !__atomic_load_n(&p->cancel_cur, __ATOMIC_ACQUIRE) && !p->has_job))) {
    pthread_mutex_unlock(&p->lock);
    return;
  }
  if (p->has_job && strcmp(p->want_id, video_id) == 0) {
    pthread_mutex_unlock(&p->lock);
    return;
  }
  snprintf(p->want_id, sizeof p->want_id, "%s", video_id);
  p->want_lang = lang;
  p->has_job = 1;
  if (strcmp(p->cur_id, video_id) == 0 && p->state == YT_PREFETCH_FAILED) {
    p->cur_id[0] = '\0';
    p->state = YT_PREFETCH_IDLE;
  } else if (p->state == YT_PREFETCH_RUNNING && strcmp(p->cur_id, video_id) != 0) {
    __atomic_store_n(&p->cancel_cur, 1, __ATOMIC_RELEASE);
  }
  pthread_cond_signal(&p->cond);
  pthread_mutex_unlock(&p->lock);
}

void yt_prefetch_cancel(yt_prefetch_t *p, const char *video_id) {
  if (!p || !p->started) return;
  pthread_mutex_lock(&p->lock);
  if (!video_id || strcmp(p->cur_id, video_id) == 0)
    __atomic_store_n(&p->cancel_cur, 1, __ATOMIC_RELEASE);
  if (!video_id || strcmp(p->want_id, video_id) == 0) {
    p->has_job = 0;
    p->want_id[0] = '\0';
  }
  pthread_mutex_unlock(&p->lock);
}

yt_prefetch_state_t yt_prefetch_status(yt_prefetch_t *p, const char *video_id,
                                       int *pct, char *mp4_out, size_t mp4_size,
                                       char *err_out, size_t err_size) {
  if (pct) *pct = 0;
  if (mp4_out && mp4_size) mp4_out[0] = '\0';
  if (err_out && err_size) err_out[0] = '\0';
  if (!p || !yt_valid_id(video_id)) return YT_PREFETCH_IDLE;

  pthread_mutex_lock(&p->lock);
  yt_prefetch_state_t st = YT_PREFETCH_IDLE;
  if (strcmp(p->cur_id, video_id) == 0) {
    st = p->state;
    if (pct) *pct = p->pct;
    if (mp4_out && mp4_size && st == YT_PREFETCH_READY)
      snprintf(mp4_out, mp4_size, "%s", p->mp4_path);
    if (err_out && err_size && st == YT_PREFETCH_FAILED)
      snprintf(err_out, err_size, "%s", p->error);
  } else if (p->has_job && strcmp(p->want_id, video_id) == 0) {
    st = YT_PREFETCH_RUNNING;
  }
  pthread_mutex_unlock(&p->lock);
  return st;
}
#endif
