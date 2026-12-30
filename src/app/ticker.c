/* PlayKaraoke PS5 — barra rolante de avisos e próximos cantores. Ver ticker.h. */

#include "ticker.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

int ticker_parse_bold(const char *str, ticker_span_t *out, int max_out) {
  if (!str || !*str || !out || max_out <= 0) return 0;
  int n = 0;
  const char *plain_start = str;
  const char *p = str;

  while (*p && n < max_out) {
    if (*p == '*') {
      unsigned char next = (unsigned char)p[1];
      if (next && next != '*' && !isspace(next)) {
        const char *q = strchr(p + 1, '*');
        if (q && q > p + 1 && !isspace((unsigned char)q[-1])) {
          if (p > plain_start && n < max_out) {
            out[n].text = plain_start;
            out[n].len = (size_t)(p - plain_start);
            out[n].bold = 0;
            n++;
          }
          if (n < max_out) {
            out[n].text = p + 1;
            out[n].len = (size_t)(q - (p + 1));
            out[n].bold = 1;
            n++;
          }
          plain_start = q + 1;
          p = q + 1;
          continue;
        }
        if (q) {
          /* Nenhum '*' entre p+1 e q-1 pode fechar; testa se q abre um novo bloco. */
          p = q;
          continue;
        }
      }
    }
    p++;
  }

  if (*plain_start && n < max_out) {
    out[n].text = plain_start;
    out[n].len = strlen(plain_start);
    out[n].bold = 0;
    n++;
  }
  return n;
}

void ticker_metrics(int size_idx, int *font_px, int *bar_h) {
  static const int fonts[4] = {32, 48, 64, 86};
  static const int heights[4] = {52, 78, 104, 138};
  if (size_idx < 0) size_idx = 0;
  if (size_idx > 3) size_idx = 3;
  if (font_px) *font_px = fonts[size_idx];
  if (bar_h) *bar_h = heights[size_idx];
}

double ticker_cycle_ms(int strip_w, int screen_w, int speed) {
  if (screen_w < 1) screen_w = 1920;
  if (strip_w < 0) strip_w = 0;
  if (speed < 1) speed = 1;
  if (speed > 10) speed = 10;
  double px_s = (double)screen_w * (double)speed * 0.02;
  double dur_s = ((double)screen_w + (double)strip_w) / px_s;
  if (dur_s < 5.0) dur_s = 5.0;
  return dur_s * 1000.0;
}

int ticker_scroll_x(uint32_t elapsed_ms, int strip_w, int screen_w, int speed) {
  if (screen_w < 1) screen_w = 1920;
  if (strip_w < 0) strip_w = 0;
  double cyc = ticker_cycle_ms(strip_w, screen_w, speed);
  double t = fmod((double)elapsed_ms, cyc) / cyc;
  double total_dist = (double)screen_w + (double)strip_w;
  return (int)lround((double)screen_w - t * total_dist);
}

void ticker_format_upcoming(char *out, size_t size, const char *const *names,
                            const int *positions, int count) {
  if (!out || size == 0) return;
  out[0] = '\0';
  if (!names || count <= 0) return;
  size_t o = 0;
  for (int i = 0; i < count && o + 1 < size; i++) {
    if (!names[i] || !names[i][0]) continue;
    int w;
    if (positions && positions[i] > 0)
      w = snprintf(out + o, size - o, "%s%d %s", o ? " · " : "", positions[i], names[i]);
    else
      w = snprintf(out + o, size - o, "%s%s", o ? " · " : "", names[i]);
    if (w < 0) break;
    if ((size_t)w >= size - o) {
      o = size - 1;
      break;
    }
    o += (size_t)w;
  }
  out[size - 1] = '\0';
}
