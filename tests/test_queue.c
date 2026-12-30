#include <stdio.h>
#include <string.h>
#include "queue.h"
static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { fails++; printf("FAIL: %s\n", msg); } else printf("ok   %s\n", msg); } while (0)
static const char *cur(queue_t *q) { singer_t *s; qsong_t *x = queue_current(q, &s); static char b[300]; if (!x) return "(nada)"; snprintf(b, sizeof b, "%s:%s", s->name, x->info.title); return b; }
static void sing(queue_t *q) { qsong_t *x = queue_current(q, NULL); if (x) queue_complete(q, x->id); }
int main(void) {
  queue_t q; queue_init(&q);
  queue_add(&q, "Ana", "/a/Ana - A1.zip");
  queue_add(&q, "Ana", "/a/Ana - A2.zip");
  queue_add(&q, "Bia", "/a/Bia - B1.zip");
  queue_add(&q, "Caio", "/a/Caio - C1.zip");
  CHECK(!strcmp(cur(&q), "Ana:A1"), "rodada comeca pelo primeiro a pedir");
  sing(&q); CHECK(!strcmp(cur(&q), "Bia:B1"), "1 musica por rodada: passa para Bia");
  queue_add(&q, "Davi", "/a/Davi - D1.zip");
  sing(&q); CHECK(!strcmp(cur(&q), "Caio:C1"), "depois Caio");
  sing(&q); CHECK(!strcmp(cur(&q), "Davi:D1"), "cantor novo entra no fim da rodada atual");
  sing(&q); CHECK(!strcmp(cur(&q), "Ana:A2"), "volta para Ana na rodada seguinte");
  sing(&q); CHECK(!strcmp(cur(&q), "(nada)"), "sem musicas: nada");
  queue_add(&q, "caio", "/a/Caio - C2.zip");
  CHECK(q.count == 4, "nome sem diferenciar maiusculas nao cria cantor novo");
  CHECK(!strcmp(cur(&q), "caio:C2") || !strcmp(cur(&q), "Caio:C2"), "cantor sem musica e pulado ate quem tem");
  for (int i = 0; i < 5; i++) {
    char p[64];
    snprintf(p, sizeof p, "/a/Eva - E%d.zip", i);
    queue_add(&q, "Eva", p);
  }
  CHECK(queue_add(&q, "Eva", "/a/Eva - E6.zip") == QUEUE_ERR_SINGER_FULL, "limite de 5 por cantor");
  for (int i = 0; i < 20; i++) {
    char p[64];
    snprintf(p, sizeof p, "/a/X - P%d.zip", i);
    queue_add(&q, "PS5", p);
  }
  CHECK(q.singers[5].count == 20, "cantor PS5 sem limite de 5");
  CHECK(queue_find(&q, "eva", "/a/Eva - E0.zip") == 0, "acha a música pelo caminho");
  CHECK(queue_find(&q, "Eva", "/a/nao-existe.zip") == -1, "música fora da fila");
  CHECK(queue_remove_path(&q, "Eva", "/a/Eva - E0.zip") == 0 && q.singers[4].count == 4, "tira a música pelo caminho");
  {
    int p = queue_singer_index(&q, "PS5");
    queue_t *qq = &q;
    int first = qq->singers[p].songs[0].id, third = qq->singers[p].songs[2].id;
    CHECK(queue_move_song(qq, p, 0, 2) == 2 && qq->singers[p].songs[2].id == first &&
          qq->singers[p].songs[1].id == third, "move música para baixo na lista do cantor");
    CHECK(queue_move_song(qq, p, 2, 0) == 0 && qq->singers[p].songs[0].id == first, "move música para cima");
    CHECK(queue_move_song(qq, p, 0, -5) == 0, "não passa do topo");
  }
  CHECK(queue_add_for(&q, "Zé", "cel-1", "/a/Z - 1.zip") == QUEUE_OK, "celular cria cantor");
  CHECK(queue_add_for(&q, "zé", "cel-2", "/a/Z - 2.zip") == QUEUE_ERR_NAME_TAKEN, "outro celular não usa o mesmo nome");
  CHECK(queue_add_for(&q, "Zé", "cel-1", "/a/Z - 3.zip") == QUEUE_OK && queue_singer_for_client(&q, "cel-1")->count == 2, "mesmo celular soma no mesmo cantor");
  {
    int zid = queue_singer_for_client(&q, "cel-1")->songs[0].id;
    unsigned v = q.version;
    CHECK(queue_cancel(&q, zid, "cel-2") == QUEUE_ERR_NOT_ALLOWED, "não cancela música de outro celular");
    CHECK(queue_cancel(&q, zid, "cel-1") == QUEUE_OK && q.version != v, "cancela a própria música e muda a versão");
  }
  singer_t *s; queue_current(&q, &s); int cur_idx = q.current;
  queue_remove_singer(&q, 0);
  CHECK(q.current == cur_idx - 1, "remover cantor antes do atual mantem a vez");
  queue_free(&q);

  /* --- Novas regras do Modo Festa (Task 3) --- */
  queue_init(&q);
  /* 1. Trava de duplicata por cantor (outro cantor pode pedir a mesma) */
  CHECK(queue_add_opts(&q, "Maria", "c-m", "/a/A - Evidencias.zip", NULL, 5, 0) == QUEUE_OK, "Maria pede Evidencias");
  CHECK(queue_add_opts(&q, "Maria", "c-m", "/a/A - Evidencias.zip", NULL, 5, 0) == QUEUE_ERR_DUPLICATE, "duplicata bloqueada pro mesmo cantor");
  CHECK(queue_add_opts(&q, "João", "c-j", "/a/A - Evidencias.zip", NULL, 5, 0) == QUEUE_OK, "outro cantor pode pedir a mesma musica");

  /* 2. Limite dinâmico por cantor */
  CHECK(queue_add_opts(&q, "Maria", "c-m", "/a/A - M2.zip", NULL, 2, 0) == QUEUE_OK, "limite dinamico 2 aceita 2a musica");
  CHECK(queue_add_opts(&q, "Maria", "c-m", "/a/A - M3.zip", NULL, 2, 0) == QUEUE_ERR_SINGER_FULL, "limite dinamico 2 bloqueia 3a");
  CHECK(queue_add_opts(&q, "Maria", "c-m", "/a/A - M3.zip", NULL, 1, 0) == QUEUE_ERR_SINGER_FULL &&
        q.singers[0].count == 2, "baixar limite para 1 mantem musicas existentes e bloqueia novas");

  /* 3. Pedido pelo Admin em nome de cantor já registrado em celular */
  CHECK(queue_add_opts(&q, "maria", "", "/a/A - M3.zip", NULL, 5, 1) == QUEUE_OK &&
        strcmp(q.singers[0].client, "c-m") == 0 && q.singers[0].count == 3,
        "admin adiciona no cantor do celular preservando client");
  CHECK(queue_add_opts(&q, "Ana", "", "/a/A - A1.zip", NULL, 5, 1) == QUEUE_OK, "admin cria cantor novo");

  /* 4. Cantor Ausente (pula sem apagar; todos ausentes retorna NULL sem loop) */
  int maria_id = q.singers[0].id;
  int joao_id = q.singers[1].id;
  int ana_id = q.singers[2].id;
  CHECK(queue_set_away(&q, maria_id, 1) == 0, "marca Maria ausente");
  CHECK(!strcmp(cur(&q), "João:Evidencias"), "Maria ausente e pulada por queue_current");
  {
    singer_t *ns[3]; qsong_t *nq[3];
    int up = queue_upcoming(&q, ns, nq, 3);
    CHECK(up == 1 && ns[0]->id == ana_id, "queue_upcoming pula ausentes");
  }
  CHECK(queue_set_away(&q, joao_id, 1) == 0 && queue_set_away(&q, ana_id, 1) == 0, "marca todos ausentes");
  CHECK(queue_current(&q, NULL) == NULL, "todos ausentes devolve NULL sem loop");
  CHECK(queue_set_away(&q, maria_id, 0) == 0 && queue_set_away(&q, joao_id, 0) == 0 &&
        queue_set_away(&q, ana_id, 0) == 0, "desmarca todos ausentes");
  CHECK(q.singers[queue_singer_index_by_id(&q, maria_id)].count == 3, "musicas da Maria preservadas apos ausencia");

  /* 5. Reordenação rotacionada (queue_move_singer_rot) */
  queue_free(&q);
  queue_init(&q);
  queue_add(&q, "Maria", "/a/A - M1.zip");
  queue_add(&q, "João", "/a/A - J1.zip");
  queue_add(&q, "Ana", "/a/A - A1.zip");
  /* current = Maria (rot 0), João (rot 1), Ana (rot 2) */
  CHECK(queue_move_singer_rot(&q, 1, 0, 1) == -1 && !strcmp(cur(&q), "Maria:M1"), "lock_first bloqueia mover para posicao 0");
  CHECK(queue_move_singer_rot(&q, 1, 0, 0) == 0 && !strcmp(cur(&q), "João:J1"), "mover 1->0 sem trava passa a vez para João");
  {
    singer_t *ns[3]; qsong_t *nq[3];
    int up = queue_upcoming(&q, ns, nq, 3);
    CHECK(up == 2 && !strcmp(ns[0]->name, "Maria") && !strcmp(ns[1]->name, "Ana"), "rotacao virou [João, Maria, Ana]");
  }
  CHECK(queue_move_singer_rot(&q, 2, 1, 1) == 0 && !strcmp(cur(&q), "João:J1"), "mover 2->1 com trava mantem João na vez");
  {
    singer_t *ns[3]; qsong_t *nq[3];
    int up = queue_upcoming(&q, ns, nq, 3);
    CHECK(up == 2 && !strcmp(ns[0]->name, "Ana") && !strcmp(ns[1]->name, "Maria"), "rotacao virou [João, Ana, Maria]");
  }
  int sidx = -1, qidx = -1;
  qsong_t *found = queue_find_song(&q, q.singers[0].songs[0].id, &sidx, &qidx);
  CHECK(found != NULL && sidx == 0 && qidx == 0, "queue_find_song acha cantor e indice");

  /* 6. Regressão Critical #1: marcar cantor tocando como away não muta q->current */
  queue_free(&q);
  queue_init(&q);
  queue_add(&q, "Maria", "/a/A - M1.zip");
  queue_add(&q, "João", "/a/A - J1.zip");
  queue_add(&q, "Ana", "/a/A - A1.zip");
  queue_current(&q, NULL); /* q.current = 0 (Maria) */
  int maria_cur_id = q.singers[0].id;
  queue_set_away(&q, maria_cur_id, 1);
  {
    singer_t *ns[3]; qsong_t *nq[3];
    int up = queue_upcoming_from(&q, 0, ns, nq, 3);
    CHECK(q.current == 0, "queue_upcoming_from nao muta q->current quando cantor atual esta away");
    CHECK(up == 2 && !strcmp(ns[0]->name, "João") && !strcmp(ns[1]->name, "Ana"),
          "upcoming a partir da cantora away mostra João primeiro e depois Ana");
    queue_skip_turn_from(&q, 0);
    CHECK(!strcmp(cur(&q), "João:J1"), "pular vez da cantora away cai em João (nao pula João)");
  }

  /* 7. YouTube yt:// duplicata e busca por videoId */
  CHECK(queue_add(&q, "Ana", "yt://tfhwXKd1W_o/Canal A - Evidencias.mp4") == QUEUE_OK, "adiciona yt:// na fila");
  CHECK(queue_add(&q, "Ana", "yt://tfhwXKd1W_o/Canal B - Outro Titulo.mp4") == QUEUE_ERR_DUPLICATE,
        "duplicata yt:// bloqueada pelo videoId mesmo com titulo diferente");
  CHECK(queue_add(&q, "Ana", "yt://TGXkdU9S0OU/Canal B - Evidencias.mp4") == QUEUE_OK,
        "outro videoId yt:// aceito pro mesmo cantor");
  CHECK(queue_find(&q, "Ana", "yt://tfhwXKd1W_o/Qualquer.mp4") >= 0, "queue_find casa yt:// pelo videoId");
  CHECK(queue_remove_path(&q, "Ana", "yt://tfhwXKd1W_o/Qualquer.mp4") == 0, "queue_remove_path remove yt:// pelo videoId");

  queue_free(&q);
  printf("%d falha(s)\n", fails);
  return fails != 0;
}
