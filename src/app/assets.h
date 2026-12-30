/* PlayKaraoke PS5 — arquivos embutidos no app (fontes, ícones, HTML e áudios). */

#pragma once

#include <stdint.h>

extern const uint8_t font_inter_regular[];
extern const uint64_t font_inter_regular_size;
extern const uint8_t font_inter_semibold[];
extern const uint64_t font_inter_semibold_size;
extern const uint8_t font_montserrat_bold[];
extern const uint64_t font_montserrat_bold_size;
extern const uint8_t logo_png[]; /* logo branco, 760 px de largura */
extern const uint64_t logo_png_size;
extern const uint8_t icons_dualsense_png[]; /* spritesheet 704x48 (11 slots de 64x48) */
extern const uint64_t icons_dualsense_png_size;
extern const uint8_t www_index_html[]; /* página do celular + /admin */
extern const uint64_t www_index_html_size;
extern const uint8_t aplausos_mp3[]; /* aplausos automáticos e manuais */
extern const uint64_t aplausos_mp3_size;
extern const uint8_t cacert_pem[]; /* certificados raiz Mozilla (TLS HTTPS) */
extern const uint64_t cacert_pem_size;

typedef struct embedded_track {
  const uint8_t *data;
  uint64_t size;
} embedded_track_t;

int assets_ambient_count(void);
embedded_track_t assets_ambient_track(int index);
