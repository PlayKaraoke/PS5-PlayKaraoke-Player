/* PlayKaraoke PS5 — informações da música pelo nome do arquivo. Ver songinfo.h. */

#include "songinfo.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define MAX_PARTS 8

static int is_ascii_alpha(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int is_ascii_digit(char c) {
  return c >= '0' && c <= '9';
}

static int is_code_sep(char c) {
  return c == '-' || c == '_' || c == ' ';
}

/* Prefixos de código das produtoras conhecidas (mesma lista do web player):
 * ^(SC|PLKM?|EJB[GV]|KVD?|ZOOM|RAF|SF|STG|SBI)[A-Z]{0,4}[-_ ]?[0-9]{1,7}([-_ ][0-9]{1,4})?[A-Z]?$
 * Sem regcomp/regfree por música para não travar nem fragmentar o heap em 200k+ arquivos. */
static int is_known_code(const char *s) {
  static const char *const PREFIXES[] = {
    "PLKM", "EJBG", "EJBV", "ZOOM", "PLK", "KVD", "RAF", "STG", "SBI", "SC", "KV", "SF"
  };
  const char *p = NULL;
  for (size_t i = 0; i < sizeof PREFIXES / sizeof PREFIXES[0]; i++) {
    size_t len = strlen(PREFIXES[i]);
    if (strncasecmp(s, PREFIXES[i], len) == 0) {
      p = s + len;
      break;
    }
  }
  if (!p) return 0;

  int extra = 0;
  while (extra < 4 && is_ascii_alpha(*p)) { p++; extra++; }
  if (is_code_sep(*p)) p++;

  int d1 = 0;
  while (d1 < 7 && is_ascii_digit(*p)) { p++; d1++; }
  if (d1 < 1) return 0;

  if (is_code_sep(*p)) {
    p++;
    int d2 = 0;
    while (d2 < 4 && is_ascii_digit(*p)) { p++; d2++; }
    if (d2 < 1) return 0;
  }
  if (is_ascii_alpha(*p)) p++;
  return *p == '\0';
}

/* Produtoras não listadas: ^[A-Za-z]{1,8}-?[0-9]{2,8}(-[0-9]{1,4})?$ */
static int is_generic_code(const char *s) {
  const char *p = s;
  int letters = 0;
  while (letters < 8 && is_ascii_alpha(*p)) { p++; letters++; }
  if (letters < 1) return 0;
  if (*p == '-') p++;

  int d1 = 0;
  while (d1 < 8 && is_ascii_digit(*p)) { p++; d1++; }
  if (d1 < 2) return 0;

  if (*p == '-') {
    p++;
    int d2 = 0;
    while (d2 < 4 && is_ascii_digit(*p)) { p++; d2++; }
    if (d2 < 1) return 0;
  }
  return *p == '\0';
}

static int looks_like_code(const char *s) { return is_known_code(s) || is_generic_code(s); }

static void trim(char *s) {
  size_t len = strlen(s);
  while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
  size_t start = 0;
  while (isspace((unsigned char)s[start])) start++;
  if (start) memmove(s, s + start, len - start + 1);
}

/* Divide em pedaços pelo separador " - " (espaços em volta do hífen). */
static int split_parts(const char *clean, char parts[MAX_PARTS][256]) {
  int count = 0;
  const char *start = clean;
  for (const char *p = clean; ; p++) {
    int at_end = *p == '\0';
    int is_sep = !at_end && *p == '-' && p > clean && isspace((unsigned char)p[-1]) &&
                 isspace((unsigned char)p[1]);
    if (!at_end && !is_sep) continue;
    if (count < MAX_PARTS) {
      size_t len = (size_t)(p - start);
      if (len > 255) len = 255;
      memcpy(parts[count], start, len);
      parts[count][len] = '\0';
      trim(parts[count]);
      if (parts[count][0]) count++;
    }
    if (at_end) break;
    start = p + 1;
  }
  return count;
}

/* Junta os pedaços [from, count) de volta com " - " (títulos com hífen). */
static void join_parts(char parts[MAX_PARTS][256], int from, int count, char *out, size_t size) {
  out[0] = '\0';
  for (int i = from; i < count; i++) {
    if (i > from) strncat(out, " - ", size - strlen(out) - 1);
    strncat(out, parts[i], size - strlen(out) - 1);
  }
}

void songinfo_parse(const char *filename, songinfo_t *out) {
  memset(out, 0, sizeof *out);

  char clean[512];
  snprintf(clean, sizeof clean, "%s", filename);
  size_t len = strlen(clean);
  if (len > 4 && (strcasecmp(clean + len - 4, ".zip") == 0 || strcasecmp(clean + len - 4, ".mp4") == 0))
    clean[len - 4] = '\0';
  trim(clean);

  char parts[MAX_PARTS][256];
  int count = split_parts(clean, parts);

  if (count >= 3 && looks_like_code(parts[0])) {
    snprintf(out->code, sizeof out->code, "%s", parts[0]);
    snprintf(out->artist, sizeof out->artist, "%s", parts[1]);
    join_parts(parts, 2, count, out->title, sizeof out->title);
  } else if (count == 2 && is_known_code(parts[0]) && !strchr(parts[0], ' ')) {
    /* "CÓDIGO - Música": só com prefixo conhecido e sem espaço no código,
     * para não confundir com "Artista 2000 - Música". */
    snprintf(out->code, sizeof out->code, "%s", parts[0]);
    snprintf(out->title, sizeof out->title, "%s", parts[1]);
  } else if (count >= 2) {
    snprintf(out->artist, sizeof out->artist, "%s", parts[0]);
    join_parts(parts, 1, count, out->title, sizeof out->title);
  } else {
    snprintf(out->title, sizeof out->title, "%s", clean[0] ? clean : filename);
  }
}

void songinfo_display(const songinfo_t *info, char *out, size_t size) {
  if (info->artist[0]) snprintf(out, size, "%s \xE2\x80\x93 %s", info->artist, info->title);
  else snprintf(out, size, "%s", info->title);
}

const char *songinfo_format_label(const char *path) {
  if (!path) return "CDG";
  if (strncmp(path, "yt://", 5) == 0) return "YOUTUBE";
  size_t len = strlen(path);
  if (len > 4 && strcasecmp(path + len - 4, ".mp4") == 0) return "MP4";
  return "CDG";
}
