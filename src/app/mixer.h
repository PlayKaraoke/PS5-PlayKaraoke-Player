/* PlayKaraoke PS5 — mixer de áudio único e persistente (48 kHz estéreo).
 *
 * Mantém 1 único SDL_AudioDeviceID aberto durante toda a execução (evita
 * estalos e quedas no HearBridge-PS5/Bluetooth) e soma 3 canais em float:
 *   1. Karaokê (ring 2 s, troca de tom, volume quadrático, pausa e RMS)
 *   2. Aplausos (one-shot pré-decodificado em RAM, acompanha volume do karaokê)
 *   3. Música ambiente (ring 2 s, fade-in 1,2 s / fade-out 0,8 s, embutidas
 *      em memória ou pasta USB com shuffle sem repetição; muta com volume 0%). */

#pragma once

#include <stdint.h>

#define MIXER_RATE 48000
#define MIXER_CHANNELS 2
#define MIXER_BYTES_PER_FRAME (2 * MIXER_CHANNELS)

typedef struct mixer mixer_t;

mixer_t *mixer_init(void);
void mixer_free(mixer_t *m);

/* Canal karaokê (usado por player.c; preserva o volume atual do mixer) */
void mixer_karaoke_begin(mixer_t *m, int semitones);
void mixer_karaoke_end(mixer_t *m);
void mixer_karaoke_flush(mixer_t *m);
int mixer_karaoke_push(mixer_t *m, const int16_t *samples, int frames);
int mixer_karaoke_fill(const mixer_t *m);
int64_t mixer_karaoke_frames_played(const mixer_t *m);
void mixer_karaoke_set_paused(mixer_t *m, int paused);
void mixer_karaoke_set_volume(mixer_t *m, float volume);
void mixer_karaoke_set_pitch(mixer_t *m, int semitones);
float mixer_karaoke_rms(const mixer_t *m);

/* Canal aplausos (one-shot, zero alocação/I/O no disparo) */
void mixer_play_applause(mixer_t *m);

/* Canal música ambiente (intervalos entre músicas) */
void mixer_ambient_configure(mixer_t *m, int enabled, int volume_pct, int use_folder,
                             const char *folder_path);
void mixer_ambient_set_allowed(mixer_t *m, int allowed);
int mixer_ambient_is_busy(const mixer_t *m);
void mixer_ambient_tick(mixer_t *m);
