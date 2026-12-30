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

static int video_itag_rank(int itag) {
  switch (itag) {
    case 136: return 4; /* 720p H.264 MP4 (preferido) */
    case 135: return 3; /* 480p H.264 MP4 */
    case 134: return 2; /* 360p H.264 MP4 */
    case 137: return 1; /* 1080p H.264 MP4 */
    default: return 0;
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
      const char *mime = yyjson_get_str(mime_v);
      int itag = (int)yyjson_get_sint(itag_v);
      if (!url[0]) continue;

      if (strncmp(mime, "video/mp4", 9) == 0) {
        int r = video_itag_rank(itag);
        if (r > best_vr) {
          best_vr = r;
          snprintf(out->video_url, sizeof out->video_url, "%s", url);
          out->video_bytes = read_u64_field(f, "contentLength");
        }
      } else if (strncmp(mime, "audio/mp4", 9) == 0) {
        int r = audio_itag_rank(itag);
        if (r > best_ar) {
          best_ar = r;
          snprintf(out->audio_url, sizeof out->audio_url, "%s", url);
          out->audio_bytes = read_u64_field(f, "contentLength");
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
      const char *mime = yyjson_get_str(mime_v);
      int itag = itag_v ? (int)yyjson_get_sint(itag_v) : 0;
      if (!url[0] || strncmp(mime, "video/mp4", 9) != 0) continue;
      int r = (itag == 22) ? 3 : (itag == 18) ? 2 : 1;
      if (r > best_pr) {
        best_pr = r;
        out->is_progressive = 1;
        snprintf(out->video_url, sizeof out->video_url, "%s", url);
        out->audio_url[0] = '\0';
        out->video_bytes = read_u64_field(f, "contentLength");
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

void yt_cache_evict(const char *cache_dir, uint64_t max_bytes, const char *keep_id) {
  if (!cache_dir || !cache_dir[0]) return;
  DIR *d = opendir(cache_dir);
  if (!d) return;

  cache_item_t *items = NULL;
  int count = 0, cap = 0;
  uint64_t total = 0;
  char keep_name[32] = "";
  if (keep_id && keep_id[0]) snprintf(keep_name, sizeof keep_name, "%s.mp4", keep_id);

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
    items[count].keep = keep_name[0] && strcmp(de->d_name, keep_name) == 0;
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
