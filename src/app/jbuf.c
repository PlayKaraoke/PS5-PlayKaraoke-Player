/* PlayKaraoke PS5 — construtor de JSON O(N). Ver jbuf.h. */

#include "jbuf.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void jbuf_init(jbuf_t *j, char *buf, size_t cap) {
  j->buf = buf;
  j->len = 0;
  j->cap = cap;
  if (cap > 0) buf[0] = '\0';
}

void jbuf_raw(jbuf_t *j, const char *s) {
  if (!s || j->cap == 0 || j->len + 1 >= j->cap) return;
  size_t slen = strlen(s);
  size_t avail = j->cap - 1 - j->len;
  if (slen > avail) slen = avail;
  memcpy(j->buf + j->len, s, slen);
  j->len += slen;
  j->buf[j->len] = '\0';
}

void jbuf_printf(jbuf_t *j, const char *fmt, ...) {
  if (j->cap == 0 || j->len + 1 >= j->cap) return;
  size_t avail = j->cap - j->len;
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(j->buf + j->len, avail, fmt, ap);
  va_end(ap);
  if (n <= 0) return;
  if ((size_t)n >= avail) j->len = j->cap - 1;
  else j->len += (size_t)n;
  j->buf[j->len] = '\0';
}

void jbuf_str(jbuf_t *j, const char *text) {
  if (j->cap == 0 || j->len + 2 >= j->cap) return;
  if (!text) text = "";
  j->buf[j->len++] = '"';
  for (const unsigned char *p = (const unsigned char *)text; *p && j->len + 8 < j->cap; p++) {
    switch (*p) {
      case '"': j->buf[j->len++] = '\\'; j->buf[j->len++] = '"'; break;
      case '\\': j->buf[j->len++] = '\\'; j->buf[j->len++] = '\\'; break;
      case '\n': j->buf[j->len++] = '\\'; j->buf[j->len++] = 'n'; break;
      case '\r': j->buf[j->len++] = '\\'; j->buf[j->len++] = 'r'; break;
      case '\t': j->buf[j->len++] = '\\'; j->buf[j->len++] = 't'; break;
      default:
        if (*p < 0x20) j->len += (size_t)snprintf(j->buf + j->len, j->cap - j->len, "\\u%04x", *p);
        else j->buf[j->len++] = (char)*p;
    }
  }
  if (j->len + 1 < j->cap) j->buf[j->len++] = '"';
  j->buf[j->len] = '\0';
}
