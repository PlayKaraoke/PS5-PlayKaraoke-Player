/* PlayKaraoke PS5 — biblioteca: índice e busca. Ver library.h. */

#include "library.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "songinfo.h"

#define INDEX_MAGIC "PKIDX1"
#define MAX_WORDS 8
#define MAX_WALK_DEPTH 16

/* ---------- Texto de busca ---------- */

/* U+00C0..U+00FF → letra sem acento (UTF-8: 0xC3 0x80..0xBF). */
static const char LATIN1_FOLD[] = "aaaaaaaceeeeiiiidnoooooxouuuuytsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

void library_fold(const char *in, char *out, size_t size) {
  size_t o = 0;
  for (const unsigned char *p = (const unsigned char *)in; *p && o + 1 < size; p++) {
    if (p[0] == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
      out[o++] = LATIN1_FOLD[p[1] - 0x80];
      p++;
    } else if ((p[0] == 0xCC && p[1] >= 0x80 && p[1] <= 0xBF) ||
               (p[0] == 0xCD && p[1] >= 0x80 && p[1] <= 0xAF)) {
      /* Marcas combinantes UTF-8 NFD (U+0300..U+036F), comuns em arquivos do macOS. */
      p++;
    } else {
      out[o++] = (char)tolower(*p);
    }
  }
  out[o] = '\0';
}

static void search_and_key_for(const char *path, char *text_out, size_t text_size,
                               char *key_out, size_t key_size) {
  const char *slash = strrchr(path, '/');
  songinfo_t info;
  songinfo_parse(slash ? slash + 1 : path, &info);
  char joined[700];
  snprintf(joined, sizeof joined, "%s %s %s", info.title, info.artist, info.code);
  library_fold(joined, text_out, text_size);
  if (key_out) {
    char raw_key[520];
    snprintf(raw_key, sizeof raw_key, "%s %s", info.artist[0] ? info.artist : info.title, info.title);
    library_fold(raw_key, key_out, key_size);
  }
}

/* ---------- Lista contígua de músicas ---------- */

typedef struct list {
  lib_entry_t *entries;
  int count, cap;
  char *blob;
  size_t blob_len, blob_cap;
  char *key_blob;
  size_t key_len, key_cap;
  uint32_t *key_offs;
  int sorted;
  int oom_logged;
} list_t;

static int buf_append(char **buf, size_t *len, size_t *cap, const char *s, size_t slen, uint32_t *out_off) {
  size_t need = *len + slen + 1;
  if (need > UINT32_MAX) return -1;
  if (need > *cap) {
    size_t ncap = *cap ? *cap * 2 : (1024 * 1024);
    while (ncap < need) {
      if (ncap > SIZE_MAX / 2) { ncap = need; break; }
      ncap *= 2;
    }
    char *nb = realloc(*buf, ncap);
    if (!nb) return -1;
    *buf = nb;
    *cap = ncap;
  }
  *out_off = (uint32_t)*len;
  memcpy(*buf + *len, s, slen + 1);
  *len = need;
  return 0;
}

static int list_add(list_t *l, const char *path) {
  if (l->count == l->cap) {
    int cap = l->cap ? l->cap * 2 : 4096;
    lib_entry_t *e = realloc(l->entries, (size_t)cap * sizeof *e);
    if (!e) goto oom;
    l->entries = e;
    uint32_t *ko = realloc(l->key_offs, (size_t)cap * sizeof *ko);
    if (!ko) goto oom;
    l->key_offs = ko;
    l->cap = cap;
  }
  char text[700], key[520];
  search_and_key_for(path, text, sizeof text, key, sizeof key);

  uint32_t path_off = 0, text_off = 0, key_off = 0;
  if (buf_append(&l->blob, &l->blob_len, &l->blob_cap, path, strlen(path), &path_off) != 0 ||
      buf_append(&l->blob, &l->blob_len, &l->blob_cap, text, strlen(text), &text_off) != 0 ||
      buf_append(&l->key_blob, &l->key_len, &l->key_cap, key, strlen(key), &key_off) != 0)
    goto oom;

  if (l->count > 0 && l->sorted) {
    const char *prev = l->key_blob + l->key_offs[l->count - 1];
    if (strcmp(prev, l->key_blob + key_off) > 0) l->sorted = 0;
  }
  l->entries[l->count].path_off = path_off;
  l->entries[l->count].text_off = text_off;
  l->key_offs[l->count] = key_off;
  l->count++;
  return 0;

oom:
  if (!l->oom_logged) {
    printf("[library] sem memoria ao indexar (parou em %d musicas)\n", l->count);
    l->oom_logged = 1;
  }
  return -1;
}

