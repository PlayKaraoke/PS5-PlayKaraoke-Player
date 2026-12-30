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

#ifndef TICKER_PURE_ONLY
#include <stdlib.h>

#include "assets.h"

#define TICKER_SEP "   |   "
#define TICKER_FRAME_MS 16u
#define TICKER_MAX_PIECES 256

typedef struct piece {
  const char *text;
  size_t len;
  int bold;
  uint32_t rgb;
  uint8_t alpha;
} piece_t;

static TTF_Font *open_mem_font(const uint8_t *data, uint64_t size, int pt) {
  SDL_RWops *rw = SDL_RWFromConstMem(data, (int)size);
  if (!rw) return NULL;
  return TTF_OpenFontRW(rw, 1, pt);
}

static int ensure_fonts(ticker_t *t, int size_idx) {
  if (size_idx < 0) size_idx = 0;
  if (size_idx > 3) size_idx = 3;
  if (t->font_reg && t->font_bold && t->font_size_idx == size_idx) return 0;
  if (t->font_reg) { TTF_CloseFont(t->font_reg); t->font_reg = NULL; }
  if (t->font_bold) { TTF_CloseFont(t->font_bold); t->font_bold = NULL; }
  ticker_metrics(size_idx, &t->font_px, &t->bar_h);
  t->font_reg = open_mem_font(font_inter_regular, font_inter_regular_size, t->font_px);
  t->font_bold = open_mem_font(font_inter_semibold, font_inter_semibold_size, t->font_px);
  if (!t->font_reg || !t->font_bold) {
    if (t->font_reg) { TTF_CloseFont(t->font_reg); t->font_reg = NULL; }
    if (t->font_bold) { TTF_CloseFont(t->font_bold); t->font_bold = NULL; }
    t->font_size_idx = -1;
    return -1;
  }
  t->font_size_idx = size_idx;
  return 0;
}

static void trim_view(const char *s, const char **start, size_t *len) {
  if (!s) { *start = ""; *len = 0; return; }
  while (*s && isspace((unsigned char)*s)) s++;
  size_t n = strlen(s);
  while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
  *start = s;
  *len = n;
}

static void push_piece(piece_t *pieces, int *np, const char *text, size_t len,
                       int bold, uint32_t rgb, uint8_t alpha) {
  if (*np >= TICKER_MAX_PIECES || !text || len == 0) return;
  pieces[*np].text = text;
  pieces[*np].len = len;
  pieces[*np].bold = bold;
  pieces[*np].rgb = rgb;
  pieces[*np].alpha = alpha;
  (*np)++;
}

void ticker_init(ticker_t *t) {
  memset(t, 0, sizeof *t);
  t->font_size_idx = -1;
  t->speed = 5;
}

void ticker_free(ticker_t *t) {
  if (!t) return;
  if (t->strip) SDL_FreeSurface(t->strip);
  if (t->font_reg) TTF_CloseFont(t->font_reg);
  if (t->font_bold) TTF_CloseFont(t->font_bold);
  memset(t, 0, sizeof *t);
  t->font_size_idx = -1;
}

