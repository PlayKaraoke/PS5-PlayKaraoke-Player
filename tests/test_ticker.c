#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ticker.h"

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { fails++; printf("FAIL: %s\n", msg); } else printf("ok   %s\n", msg); } while (0)

static int span_eq(const ticker_span_t *s, const char *txt, int bold) {
  return s->bold == bold && s->len == strlen(txt) && memcmp(s->text, txt, s->len) == 0;
}

int main(void) {
  ticker_span_t sp[16];
  int n;

  /* 1. Bold parser — plain text */
  n = ticker_parse_bold("Olá mundo", sp, 16);
  CHECK(n == 1 && span_eq(&sp[0], "Olá mundo", 0), "plain text -> single non-bold span");

  /* 2. Single-char bold */
  n = ticker_parse_bold("*a*", sp, 16);
  CHECK(n == 1 && span_eq(&sp[0], "a", 1), "single-char *a* becomes bold");

  /* 3. Multi-word UTF-8 bold */
  n = ticker_parse_bold("*Feliz Aniversário!*", sp, 16);
  CHECK(n == 1 && span_eq(&sp[0], "Feliz Aniversário!", 1), "multi-word UTF-8 bold");

  /* 4. Multiple bold spans interleaved */
  n = ticker_parse_bold("Oi *Ana* e *Bruno*!", sp, 16);
  CHECK(n == 5 && span_eq(&sp[0], "Oi ", 0) && span_eq(&sp[1], "Ana", 1) &&
        span_eq(&sp[2], " e ", 0) && span_eq(&sp[3], "Bruno", 1) && span_eq(&sp[4], "!", 0),
        "interleaved bold spans");

  /* 5. Spaced, empty, and unmatched asterisks stay literal */
  n = ticker_parse_bold("* not bold *", sp, 16);
  CHECK(n == 1 && span_eq(&sp[0], "* not bold *", 0), "spaced * not bold * stays literal");

  n = ticker_parse_bold("**", sp, 16);
  CHECK(n == 1 && span_eq(&sp[0], "**", 0), "empty ** stays literal");

  n = ticker_parse_bold("a *unclosed", sp, 16);
  CHECK(n == 1 && span_eq(&sp[0], "a *unclosed", 0), "unmatched * stays literal");

  n = ticker_parse_bold("*Atenção!* 100% *grátis*", sp, 16);
  CHECK(n == 3 && span_eq(&sp[0], "Atenção!", 1) && span_eq(&sp[1], " 100% ", 0) &&
        span_eq(&sp[2], "grátis", 1), "UTF-8 accents inside bold spans");

  /* 6. Output cap never overflows */
  n = ticker_parse_bold("Oi *Ana* e *Bruno*!", sp, 2);
  CHECK(n == 2 && span_eq(&sp[0], "Oi ", 0) && span_eq(&sp[1], "Ana", 1), "max_out cap respected");

  /* 7. 1080p metrics */
  int fpx = 0, bh = 0;
  ticker_metrics(0, &fpx, &bh);
  CHECK(fpx == 32 && bh == 52, "size 0 (small) -> 32/52");
  ticker_metrics(1, &fpx, &bh);
  CHECK(fpx == 48 && bh == 78, "size 1 (medium) -> 48/78");
  ticker_metrics(2, &fpx, &bh);
  CHECK(fpx == 64 && bh == 104, "size 2 (large) -> 64/104");
  ticker_metrics(3, &fpx, &bh);
  CHECK(fpx == 86 && bh == 138, "size 3 (xlarge) -> 86/138");
  ticker_metrics(-1, &fpx, &bh);
  CHECK(fpx == 32 && bh == 52, "size < 0 clamps to small");
  ticker_metrics(99, &fpx, &bh);
  CHECK(fpx == 86 && bh == 138, "size > 3 clamps to xlarge");

  /* 8. Scroll cycle & x position */
  double c1 = ticker_cycle_ms(1920, 1920, 1);
  double c5 = ticker_cycle_ms(1920, 1920, 5);
  double c10 = ticker_cycle_ms(1920, 1920, 10);
  CHECK(c1 > c5 && c5 > c10, "higher speed means shorter cycle");
  CHECK(ticker_cycle_ms(0, 1920, 10) >= 5000.0, "cycle duration floor >= 5000 ms");

  int x0 = ticker_scroll_x(0, 1000, 1920, 5);
  CHECK(x0 == 1920, "elapsed 0 starts at right edge (1920)");
  double cyc = ticker_cycle_ms(1000, 1920, 5);
  int xmid = ticker_scroll_x((uint32_t)(cyc * 0.5), 1000, 1920, 5);
  CHECK(abs(xmid - 460) <= 2, "halfway elapsed is at midpoint ((1920 - 1000)/2 = 460)");
  int xwrap = ticker_scroll_x((uint32_t)cyc + 1, 1000, 1920, 5);
  CHECK(xwrap >= 1915 && xwrap <= 1920, "wraps cleanly back to right edge after full cycle");

  /* 9. Upcoming formatter */
  const char *names[] = {"Ana", "Bruno", "Carla"};
  int pos[] = {2, 3, 4};
  char buf[128];
  ticker_format_upcoming(buf, sizeof buf, names, pos, 1);
  CHECK(strcmp(buf, "2 Ana") == 0, "format 1 upcoming singer with position");
  ticker_format_upcoming(buf, sizeof buf, names, pos, 3);
  CHECK(strcmp(buf, "2 Ana · 3 Bruno · 4 Carla") == 0, "format 3 upcoming singers with positions");
  ticker_format_upcoming(buf, sizeof buf, names, NULL, 2);
  CHECK(strcmp(buf, "Ana · Bruno") == 0, "format upcoming singers without positions");
  char tiny[10];
  ticker_format_upcoming(tiny, sizeof tiny, names, pos, 3);
  CHECK(strlen(tiny) < sizeof tiny && tiny[sizeof tiny - 1] == '\0', "tiny buffer stays NUL-terminated");

  printf("%d falha(s)\n", fails);
  return fails != 0;
}