typedef struct sort_item {
  const char *key;
  int idx;
} sort_item_t;

static int compare_sort_items(const void *a, const void *b) {
  return strcmp(((const sort_item_t *)a)->key, ((const sort_item_t *)b)->key);
}

/* Ordena as entradas uma única vez (ao varrer ou carregar índice legado) e libera
 * as chaves temporárias; assim library_search() não aloca nada nem precisa ordenar. */
static void list_finalize_order(list_t *l) {
  if (!l->sorted && l->count > 1) {
    sort_item_t *items = malloc((size_t)l->count * sizeof *items);
    lib_entry_t *ordered = malloc((size_t)l->count * sizeof *ordered);
    if (items && ordered) {
      for (int i = 0; i < l->count; i++) {
        items[i].key = l->key_blob + l->key_offs[i];
        items[i].idx = i;
      }
      qsort(items, (size_t)l->count, sizeof *items, compare_sort_items);
      for (int i = 0; i < l->count; i++) ordered[i] = l->entries[items[i].idx];
      free(l->entries);
      l->entries = ordered;
      l->cap = l->count;
    } else {
      free(ordered);
    }
    free(items);
  }
  free(l->key_blob);
  free(l->key_offs);
  l->key_blob = NULL;
  l->key_offs = NULL;
  l->key_len = l->key_cap = 0;
}

static void list_free(list_t *l) {
  free(l->entries);
  free(l->blob);
  free(l->key_blob);
  free(l->key_offs);
  memset(l, 0, sizeof *l);
}

/* Troca o índice atual pela lista nova (a antiga é liberada). */
static void library_swap(library_t *lib, list_t *l) {
  pthread_mutex_lock(&lib->lock);
  lib_entry_t *old_entries = lib->entries;
  char *old_blob = lib->blob;
  lib->entries = l->entries;
  lib->blob = l->blob;
  lib->count = l->count;
  pthread_mutex_unlock(&lib->lock);
  free(old_entries);
  free(old_blob);
  free(l->key_blob);
  free(l->key_offs);
  memset(l, 0, sizeof *l);
}

void library_init(library_t *lib) {
  memset(lib, 0, sizeof *lib);
  pthread_mutex_init(&lib->lock, NULL);
}

void library_free(library_t *lib) {
  lib->cancel = 1;
  if (lib->thread_started) pthread_join(lib->thread, NULL);
  free(lib->entries);
  free(lib->blob);
  for (int i = 0; i < lib->root_count; i++) free(lib->roots[i]);
  free(lib->roots);
  pthread_mutex_destroy(&lib->lock);
  memset(lib, 0, sizeof *lib);
}

int library_count(library_t *lib) {
  pthread_mutex_lock(&lib->lock);
  int n = lib->count;
  pthread_mutex_unlock(&lib->lock);
  return n;
}

/* ---------- Arquivo do índice ---------- */