int ticker_sync(ticker_t *t, const config_t *cfg, const char *const *names,
                const int *positions, int count, uint32_t queue_version,
                lang_t lang, uint32_t now_ms) {
  if (!t || !cfg) return 0;

  char up_buf[384] = "";
  if (cfg->ticker_upcoming && count > 0)
    ticker_format_upcoming(up_buf, sizeof up_buf, names, positions, count);

  char up_body[392] = "";
  if (up_buf[0]) snprintf(up_body, sizeof up_body, " %s", up_buf);

  const char *t_start[3];
  size_t t_len[3];
  int has_any = (up_buf[0] != '\0');
  for (int i = 0; i < 3; i++) {
    trim_view(cfg->ticker_text[i], &t_start[i], &t_len[i]);
    if (cfg->ticker_text_on[i] && t_len[i] > 0) has_any = 1;
  }
  int show = cfg->ticker_enabled && has_any;

  char key[2048];
  snprintf(key, sizeof key,
           "%d|%d|%d|%d|%s|%s|%s|%d|%d|%s|%d|%s|%s|%d|%s|%s|%d|%s|%s",
           show, (int)lang, cfg->ticker_size, cfg->ticker_speed,
           cfg->ticker_bg, cfg->ticker_upcoming_color, up_buf,
           cfg->ticker_upcoming, cfg->ticker_count,
           cfg->ticker_text_color[0], cfg->ticker_text_on[0], cfg->ticker_text[0],
           cfg->ticker_text_color[1], cfg->ticker_text_on[1], cfg->ticker_text[1],
           cfg->ticker_text_color[2], cfg->ticker_text_on[2], cfg->ticker_text[2],
           show ? "on" : "off");
  (void)queue_version;
  if (strcmp(key, t->cache_key) == 0) return 0;

  int prev_h = ticker_height(t);
  snprintf(t->cache_key, sizeof t->cache_key, "%s", key);
  if (t->strip) { SDL_FreeSurface(t->strip); t->strip = NULL; }
  t->visible = 0;
  t->bg_rgb = config_parse_hex_color(cfg->ticker_bg, 0x000000);
  t->speed = cfg->ticker_speed;

  if (!show) {
    t->dirty = 1;
    return prev_h != 0;
  }

  if (ensure_fonts(t, cfg->ticker_size) != 0) {
    t->dirty = 1;
    return prev_h != 0;
  }

  piece_t pieces[TICKER_MAX_PIECES];
  int np = 0;
  int seg_count = 0;
  uint32_t prev_rgb = 0xFFFFFF;

  /* 1. Próximos cantores */
  if (up_buf[0]) {
    uint32_t rgb = config_parse_hex_color(cfg->ticker_upcoming_color, 0xFFFFFF);
    const char *lbl = (lang == LANG_PT)
                          ? (count == 1 ? "PRÓXIMO:" : "PRÓXIMOS:")
                          : "UP NEXT:";
    push_piece(pieces, &np, lbl, strlen(lbl), 1, rgb, 255);
    push_piece(pieces, &np, up_body, strlen(up_body), 0, rgb, 255);
    prev_rgb = rgb;
    seg_count++;
  }

  /* 2. Avisos livres (até 3) com *negrito* */
  char trimmed_copy[3][512];
  for (int i = 0; i < 3; i++) {
    if (!cfg->ticker_text_on[i] || t_len[i] == 0) continue;
    size_t clen = t_len[i] < sizeof trimmed_copy[i] - 1 ? t_len[i] : sizeof trimmed_copy[i] - 1;
    memcpy(trimmed_copy[i], t_start[i], clen);
    trimmed_copy[i][clen] = '\0';

    if (seg_count > 0)
      push_piece(pieces, &np, TICKER_SEP, strlen(TICKER_SEP), 0, prev_rgb, 128);

    uint32_t rgb = config_parse_hex_color(cfg->ticker_text_color[i], i == 0 ? 0xFFD400 : 0xFFFFFF);
    ticker_span_t spans[64];
    int ns = ticker_parse_bold(trimmed_copy[i], spans, 64);
    for (int k = 0; k < ns; k++)
      push_piece(pieces, &np, spans[k].text, spans[k].len, spans[k].bold, rgb, 255);
    prev_rgb = rgb;
    seg_count++;
  }

  /* Mede largura total com teto seguro de 16384 px */
  int total_w = 0;
  char tmp[512];
  for (int i = 0; i < np && total_w < TICKER_MAX_STRIP_W; i++) {
    size_t clen = pieces[i].len < sizeof tmp - 1 ? pieces[i].len : sizeof tmp - 1;
    memcpy(tmp, pieces[i].text, clen);
    tmp[clen] = '\0';
    int pw = 0, ph = 0;
    TTF_Font *f = pieces[i].bold ? t->font_bold : t->font_reg;
    if (TTF_SizeUTF8(f, tmp, &pw, &ph) == 0 && pw > 0) {
      total_w += pw;
      if (total_w > TICKER_MAX_STRIP_W) total_w = TICKER_MAX_STRIP_W;
    }
  }
  if (total_w <= 0) return prev_h != 0;

  /* Superfície opaca preenchida com bg_rgb: antialias limpo e blit SDL_BLENDMODE_NONE. */
  t->strip = SDL_CreateRGBSurfaceWithFormat(0, total_w, t->bar_h, 32, SDL_PIXELFORMAT_ARGB8888);
  if (!t->strip) return prev_h != 0;
  SDL_SetSurfaceBlendMode(t->strip, SDL_BLENDMODE_NONE);
  Uint32 bg_px = SDL_MapRGB(t->strip->format,
                            (Uint8)((t->bg_rgb >> 16) & 0xFF),
                            (Uint8)((t->bg_rgb >> 8) & 0xFF),
                            (Uint8)(t->bg_rgb & 0xFF));
  SDL_FillRect(t->strip, NULL, bg_px);

  int x = 0;
  for (int i = 0; i < np && x < total_w; i++) {
    size_t clen = pieces[i].len < sizeof tmp - 1 ? pieces[i].len : sizeof tmp - 1;
    memcpy(tmp, pieces[i].text, clen);
    tmp[clen] = '\0';
    TTF_Font *f = pieces[i].bold ? t->font_bold : t->font_reg;
    SDL_Color col = {
      (Uint8)((pieces[i].rgb >> 16) & 0xFF),
      (Uint8)((pieces[i].rgb >> 8) & 0xFF),
      (Uint8)(pieces[i].rgb & 0xFF),
      255
    };
    SDL_Surface *s = TTF_RenderUTF8_Blended(f, tmp, col);
    if (!s) continue;
    if (pieces[i].alpha < 255) SDL_SetSurfaceAlphaMod(s, pieces[i].alpha);
    int avail = total_w - x;
    int bw = s->w < avail ? s->w : avail;
    SDL_Rect src = {0, 0, bw, s->h};
    SDL_Rect dst = {x, (t->bar_h - s->h) / 2, bw, s->h};
    SDL_BlitSurface(s, &src, t->strip, &dst);
    x += s->w;
    SDL_FreeSurface(s);
  }

  t->visible = 1;
  t->start_ms = now_ms;
  t->last_draw_ms = now_ms - TICKER_FRAME_MS;
  t->dirty = 1;
  return 1;
}

