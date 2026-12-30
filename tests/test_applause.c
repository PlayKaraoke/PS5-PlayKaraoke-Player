#include <stdio.h>
#include <string.h>
#include "applause.h"

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { fails++; printf("FAIL: %s\n", msg); } else printf("ok   %s\n", msg); } while (0)

int main(void) {
  applause_watch_t w;

  /* 1. Short track (<= 10s) never triggers */
  applause_reset(&w);
  CHECK(applause_update(&w, 1, 0, 7.0, 8.0, 0.0f, 2000) == 0, "short track <= 10s never triggers");

  /* 2. Disabled never triggers */
  applause_reset(&w);
  CHECK(applause_update(&w, 0, 0, 178.0, 180.0, 0.0f, 2000) == 0, "disabled never triggers");

  /* 3. Paused never accumulates silence or triggers */
  applause_reset(&w);
  CHECK(applause_update(&w, 1, 1, 177.0, 180.0, 0.0f, 2000) == 0, "paused never triggers in 5s window");
  CHECK(applause_update(&w, 1, 1, 168.0, 180.0, 0.0f, 2000) == 0, "paused never accumulates silence");
  CHECK(w.silence_ms == 0, "silence_ms stays 0 while paused");

  /* 4. Safety rule (last 5s) fires exactly once */
  applause_reset(&w);
  CHECK(applause_update(&w, 1, 0, 174.0, 180.0, 0.25f, 100) == 0, "6s left loud does not trigger");
  CHECK(applause_update(&w, 1, 0, 175.1, 180.0, 0.25f, 100) == 1, "4.9s left loud triggers safety rule");
  CHECK(applause_update(&w, 1, 0, 176.0, 180.0, 0.25f, 100) == 0, "does not trigger twice");

  /* 5. Seek back (> 20s remaining) resets watcher */
  CHECK(applause_update(&w, 1, 0, 150.0, 180.0, 0.25f, 100) == 0, "seeking back > 20s resets");
  CHECK(applause_update(&w, 1, 0, 175.5, 180.0, 0.25f, 100) == 1, "triggers again after seek back");

  /* 6. Silence rule (last 20s, < 0.02 continuous >= 1200ms) */
  applause_reset(&w);
  CHECK(applause_update(&w, 1, 0, 165.0, 180.0, 0.01f, 400) == 0 &&
        applause_update(&w, 1, 0, 165.4, 180.0, 0.01f, 400) == 0, "800ms silence < 1200ms does not trigger");
  CHECK(applause_update(&w, 1, 0, 165.5, 180.0, 0.10f, 100) == 0, "loud blip resets silence counter");
  CHECK(w.silence_ms == 0, "silence_ms reset to 0 on loud audio");
  CHECK(applause_update(&w, 1, 0, 166.0, 180.0, 0.005f, 400) == 0 &&
        applause_update(&w, 1, 0, 166.4, 180.0, 0.005f, 400) == 0, "800ms silence not enough yet");
  CHECK(applause_update(&w, 1, 0, 166.8, 180.0, 0.005f, 400) == 1, "1200ms continuous silence in last 20s triggers");
  CHECK(applause_update(&w, 1, 0, 176.0, 180.0, 0.005f, 100) == 0, "safety rule does not double-fire after silence trigger");

  /* 7. Fisher-Yates shuffle bag */
  shuffle_bag_t bag;
  shuffle_init(&bag, 0, 42);
  CHECK(shuffle_next(&bag) == -1, "empty shuffle returns -1");
  shuffle_free(&bag);

  shuffle_init(&bag, 1, 42);
  CHECK(shuffle_next(&bag) == 0 && shuffle_next(&bag) == 0 && shuffle_next(&bag) == 0, "1-item shuffle returns 0 without looping");
  shuffle_free(&bag);

  shuffle_init(&bag, 5, 12345);
  int prev = -1;
  int all_rounds_ok = 1, boundary_ok = 1;
  for (int r = 0; r < 6; r++) {
    int seen[5] = {0};
    for (int i = 0; i < 5; i++) {
      int v = shuffle_next(&bag);
      if (v < 0 || v >= 5 || seen[v]) all_rounds_ok = 0;
      else seen[v] = 1;
      if (v == prev) boundary_ok = 0;
      prev = v;
    }
  }
  CHECK(all_rounds_ok, "each round of 5 contains every track exactly once");
  CHECK(boundary_ok, "never repeats track across round boundaries");
  shuffle_free(&bag);

  printf("%d falha(s)\n", fails);
  return fails != 0;
}