int library_load(library_t *lib, const char *index_file) {
  FILE *f = fopen(index_file, "r");
  if (!f) return 0;
  char line[1100];
  list_t l = {.sorted = 1};
  if (!fgets(line, sizeof line, f) || strncmp(line, INDEX_MAGIC, strlen(INDEX_MAGIC)) != 0) {
    fclose(f);
    return 0;
  }
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = '\0';
    if (line[0] && list_add(&l, line) != 0) break;
  }
  fclose(f);
  list_finalize_order(&l);
  int n = l.count;
  library_swap(lib, &l);
  return n;
}

static int save_index(const list_t *l, const char *index_file) {
  char tmp[600];
  snprintf(tmp, sizeof tmp, "%s.tmp", index_file);
  FILE *f = fopen(tmp, "w");
  if (!f) return -1;
  int ok = fprintf(f, "%s\n", INDEX_MAGIC) > 0;
  for (int i = 0; ok && i < l->count; i++)
    ok = fprintf(f, "%s\n", l->blob + l->entries[i].path_off) > 0;
  if (fclose(f) != 0) ok = 0;
  if (!ok || rename(tmp, index_file) != 0) {
    remove(tmp);
    return -1;
  }
  return 0;
}

/* ---------- Varredura iterativa (1 DIR* aberto por vez) ---------- */

static int is_song_name(const char *name) {
  size_t len = strlen(name);
  return len > 4 && (strcasecmp(name + len - 4, ".zip") == 0 || strcasecmp(name + len - 4, ".mp4") == 0);
}

typedef struct dir_frame {
  size_t off;
  int depth;
} dir_frame_t;

typedef struct dir_stack {
  dir_frame_t *items;
  int count, cap;
  char *buf;
  size_t len, cap_bytes;
} dir_stack_t;

static int dstack_push(dir_stack_t *st, const char *dir, int depth) {
  if (depth > MAX_WALK_DEPTH) return 0;
  if (st->count == st->cap) {
    int ncap = st->cap ? st->cap * 2 : 256;
    dir_frame_t *ni = realloc(st->items, (size_t)ncap * sizeof *ni);
    if (!ni) return -1;
    st->items = ni;
    st->cap = ncap;
  }
  size_t dlen = strlen(dir) + 1;
  if (st->len + dlen > st->cap_bytes) {
    size_t ncap = st->cap_bytes ? st->cap_bytes * 2 : (64 * 1024);
    while (ncap < st->len + dlen) ncap *= 2;
    char *nb = realloc(st->buf, ncap);
    if (!nb) return -1;
    st->buf = nb;
    st->cap_bytes = ncap;
  }
  st->items[st->count].off = st->len;
  st->items[st->count].depth = depth;
  memcpy(st->buf + st->len, dir, dlen);
  st->len += dlen;
  st->count++;
  return 0;
}

static void walk_root(library_t *lib, list_t *l, const char *root) {
  dir_stack_t st = {0};
  if (dstack_push(&st, root, 0) != 0) return;

  char cur_dir[1024], path[1024];
  while (!lib->cancel && st.count > 0) {
    dir_frame_t f = st.items[--st.count];
    snprintf(cur_dir, sizeof cur_dir, "%s", st.buf + f.off);
    st.len = f.off; /* pilha LIFO: reaproveita o espaço da string imediatamente */

    DIR *d = opendir(cur_dir);
    if (!d) {
      printf("[library] opendir falhou em %s (errno=%d)\n", cur_dir, errno);
      continue;
    }
    struct dirent *e;
    while (!lib->cancel && (e = readdir(d))) {
      const char *name = e->d_name;
      /* Ocultos, fantasmas "._x" do macOS e pastas de sistema. */
      if (name[0] == '.' || strcmp(name, "__MACOSX") == 0 || strncmp(name, "$RECYCLE", 8) == 0 ||
          strcmp(name, "System Volume Information") == 0)
        continue;
      int plen = snprintf(path, sizeof path, "%s/%s", cur_dir, name);
      if (plen < 0 || (size_t)plen >= sizeof path) continue;
      int is_dir = e->d_type == DT_DIR;
      if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK) {
        struct stat stbuf;
        if (stat(path, &stbuf) != 0) continue;
        is_dir = S_ISDIR(stbuf.st_mode);
      }
      if (is_dir) {
        dstack_push(&st, path, f.depth + 1);
      } else if (is_song_name(name) && list_add(l, path) == 0) {
        lib->scan_found = l->count;
      }
    }
    closedir(d);
  }
  free(st.items);
  free(st.buf);
}

