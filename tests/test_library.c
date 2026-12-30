#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "library.h"
static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { fails++; printf("FAIL: %s\n", msg); } else printf("ok   %s\n", msg); } while (0)
static void touch(const char *path) { FILE *f = fopen(path, "w"); if (f) fclose(f); }
static double now_sec(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}
int main(void) {
  char buf[256];
  library_fold("Ação Coração ÉÇÃ Müller Ñandú", buf, sizeof buf);
  CHECK(!strcmp(buf, "acao coracao eca muller nandu"), "tira acento e põe minúsculas");
  /* UTF-8 NFD (macOS em exFAT): letra base + marcas combinantes U+0300..U+036F */
  library_fold("Corac\xCC\xA7" "a\xCC\x83o Joa\xCC\x83o E\xCC\x81", buf, sizeof buf);
  CHECK(!strcmp(buf, "coracao joao e"), "tira acento em UTF-8 NFD (macOS)");

  char dir[] = "/tmp/pk_lib_XXXXXX";
  if (!mkdtemp(dir)) return 1;
  char p[1024];
  snprintf(p, sizeof p, "%s/Produtora", dir); mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/Produtora/SC8123-05 - Adele - Hello.zip", dir); touch(p);
  snprintf(p, sizeof p, "%s/Produtora/PLK-0001 - Fulano - Coração Valente.mp4", dir); touch(p);
  snprintf(p, sizeof p, "%s/Produtora/._PLK-0001 - Fulano - Coração Valente.mp4", dir); touch(p);
  snprintf(p, sizeof p, "%s/Produtora/leiame.txt", dir); touch(p);
  snprintf(p, sizeof p, "%s/.oculta", dir); mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/.oculta/X - Y.zip", dir); touch(p);
  /* Subpastas fundas (nível 6) com arquivo NFD */
  snprintf(p, sizeof p, "%s/A", dir); mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/A/B", dir); mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/A/B/C", dir); mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/A/B/C/D", dir); mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/A/B/C/D/E", dir); mkdir(p, 0755);
  snprintf(p, sizeof p, "%s/A/B/C/D/E/PLK-0002 - Joa\xCC\x83o - Fe\xCC\x81.mp4", dir); touch(p);
  char index[1100];
  snprintf(index, sizeof index, "%s/index.txt", dir);

  library_t lib; library_init(&lib);
  const char *roots[] = {dir};
  library_scan_async(&lib, roots, 1, index);
  while (lib.scanning) usleep(1000);
  CHECK(library_count(&lib) == 3, "varre só .zip/.mp4, incluindo subpastas fundas, sem ocultos e fantasmas do macOS");

  char (*res)[1024] = malloc(LIBRARY_MAX_RESULTS * 1024);
  CHECK(library_search(&lib, "coracao", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, NULL) == 1, "busca sem acento acha com acento");
  CHECK(library_search(&lib, "joao fe", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, NULL) == 1, "busca sem acento acha arquivo em NFD");
  CHECK(library_search(&lib, "FULANO valente", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, NULL) == 1, "todas as palavras, sem maiúsculas");
  CHECK(library_search(&lib, "sc8123", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, NULL) == 1, "busca pelo código");
  int total = 0;
  int n = library_search(&lib, "e", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, &total);
  CHECK(n == 3 && total == 3 && strstr(res[0], "Adele") && strstr(res[1], "Fulano") && strstr(res[2], "Joa"),
        "resultados em ordem alfabética de artista");
  CHECK(library_search(&lib, "e", LIBRARY_ONLY_MP4, res, LIBRARY_MAX_RESULTS, NULL) == 2 && strstr(res[0], ".mp4"), "filtro só MP4");
  CHECK(library_search(&lib, "e", LIBRARY_ONLY_CDG, res, LIBRARY_MAX_RESULTS, NULL) == 1 && strstr(res[0], ".zip"), "filtro só CDG");
  CHECK(library_search(&lib, "e", LIBRARY_ALL, res, 1, &total) == 1 && total == 3, "limite de resultados com total real");
  CHECK(library_search(&lib, "adele valente", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, NULL) == 0, "palavras de músicas diferentes não casam");
  library_free(&lib);

  library_t lib2; library_init(&lib2);
  CHECK(library_load(&lib2, index) == 3, "índice salvo e carregado de novo");
  CHECK(library_search(&lib2, "hello", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, NULL) == 1, "busca no índice carregado");
  library_free(&lib2);

  /* Índice legado fora de ordem ainda devolve busca em ordem alfabética */
  char legacy_idx[1100];
  snprintf(legacy_idx, sizeof legacy_idx, "%s/legacy.txt", dir);
  FILE *lf = fopen(legacy_idx, "w");
  fprintf(lf, "PKIDX1\n/m/Zebra - Z.zip\n/m/Adele - A.zip\n/m/Beatles - B.mp4\n");
  fclose(lf);
  library_t lib_leg; library_init(&lib_leg);
  CHECK(library_load(&lib_leg, legacy_idx) == 3, "carrega índice legado fora de ordem");
  n = library_search(&lib_leg, "", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, &total);
  CHECK(n == 3 && total == 3 && strstr(res[0], "Adele") && strstr(res[1], "Beatles") && strstr(res[2], "Zebra"),
        "índice legado sai ordenado na busca");
  library_free(&lib_leg);

  /* Busca agrupada por artista + título (versões de produtoras diferentes viram 1 grupo) */
  char grp_idx[1100];
  snprintf(grp_idx, sizeof grp_idx, "%s/grouped.txt", dir);
  FILE *gf = fopen(grp_idx, "w");
  fprintf(gf, "PKIDX1\n"
              "/mnt/usb1/Sunfly/SF001-01 - Billy Joel - Just The Way You Are.zip\n"
              "/mnt/usb1/Stingray/STGYT-0296 - Billy Joel - Just The Way You Are.mp4\n"
              "/mnt/usb1/SoundChoice/SC8123-05 - Billy Joel - Just The Way You Are.zip\n"
              "/mnt/usb1/KaraFun/Billy Joel - Just The Way You Are (Acoustic).mp4\n"
              "/mnt/usb1/Zoom/ZOOM-100 - Billy Joel - Piano Man.zip\n");
  fclose(gf);
  library_t lib_grp; library_init(&lib_grp);
  CHECK(library_load(&lib_grp, grp_idx) == 5, "carrega índice para teste de agrupamento");
  library_group_t *grps = calloc(10, sizeof *grps);
  int gtotal = 0;
  int gn = library_search_grouped(&lib_grp, "billy joel", LIBRARY_ALL, grps, 10, &gtotal);
  CHECK(gn == 3 && gtotal == 3, "agrupa 3 versões da mesma música mantendo Acoustic e Piano Man separados");
  CHECK(gn >= 1 && strcmp(grps[0].artist, "Billy Joel") == 0 &&
        strcmp(grps[0].title, "Just The Way You Are") == 0 &&
        grps[0].count == 3 && grps[0].stored == 3,
        "grupo principal guarda artista, título e 3 versões");
  CHECK(gn >= 2 && grps[1].count == 1 && strstr(grps[1].title, "Acoustic") != NULL,
        "versão Acoustic fica em grupo separado");
  CHECK(gn >= 3 && grps[2].count == 1 && strcmp(grps[2].title, "Piano Man") == 0,
        "Piano Man fica em grupo separado");
  char vlbl[128];
  library_version_label("/mnt/usb1/Stingray/STGYT-0296 - Billy Joel - Just The Way You Are.mp4", vlbl, sizeof vlbl);
  CHECK(strstr(vlbl, "STGYT-0296") != NULL && strstr(vlbl, "Stingray") != NULL,
        "library_version_label combina código e pasta produtora");
  library_version_label("/mnt/usb1/KaraFun/Billy Joel - Just The Way You Are (Acoustic).mp4", vlbl, sizeof vlbl);
  CHECK(strcmp(vlbl, "KaraFun") == 0, "library_version_label usa pasta produtora quando não há código");
  free(grps);
  library_free(&lib_grp);

  /* Escala real: 220 mil músicas (tamanho do HD Karaoke Master) carregam e buscam rápido */
  char big_idx[1100];
  snprintf(big_idx, sizeof big_idx, "%s/big.txt", dir);
  FILE *bf = fopen(big_idx, "w");
  fprintf(bf, "PKIDX1\n");
  for (int i = 219999; i >= 0; i--)
    fprintf(bf, "/mnt/usb1/Karaoke Master/Digital Active/KVD/KVD-%06d - Artist %06d - Song %06d.zip\n", i, i, i);
  fclose(bf);
  library_t lib_big; library_init(&lib_big);
  double t0 = now_sec();
  int loaded = library_load(&lib_big, big_idx);
  double t1 = now_sec();
  int n_all = library_search(&lib_big, "", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, &total);
  char first_all[1024];
  snprintf(first_all, sizeof first_all, "%s", n_all > 0 ? res[0] : "");
  double t2 = now_sec();
  int n_one = library_search(&lib_big, "artist 001234", LIBRARY_ALL, res, LIBRARY_MAX_RESULTS, NULL);
  double t3 = now_sec();
  printf("  [bench 220k] load=%.3fs search_empty=%.3fs search_word=%.3fs\n", t1 - t0, t2 - t1, t3 - t2);
  CHECK(loaded == 220000, "carrega 220 mil músicas sem truncar");
  CHECK(n_all == LIBRARY_MAX_RESULTS && total == 220000 && strstr(first_all, "Artist 000000"),
        "busca vazia em 220 mil músicas devolve top 100 ordenado");
  CHECK(n_one == 1 && strstr(res[0], "Artist 001234"), "busca por palavra acha em 220 mil músicas");
  CHECK((t2 - t1) < 0.25 && (t3 - t2) < 0.25 && (t1 - t0) < 2.0,
        "desempenho aceitável em 220 mil músicas (load < 2s, buscas < 0.25s)");
  library_free(&lib_big);
  free(res);

  char cmd[1200]; snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir); system(cmd);
  printf("%d falha(s)\n", fails);
  return fails != 0;
}
