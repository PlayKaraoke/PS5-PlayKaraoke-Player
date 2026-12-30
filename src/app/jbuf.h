/* PlayKaraoke PS5 — construtor de JSON O(N) sem realloc. */

#pragma once

#include <stddef.h>

typedef struct jbuf {
  char *buf;
  size_t len, cap;
} jbuf_t;

void jbuf_init(jbuf_t *j, char *buf, size_t cap);
void jbuf_raw(jbuf_t *j, const char *s);
void jbuf_printf(jbuf_t *j, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void jbuf_str(jbuf_t *j, const char *text);
