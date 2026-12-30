#include <stdio.h>
#include <string.h>
#include "jbuf.h"

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { fails++; printf("FAIL: %s\n", msg); } else printf("ok   %s\n", msg); } while (0)

int main(void) {
  char buf[256];
  jbuf_t j;
  jbuf_init(&j, buf, sizeof buf);
  jbuf_raw(&j, "{\"n\":");
  jbuf_printf(&j, "%d", 42);
  jbuf_raw(&j, ",\"s\":");
  jbuf_str(&j, "João \"DJ\" \\ \n\r\t\x07 É");
  jbuf_raw(&j, "}");

  const char *expected = "{\"n\":42,\"s\":\"João \\\"DJ\\\" \\\\ \\n\\r\\t\\u0007 É\"}";
  CHECK(strcmp(buf, expected) == 0, "builds escaped JSON with UTF-8");
  CHECK(j.len == strlen(buf), "tracks exact length without strlen");

  /* Truncation safety on tiny buffer */
  char tiny[12];
  memset(tiny, 'X', sizeof tiny);
  jbuf_init(&j, tiny, sizeof tiny);
  jbuf_str(&j, "0123456789abcdef");
  CHECK(j.len < sizeof tiny && tiny[j.len] == '\0', "tiny buffer stays NUL-terminated without overflow");

  jbuf_init(&j, tiny, sizeof tiny);
  jbuf_printf(&j, "{\"very_long_key\":%d}", 123456789);
  CHECK(j.len == sizeof tiny - 1 && tiny[sizeof tiny - 1] == '\0', "jbuf_printf clamps length on truncation");

  printf("%d falha(s)\n", fails);
  return fails != 0;
}
