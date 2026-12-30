/* PlayKaraoke PS5 — arquivos embutidos no app. ASSET_DIR vem do Makefile.
 * Fontes: Inter e Montserrat, SIL Open Font License 1.1 (assets/fonts). */

#include "assets.h"

#include <stddef.h>

#ifndef ASSET_DIR
#error "ASSET_DIR não definido"
#endif
#ifndef WWW_DIR
#error "WWW_DIR não definido"
#endif

/* Arquivo embutido: símbolos name e name_size. */
#define EMBED(name, file)                             \
  __asm__(".section .rodata\n"                        \
          ".global " #name "\n" #name ":\n"           \
          ".incbin \"" file "\"\n" #name "_end:\n"    \
          ".global " #name "_size\n" #name "_size:\n" \
          ".quad " #name "_end - " #name "\n"         \
          ".previous\n")

EMBED(font_inter_regular, ASSET_DIR "/fonts/Inter-Regular.ttf");
EMBED(font_inter_semibold, ASSET_DIR "/fonts/Inter-SemiBold.ttf");
EMBED(font_montserrat_bold, ASSET_DIR "/fonts/Montserrat-Bold.ttf");
EMBED(logo_png, ASSET_DIR "/logo.png");
EMBED(icons_dualsense_png, ASSET_DIR "/icons/dualsense.png");
EMBED(www_index_html, WWW_DIR "/index.html");
EMBED(aplausos_mp3, ASSET_DIR "/aplausos.mp3");
EMBED(cacert_pem, ASSET_DIR "/cacert.pem");
EMBED(ambient_afrobeat_mp3, ASSET_DIR "/ambient/afrobeat.mp3");
EMBED(ambient_blues_mp3, ASSET_DIR "/ambient/blues.mp3");
EMBED(ambient_jazz_mp3, ASSET_DIR "/ambient/jazz.mp3");
EMBED(ambient_pop_mp3, ASSET_DIR "/ambient/pop.mp3");
EMBED(ambient_reggae_mp3, ASSET_DIR "/ambient/reggae.mp3");

extern const uint8_t ambient_afrobeat_mp3[]; extern const uint64_t ambient_afrobeat_mp3_size;
extern const uint8_t ambient_blues_mp3[];    extern const uint64_t ambient_blues_mp3_size;
extern const uint8_t ambient_jazz_mp3[];     extern const uint64_t ambient_jazz_mp3_size;
extern const uint8_t ambient_pop_mp3[];      extern const uint64_t ambient_pop_mp3_size;
extern const uint8_t ambient_reggae_mp3[];   extern const uint64_t ambient_reggae_mp3_size;

int assets_ambient_count(void) { return 5; }

embedded_track_t assets_ambient_track(int index) {
  switch (index) {
    case 0: return (embedded_track_t){ambient_afrobeat_mp3, ambient_afrobeat_mp3_size};
    case 1: return (embedded_track_t){ambient_blues_mp3, ambient_blues_mp3_size};
    case 2: return (embedded_track_t){ambient_jazz_mp3, ambient_jazz_mp3_size};
    case 3: return (embedded_track_t){ambient_pop_mp3, ambient_pop_mp3_size};
    case 4: return (embedded_track_t){ambient_reggae_mp3, ambient_reggae_mp3_size};
    default: return (embedded_track_t){NULL, 0};
  }
}
