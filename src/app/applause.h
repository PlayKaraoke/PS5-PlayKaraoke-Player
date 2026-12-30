/* PlayKaraoke PS5 — lógica pura de disparo de aplausos e shuffle sem repetição. */

#pragma once

typedef struct applause_watch {
  int triggered;
  int silence_ms;
} applause_watch_t;

void applause_reset(applause_watch_t *w);

/* Atualiza o detector de fim de música. Devolve 1 no instante do disparo
 * (no máximo uma vez até resetar ou voltar além dos 20 s finais). */
int applause_update(applause_watch_t *w, int enabled, int paused, double pos, double duration,
                    float rms, int dt_ms);

/* Embaralhamento Fisher-Yates por rodadas sem repetição (inclusive na virada). */
typedef struct shuffle_bag {
  int *order;
  int count;
  int pos;
  int last;
  unsigned rng;
} shuffle_bag_t;

void shuffle_init(shuffle_bag_t *b, int count, unsigned seed);
void shuffle_free(shuffle_bag_t *b);
int shuffle_next(shuffle_bag_t *b);