static void *scan_thread(void *arg) {
  library_t *lib = arg;
  list_t l = {.sorted = 1};
  for (int i = 0; i < lib->root_count; i++) walk_root(lib, &l, lib->roots[i]);
  if (lib->cancel) {
    list_free(&l);
    lib->scanning = 0;
    return NULL;
  }
  list_finalize_order(&l);
  printf("[library] varredura: %d musicas\n", l.count);
  if (save_index(&l, lib->index_file) != 0) printf("[library] nao salvou %s\n", lib->index_file);
  library_swap(lib, &l);
  lib->scanning = 0;
  return NULL;
}

int library_scan_async(library_t *lib, const char *const *roots, int root_count, const char *index_file) {
  if (lib->scanning) return -1;
  if (lib->thread_started) {
    pthread_join(lib->thread, NULL);
    lib->thread_started = 0;
  }
  for (int i = 0; i < lib->root_count; i++) free(lib->roots[i]);
  free(lib->roots);
  lib->roots = calloc((size_t)(root_count ? root_count : 1), sizeof *lib->roots);
  if (!lib->roots) return -1;
  lib->root_count = 0;
  for (int i = 0; i < root_count; i++)
    if ((lib->roots[lib->root_count] = strdup(roots[i]))) lib->root_count++;
  snprintf(lib->index_file, sizeof lib->index_file, "%s", index_file);

  lib->scan_found = 0;
  lib->scanning = 1;
  if (pthread_create(&lib->thread, NULL, scan_thread, lib) != 0) {
    lib->scanning = 0;
    return -1;
  }
  lib->thread_started = 1;
  return 0;
}

/* ---------- Busca ---------- */

static int is_mp4(const char *path) {
  size_t len = strlen(path);
  return len > 4 && strcasecmp(path + len - 4, ".mp4") == 0;
}

int library_search(library_t *lib, const char *query, library_filter_t filter,
                   char (*out)[1024], int max, int *total) {
  if (total) *total = 0;
  char folded[512];
  library_fold(query, folded, sizeof folded);
  char *words[MAX_WORDS];
  int nwords = 0;
  for (char *tok = strtok(folded, " \t"); tok && nwords < MAX_WORDS; tok = strtok(NULL, " \t"))
    words[nwords++] = tok;

  int found = 0, copied = 0;
  pthread_mutex_lock(&lib->lock);
  for (int i = 0; i < lib->count; i++) {
    const char *path = lib->blob + lib->entries[i].path_off;
    if ((filter == LIBRARY_ONLY_CDG && is_mp4(path)) || (filter == LIBRARY_ONLY_MP4 && !is_mp4(path)))
      continue;
    const char *text = lib->blob + lib->entries[i].text_off;
    int ok = 1;
    for (int w = 0; w < nwords && ok; w++) ok = strstr(text, words[w]) != NULL;
    if (!ok) continue;
    if (copied < max) snprintf(out[copied++], 1024, "%s", path);
    found++;
  }
  pthread_mutex_unlock(&lib->lock);
  if (total) *total = found;
  return copied;
}

static int generic_dir_name(const char *name) {
  if (!name || !name[0]) return 1;
  return strncasecmp(name, "usb", 3) == 0 || strncasecmp(name, "ext", 3) == 0 ||
         strcasecmp(name, "mnt") == 0 || strcasecmp(name, "songs") == 0 ||
         strcasecmp(name, "test") == 0 || strcasecmp(name, "data") == 0 ||
         strcasecmp(name, "playkaraoke") == 0;
}

