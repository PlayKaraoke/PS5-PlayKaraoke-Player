#include <stdio.h>
#include <string.h>
#include "songinfo.h"
static int fails = 0;
static void check(const char *name, const char *code, const char *artist, const char *title) {
  songinfo_t s; songinfo_parse(name, &s);
  int ok = !strcmp(s.code, code) && !strcmp(s.artist, artist) && !strcmp(s.title, title);
  if (!ok) fails++;
  printf("%s %-50s -> [%s] [%s] [%s]\n", ok ? "ok  " : "FAIL", name, s.code, s.artist, s.title);
}
int main(void) {
  check("EJBg-0020 - Kansas - Play the Game Tonight (Acoustic).zip", "EJBg-0020", "Kansas", "Play the Game Tonight (Acoustic)");
  check("SC8123-05 - Adele - Hello.zip", "SC8123-05", "Adele", "Hello");
  check("SF001-01 - Hello.zip", "SF001-01", "", "Hello");
  check("Queen - Bohemian Rhapsody.mp4", "", "Queen", "Bohemian Rhapsody");
  check("Some Random File Name.zip", "", "", "Some Random File Name");
  check("Nome da Musica - Artista - Extra.zip", "", "Nome da Musica", "Artista - Extra");
  check("PLKM-1813 - Artista X - Titulo Y.mp4", "PLKM-1813", "Artista X", "Titulo Y");
  check("Artista 2000 - Musica.zip", "", "Artista 2000", "Musica");
  check("ZOOM 1234 - Artista - Música Ção.zip", "ZOOM 1234", "Artista", "Música Ção");
  check("KVD-12345 - A-ha - Take On Me.mp4", "KVD-12345", "A-ha", "Take On Me");
  check("BKD-29758-1 - Miley Cyrus - You.zip", "BKD-29758-1", "Miley Cyrus", "You");
  check("SY1697-08 - Alessia Cara - Scars.zip", "SY1697-08", "Alessia Cara", "Scars");
  check("PY-01882 - Lambert, Miranda - Roots.zip", "PY-01882", "Lambert, Miranda", "Roots");
  check("SBIAA-0012A - Artist - Title.zip", "SBIAA-0012A", "Artist", "Title");
  check("EJBv_0042 - Artist - Title.mp4", "EJBv_0042", "Artist", "Title");
  check("SC-123 - Only Title.zip", "SC-123", "", "Only Title");
  check("ABCDEFGHI-12 - Too Long - Not Code.zip", "", "ABCDEFGHI-12", "Too Long - Not Code");
  check("A-1 - One Digit - Not Code.zip", "", "A-1", "One Digit - Not Code");
  check("12345 - Numeric - Not Code.zip", "", "12345", "Numeric - Not Code");
  if (strcmp(songinfo_format_label("yt://tfhwXKd1W_o/Singer - Evidencias.mp4"), "YOUTUBE") != 0) {
    fails++; printf("FAIL format YOUTUBE\n");
  } else printf("ok   format YOUTUBE\n");
  if (strcmp(songinfo_format_label("/mnt/usb0/Queen - Show.mp4"), "MP4") != 0) {
    fails++; printf("FAIL format MP4\n");
  } else printf("ok   format MP4\n");
  if (strcmp(songinfo_format_label("/mnt/usb0/SC8123 - Adele - Hello.zip"), "CDG") != 0) {
    fails++; printf("FAIL format CDG\n");
  } else printf("ok   format CDG\n");
  printf("%d falha(s)\n", fails);
  return fails != 0;
}
