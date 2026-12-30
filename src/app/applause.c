/* PlayKaraoke PS5 — disparo de aplausos e shuffle sem repetição. Ver applause.h. */

#include "applause.h"

#include <stdlib.h>
#include <string.h>

#define MIN_DURATION_SEC 10.0
#define SAFETY_WINDOW_SEC 5.0
#define SILENCE_ARM_SEC 20.0
#define SILENCE_RMS_THRESHOLD 0.02f
#define SILENCE_DURATION_MS 1200

void applause_reset(applause_watch_t *w) {
  w->triggered = 0;
  w->silence_ms = 0;
}

int applause_update(applause_watch_t *w, int enabled, int paused, double pos, double duration,
                    float rms, int dt_ms) {
  if (!enabled || paused || duration <= MIN_DURATION_SEC) {
    if (paused) w->silence_ms = 0;
    return 0;
  }
  double rem = duration - pos;
  if (rem <= 0.0) return 0;

  /* Voltou a música para antes da janela final: rearma. */
  if (rem > SILENCE_ARM_SEC) {
    w->triggered = 0;
    w->silence_ms = 0;
    return 0;
  }
  if (w->triggered) return 0;

  /* Regra 1 (segurança): últimos 5 s. */
  if (rem <= SAFETY_WINDOW_SEC) {
    w->triggered = 1;
    return 1;
  }

  /* Regra 2 (silêncio real): últimos 20 s, RMS < 0,02 contínuo por 1,2 s. */
  if (rms < SILENCE_RMS_THRESHOLD) {
    if (dt_ms > 0) w->silence_ms += dt_ms > 500 ? 500 : dt_ms;
    if (w->silence_ms >= SILENCE_DURATION_MS) {
      w->triggered = 1;
      return 1;
    }
  } else {
    w->silence_ms = 0;
  }
  return 0;
}

static unsigned next_rand(shuffle_bag_t *b) {
  b->rng = b->rng * 1664525u + 1013904223u;
  return b->rng >> 8;
}

static void refill_round(shuffle_bag_t *b) {
  for (int i = 0; i < b->count; i++) b->order[i] = i;
  for (int i = b->count - 1; i > 0; i--) {
    int j = (int)(next_rand(b) % (unsigned)(i + 1));
    int tmp = b->order[i];
    b->order[i] = b->order[j];
    b->order[j] = tmp;
  }
  /* Primeira faixa da rodada nova nunca repete a última da anterior. */
  if (b->count > 1 && b->order[0] == b->last) {
    int tmp = b->order[0];
    b->order[0] = b->order[b->count - 1];
    b->order[b->count - 1] = tmp;
  }
  b->pos = 0;
}

void shuffle_init(shuffle_bag_t *b, int count, unsigned seed) {
  memset(b, 0, sizeof *b);
  b->last = -1;
  b->rng = seed ? seed : 0x9E3779B9u;
  if (count <= 0) return;
  b->order = malloc((size_t)count * sizeof *b->order);
  if (!b->order) return;
  b->count = count;
  b->pos = count; /* força embaralhar na 1ª chamada */
}

void shuffle_free(shuffle_bag_t *b) {
  free(b->order);
  memset(b, 0, sizeof *b);
  b->last = -1;
}

int shuffle_next(shuffle_bag_t *b) {
  if (b->count <= 0 || !b->order) return -1;
  if (b->count == 1) return 0;
  if (b->pos >= b->count) refill_round(b);
  int v = b->order[b->pos++];
  b->last = v;
  return v;
}
