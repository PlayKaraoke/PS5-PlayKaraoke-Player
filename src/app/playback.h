/* PlayKaraoke PS5 — tela TOCANDO: toca uma música (ZIP com CDG + áudio ou
 * MP4) em tela cheia até ela acabar ou o dono pular.
 *
 * Controles: ✕ pausa/retoma, ○ encerra a música, ↑/↓ ou analógico esquerdo
 * volume, analógico direito ←/→ volta/avança 10 s, L1/R1 tom −1/+1,
 * OPTIONS abre uma tela por cima (a fila) com a música continuando, touchpad
 * mostra uma barra com os comandos. */

#pragma once

#include <stddef.h>

#include <SDL.h>

#include "mixer.h"
#include "osd.h"

/* Pedidos de fora (celular/admin) para a música que está tocando. */
typedef struct playback_remote {
  int set_pitch; /* 1 = mudar o tom para `semitones` */
  int semitones;
  int finish;    /* 1 = terminar a música (consome) */
  int skip_turn; /* 1 = pular a vez (sem consumir a música) */
  int toggle_pause;
  int restart;
  int set_volume;
  int volume;
  int set_av_offset;
  int av_offset_ms;
  int trigger_applause;
} playback_remote_t;

/* Ganchos do app durante a música: a tela que abre por cima com OPTIONS (a
 * fila) e o `tick`, chamado a cada volta do laço (pedidos dos celulares). */
typedef struct playback_overlay {
  void *ctx;
  void (*open)(void *ctx);
  void (*draw)(void *ctx);                     /* desenha a tela inteira */
  int (*event)(void *ctx, const SDL_Event *e); /* devolve 1 para fechar */
  int (*animating)(void *ctx);                 /* algo some sozinho: redesenhar */
  void (*tick)(void *ctx, playback_remote_t *remote);
  void (*decorate)(void *ctx); /* desenha por cima da música (QR, barra inferior, avisos) */
  int (*decorate_dirty)(void *ctx); /* 1 se o overlay mudou e precisa redesenhar */
  int (*decorate_ticker)(void *ctx, SDL_Rect *out_rect); /* redesenha só o retângulo da barra entre frames */
  void (*progress)(void *ctx, double pos, double duration, int paused);
} playback_overlay_t;

typedef enum {
  PLAYBACK_ENDED,   /* chegou ao fim */
  PLAYBACK_STOPPED, /* o dono encerrou com ○ / Terminar */
  PLAYBACK_SKIPPED, /* admin pulou a vez sem consumir a música */
  PLAYBACK_FAILED,  /* não abriu (motivo em `error`) */
} playback_result_t;

/* `semitones`, `volume` (0-100) e `av_offset_ms` (-200..+600) entram e saem
 * atualizados. `applause_enabled` controla os aplausos automáticos no final. */
playback_result_t playback_play(SDL_Window *win, osd_t *osd, mixer_t *mixer,
                                const playback_overlay_t *overlay, const char *path,
                                const char *display, int *semitones, int *volume,
                                int *av_offset_ms, int *applause_enabled,
                                char *error, size_t error_size);