void library_version_label(const char *path, char *out, size_t size) {
  if (!out || size == 0) return;
  out[0] = '\0';
  if (!path || !path[0]) return;

  const char *slash = strrchr(path, '/');
  songinfo_t info;
  songinfo_parse(slash ? slash + 1 : path, &info);

  char folder[128] = "";
  if (slash && slash > path) {
    const char *p = slash - 1;
    while (p > path && *p != '/') p--;
    const char *start = (*p == '/') ? p + 1 : p;
    size_t flen = (size_t)(slash - start);
    if (flen > 0 && flen < sizeof folder) {
      memcpy(folder, start, flen);
      folder[flen] = '\0';
      if (generic_dir_name(folder)) folder[0] = '\0';
    }
  }

  if (info.code[0] && folder[0])
    snprintf(out, size, "%s \xC2\xB7 %s", info.code, folder);
  else if (info.code[0])
    snprintf(out, size, "%s", info.code);
  else if (folder[0])
    snprintf(out, size, "%s", folder);
  else {
    const char *base = slash ? slash + 1 : path;
    snprintf(out, size, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot) *dot = '\0';
  }
}

int library_search_grouped(library_t *lib, const char *query, library_filter_t filter,
                           library_group_t *out, int max_groups, int *total_groups) {
  if (total_groups) *total_groups = 0;
  if (!lib || !out || max_groups <= 0) return 0;

  char folded[512];
  library_fold(query, folded, sizeof folded);
  char *words[MAX_WORDS];
  int nwords = 0;
  for (char *tok = strtok(folded, " \t"); tok && nwords < MAX_WORDS; tok = strtok(NULL, " \t"))
    words[nwords++] = tok;

  int total = 0, copied = 0;
  char prev_key[520] = "";

  pthread_mutex_lock(&lib->lock);
  for (int i = 0; i < lib->count; i++) {
    const char *path = lib->blob + lib->entries[i].path_off;
    if ((filter == LIBRARY_ONLY_CDG && is_mp4(path)) || (filter == LIBRARY_ONLY_MP4 && !is_mp4(path)))
      continue;
    const char *text = lib->blob + lib->entries[i].text_off;
    int ok = 1;
    for (int w = 0; w < nwords && ok; w++) ok = strstr(text, words[w]) != NULL;
    if (!ok) continue;

    const char *slash = strrchr(path, '/');
    songinfo_t info;
    songinfo_parse(slash ? slash + 1 : path, &info);
    char raw_key[520], gkey[520];
    snprintf(raw_key, sizeof raw_key, "%s|%s", info.artist, info.title);
    library_fold(raw_key, gkey, sizeof gkey);

    if (total > 0 && strcmp(gkey, prev_key) == 0) {
      if (copied > 0 && total == copied) {
        library_group_t *g = &out[copied - 1];
        g->count++;
        if (g->stored < LIBRARY_MAX_VERSIONS)
          snprintf(g->paths[g->stored++], sizeof g->paths[0], "%s", path);
      }
      continue;
    }

    if (copied >= max_groups && nwords == 0) {
      /* Navegação sem consulta em 220k faixas: evita parsear o restante inteiro. */
      total += (lib->count - i);
      break;
    }

    total++;
    snprintf(prev_key, sizeof prev_key, "%s", gkey);
    if (copied < max_groups) {
      library_group_t *g = &out[copied++];
      snprintf(g->artist, sizeof g->artist, "%s", info.artist);
      snprintf(g->title, sizeof g->title, "%s", info.title);
      g->count = 1;
      g->stored = 1;
      snprintf(g->paths[0], sizeof g->paths[0], "%s", path);
    }
  }
  pthread_mutex_unlock(&lib->lock);

  if (total_groups) *total_groups = total;
  return copied;
}