int ticker_visible(const ticker_t *t) {
  return t && t->visible && t->strip != NULL;
}

int ticker_height(const ticker_t *t) {
  return ticker_visible(t) ? t->bar_h : 0;
}

int ticker_tick_due(const ticker_t *t, uint32_t now_ms) {
  if (!ticker_visible(t)) return 0;
  if (t->dirty) return 1;
  return (uint32_t)(now_ms - t->last_draw_ms) >= TICKER_FRAME_MS;
}

void ticker_draw(ticker_t *t, SDL_Surface *dst, uint32_t now_ms, SDL_Rect *out_rect) {
  if (!ticker_visible(t) || !dst) return;
  SDL_Rect bar = {0, dst->h - t->bar_h, dst->w, t->bar_h};
  Uint32 bg_px = SDL_MapRGB(dst->format,
                            (Uint8)((t->bg_rgb >> 16) & 0xFF),
                            (Uint8)((t->bg_rgb >> 8) & 0xFF),
                            (Uint8)(t->bg_rgb & 0xFF));
  SDL_FillRect(dst, &bar, bg_px);

  uint32_t elapsed = now_ms - t->start_ms;
  int x = ticker_scroll_x(elapsed, t->strip->w, dst->w, t->speed);
  int src_x = x < 0 ? -x : 0;
  int dst_x = x < 0 ? 0 : x;
  int vis_w = t->strip->w - src_x;
  if (dst_x + vis_w > dst->w) vis_w = dst->w - dst_x;
  if (vis_w > 0 && dst_x < dst->w) {
    SDL_Rect src = {src_x, 0, vis_w, t->bar_h};
    SDL_Rect d = {dst_x, bar.y, vis_w, t->bar_h};
    SDL_BlitSurface(t->strip, &src, dst, &d);
  }

  t->last_draw_ms = now_ms;
  t->dirty = 0;
  if (out_rect) *out_rect = bar;
}
#endif
