/* PlayKaraoke PS5 — barra rolante de avisos e próximos cantores (estilo Web Player).
 *
 * Parte pura (parser *negrito*, métricas 1080p, cálculo de rolagem e formatação)
 * compila sem SDL com -DTICKER_PURE_ONLY para testes unitários no host. */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "i18n.h"

#define TICKER_MAX_STRIP_W 16384

typedef struct ticker_span {
  const char *text;
  size_t len;
  int bold;
} ticker_span_t;

/* Divide `str` em trechos normais e *negrito* (mesma regra do Web Player).
 * Devolve o número de trechos gravados em `out` (até `max_out`). */
int ticker_parse_bold(const char *str, ticker_span_t *out, int max_out);

/* Métricas em 1080p para ticker_size (0=small, 1=medium, 2=large, 3=xlarge). */
void ticker_metrics(int size_idx, int *font_px, int *bar_h);

/* Duração (ms) de um ciclo completo da direita para a esquerda (>= 5000 ms). */
double ticker_cycle_ms(int strip_w, int screen_w, int speed);

/* Posição horizontal X da faixa em `elapsed_ms` (entra em screen_w, sai em -strip_w). */
int ticker_scroll_x(uint32_t elapsed_ms, int strip_w, int screen_w, int speed);

/* Formata lista de próximos cantores: "1 Ana · 2 Bruno · 3 Carla". */
void ticker_format_upcoming(char *out, size_t size, const char *const *names,
                            const int *positions, int count);

#ifndef TICKER_PURE_ONLY
#include <SDL.h>
#include <SDL_ttf.h>

typedef struct ticker {
  TTF_Font *font_reg;
  TTF_Font *font_bold;
  int font_size_idx;
  int font_px;
  int bar_h;
  uint32_t bg_rgb;
  int speed;

  SDL_Surface *strip;
  int visible;
  uint32_t start_ms;
  uint32_t last_draw_ms;
  int dirty;
  char cache_key[2048];
} ticker_t;

void ticker_init(ticker_t *t);
void ticker_free(ticker_t *t);

/* Atualiza a faixa em cache se config, fila ou idioma mudou.
 * Devolve 1 se a altura/visibilidade ou conteúdo mudou. */
int ticker_sync(ticker_t *t, const config_t *cfg, const char *const *names,
                const int *positions, int count, uint32_t queue_version,
                lang_t lang, uint32_t now_ms);

int ticker_visible(const ticker_t *t);
int ticker_height(const ticker_t *t);
int ticker_tick_due(const ticker_t *t, uint32_t now_ms);

/* Desenha o retângulo da barra no rodapé de `dst` no instante `now_ms`. */
void ticker_draw(ticker_t *t, SDL_Surface *dst, uint32_t now_ms, SDL_Rect *out_rect);
#endif
