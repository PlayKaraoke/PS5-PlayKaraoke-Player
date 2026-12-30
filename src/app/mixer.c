/* PlayKaraoke PS5 — mixer de áudio único e persistente. Ver mixer.h. */

#include "mixer.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include <SDL.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswresample/swresample.h>

#include "applause.h"
#include "assets.h"
#include "config.h"
#include "pitch.h"

#define RING_FRAMES (MIXER_RATE * 2)
#define MIX_FRAMES 2048
#define AMB_AHEAD_FRAMES (MIXER_RATE * 3 / 2) /* mantém 1,5 s no ring de 2 s (folga para kzip/open) */
#define AMB_MAX_FILES 512
#define AVIO_BUF_SIZE 32768

typedef struct mem_io {
  const uint8_t *data;
  size_t size;
  size_t pos;
} mem_io_t;

typedef struct amb_stream {
  AVFormatContext *fmt;
  AVIOContext *pb;
  mem_io_t mem;
  AVCodecContext *dec;
  SwrContext *swr;
  AVPacket *pkt;
  AVFrame *frame;
  uint8_t *abuf;
  int abuf_size;
  int aidx;
  int produced_frames;
} amb_stream_t;

struct mixer {
  SDL_AudioDeviceID dev;

  /* Canal 1: Karaokê (protegido por SDL_LockAudioDevice) */
  int16_t *k_ring;
  int k_read, k_write, k_fill;
  int64_t k_frames_played;
  int k_active;
  int k_paused;
  float k_vol;
  float k_gain;
  float k_rms;
  pitch_t k_pitch;

  /* Canal 2: Aplausos pré-decodificados em RAM */
  int16_t *app_pcm;
  int app_frames;
  int app_pos;

  /* Canal 3: Música ambiente */
  int16_t *amb_ring;
  int amb_read, amb_write, amb_fill;
  int amb_enabled;
  int amb_allowed;
  float amb_vol;
  float amb_fade; /* 0..1 */

  /* Playlist e decodificador ambiente (somente na thread principal) */
  int amb_use_folder;
  char amb_folder[512];
  char (*amb_files)[1024];
  int amb_file_count;
  int amb_using_custom;
  int amb_zero_streak; /* faixas USB seguidas que abriram mas decodificaram 0 quadros */
  shuffle_bag_t amb_bag;
  amb_stream_t amb;

  /* Buffers temporários fixos do callback (zero malloc no callback) */
  float k_mix[MIX_FRAMES * MIXER_CHANNELS];
  float out_mix[MIX_FRAMES * MIXER_CHANNELS];
};

/* ---------- AVIO em memória (lê MP3 embutido sem arquivo temporário) ---------- */

static int mem_read(void *opaque, uint8_t *buf, int buf_size) {
  mem_io_t *io = opaque;
  if (io->pos >= io->size) return AVERROR_EOF;
  size_t rem = io->size - io->pos;
  size_t n = (size_t)buf_size < rem ? (size_t)buf_size : rem;
  memcpy(buf, io->data + io->pos, n);
  io->pos += n;
  return (int)n;
}

static int64_t mem_seek(void *opaque, int64_t offset, int whence) {
  mem_io_t *io = opaque;
  if (whence == AVSEEK_SIZE) return (int64_t)io->size;
  int64_t target = 0;
  if (whence == SEEK_SET) target = offset;
  else if (whence == SEEK_CUR) target = (int64_t)io->pos + offset;
  else if (whence == SEEK_END) target = (int64_t)io->size + offset;
  else return -1;
  if (target < 0 || (uint64_t)target > io->size) return -1;
  io->pos = (size_t)target;
  return target;
}

static void amb_stream_close(amb_stream_t *st) {
  av_frame_free(&st->frame);
  av_packet_free(&st->pkt);
  swr_free(&st->swr);
  av_free(st->abuf);
  avcodec_free_context(&st->dec);
  AVIOContext *pb = st->pb;
  avformat_close_input(&st->fmt);
  if (pb) {
    av_freep(&pb->buffer);
    avio_context_free(&pb);
  }
  memset(st, 0, sizeof *st);
  st->aidx = -1;
}

static int amb_stream_setup_decoder(amb_stream_t *st) {
  if (avformat_find_stream_info(st->fmt, NULL) < 0) return -1;
  st->aidx = av_find_best_stream(st->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
  if (st->aidx < 0) return -1;
  AVStream *s = st->fmt->streams[st->aidx];
  const AVCodec *codec = avcodec_find_decoder(s->codecpar->codec_id);
  if (!codec) return -1;
  st->dec = avcodec_alloc_context3(codec);
  if (!st->dec) return -1;
  avcodec_parameters_to_context(st->dec, s->codecpar);
  if (avcodec_open2(st->dec, codec, NULL) < 0) return -1;

  AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
  if (swr_alloc_set_opts2(&st->swr, &out_layout, AV_SAMPLE_FMT_S16, MIXER_RATE,
                          &st->dec->ch_layout, st->dec->sample_fmt, st->dec->sample_rate, 0, NULL) < 0 ||
      swr_init(st->swr) < 0)
    return -1;

  st->pkt = av_packet_alloc();
  st->frame = av_frame_alloc();
  return (st->pkt && st->frame) ? 0 : -1;
}

static int amb_stream_open_mem(amb_stream_t *st, const uint8_t *data, size_t size) {
  amb_stream_close(st);
  if (!data || size == 0) return -1;
  uint8_t *buf = av_malloc(AVIO_BUF_SIZE);
  if (!buf) return -1;
  st->mem = (mem_io_t){data, size, 0};
  st->pb = avio_alloc_context(buf, AVIO_BUF_SIZE, 0, &st->mem, mem_read, NULL, mem_seek);
  if (!st->pb) {
    av_free(buf);
    return -1;
  }
  st->fmt = avformat_alloc_context();
  if (!st->fmt) {
    amb_stream_close(st);
    return -1;
  }
  st->fmt->pb = st->pb;
  st->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
  if (avformat_open_input(&st->fmt, NULL, NULL, NULL) < 0 || amb_stream_setup_decoder(st) != 0) {
    amb_stream_close(st);
    return -1;
  }
  return 0;
}

static int amb_stream_open_file(amb_stream_t *st, const char *path) {
  amb_stream_close(st);
  if (avformat_open_input(&st->fmt, path, NULL, NULL) < 0 || amb_stream_setup_decoder(st) != 0) {
    amb_stream_close(st);
    return -1;
  }
  return 0;
}

/* Pré-decodifica aplausos.mp3 inteiro para PCM S16 48 kHz estéreo em RAM. */
static void decode_applause(mixer_t *m) {
  amb_stream_t st = {0};
  st.aidx = -1;
  if (amb_stream_open_mem(&st, aplausos_mp3, (size_t)aplausos_mp3_size) != 0) {
    printf("[mixer] falha ao abrir aplausos embutidos\n");
    return;
  }
  int cap = MIXER_RATE * 8;
  int16_t *pcm = malloc((size_t)cap * MIXER_BYTES_PER_FRAME);
  if (!pcm) {
    amb_stream_close(&st);
    return;
  }
  int total = 0;
  for (;;) {
    int err = av_read_frame(st.fmt, st.pkt);
    if (err < 0) {
      avcodec_send_packet(st.dec, NULL);
    } else {
      int match = (st.pkt->stream_index == st.aidx);
      if (match) avcodec_send_packet(st.dec, st.pkt);
      av_packet_unref(st.pkt);
      if (!match) continue;
    }
    while (avcodec_receive_frame(st.dec, st.frame) == 0) {
      int out_n = swr_get_out_samples(st.swr, st.frame->nb_samples);
      int need = out_n * MIXER_BYTES_PER_FRAME;
      if (need > st.abuf_size) {
        av_free(st.abuf);
        st.abuf = av_malloc((size_t)need);
        st.abuf_size = st.abuf ? need : 0;
      }
      if (st.abuf) {
        int got = swr_convert(st.swr, &st.abuf, out_n, (const uint8_t **)st.frame->extended_data,
                              st.frame->nb_samples);
        if (got > 0) {
          if (total + got > cap) {
            int ncap = (total + got) * 2;
            int16_t *np = realloc(pcm, (size_t)ncap * MIXER_BYTES_PER_FRAME);
            if (!np) { av_frame_unref(st.frame); goto done; }
            pcm = np;
            cap = ncap;
          }
          memcpy(pcm + (size_t)total * MIXER_CHANNELS, st.abuf, (size_t)got * MIXER_BYTES_PER_FRAME);
          total += got;
        }
      }
      av_frame_unref(st.frame);
    }
    if (err < 0) break;
  }
done:
  amb_stream_close(&st);
  m->app_pcm = pcm;
  m->app_frames = total;
  m->app_pos = total; /* parado no boot */
  printf("[mixer] aplausos prontos: %.2fs (%d frames)\n", (double)total / MIXER_RATE, total);
}

/* ---------- Callback SDL (thread de áudio, zero malloc/free) ---------- */

/* Soft-limiter suave acima de ±28000: evita clipping áspero no Bluetooth quando
 * karaokê + aplausos sobrepõem em volumes altos (75–100%). */
static int16_t soft_clip_s16(float v) {
  const float knee = 28000.0f;
  const float head = 4767.0f;
  if (v > knee) v = knee + head * tanhf((v - knee) / head);
  else if (v < -knee) v = -knee - head * tanhf((-v - knee) / head);
  if (v > 32767.0f) return 32767;
  if (v < -32768.0f) return -32768;
  return (int16_t)v;
}

static void audio_callback(void *userdata, Uint8 *stream, int len) {
  mixer_t *m = userdata;
  int16_t *out = (int16_t *)stream;
  int total = len / MIXER_BYTES_PER_FRAME;

  const float fade_in_step = 1.0f / (1.2f * (float)MIXER_RATE);
  const float fade_out_step = 1.0f / (0.8f * (float)MIXER_RATE);
  const float target_fade = (m->amb_enabled && m->amb_allowed) ? 1.0f : 0.0f;
  const float k_target = m->k_vol * m->k_vol;
  const float app_gain = m->k_vol * m->k_vol;
  const float amb_base = m->k_vol > 0.0f ? (m->amb_vol * m->amb_vol) : 0.0f;

  for (int done = 0; done < total;) {
    int chunk = total - done < MIX_FRAMES ? total - done : MIX_FRAMES;
    memset(m->out_mix, 0, (size_t)chunk * MIXER_CHANNELS * sizeof(float));

    /* 1. Karaokê (pausa congela ring e frames_played sem pausar dispositivo SDL) */
    if (m->k_active && !m->k_paused && m->k_fill > 0) {
      int kn = chunk < m->k_fill ? chunk : m->k_fill;
      float sum_sq = 0.0f;
      for (int i = 0; i < kn; i++) {
        const int16_t *in = &m->k_ring[((m->k_read + i) % RING_FRAMES) * MIXER_CHANNELS];
        float l = (float)in[0], r = (float)in[1];
        m->k_mix[i * 2] = l;
        m->k_mix[i * 2 + 1] = r;
        sum_sq += l * l + r * r;
      }
      m->k_rms = sqrtf(sum_sq / (float)(kn * 2)) / 32768.0f;
      pitch_process(&m->k_pitch, m->k_mix, kn);

      float g = m->k_gain;
      float step = (k_target - g) / (float)kn;
      for (int i = 0; i < kn; i++) {
        g += step;
        m->out_mix[i * 2] += m->k_mix[i * 2] * g;
        m->out_mix[i * 2 + 1] += m->k_mix[i * 2 + 1] * g;
      }
      m->k_gain = k_target;
      m->k_read = (m->k_read + kn) % RING_FRAMES;
      m->k_fill -= kn;
      m->k_frames_played += kn;
    } else {
      m->k_rms = 0.0f;
      m->k_gain = k_target;
    }

    /* 2. Aplausos (one-shot) */
    if (m->app_pcm && m->app_pos < m->app_frames) {
      int an = m->app_frames - m->app_pos;
      if (an > chunk) an = chunk;
      for (int i = 0; i < an; i++) {
        const int16_t *s = &m->app_pcm[(m->app_pos + i) * MIXER_CHANNELS];
        m->out_mix[i * 2] += (float)s[0] * app_gain;
        m->out_mix[i * 2 + 1] += (float)s[1] * app_gain;
      }
      m->app_pos += an;
    }

    /* 3. Música ambiente (com fade suave por amostra) */
    float fade = m->amb_fade;
    for (int i = 0; i < chunk; i++) {
      if (fade < target_fade) {
        fade += fade_in_step;
        if (fade > target_fade) fade = target_fade;
      } else if (fade > target_fade) {
        fade -= fade_out_step;
        if (fade < target_fade) fade = target_fade;
      }
      if (fade > 0.00001f && m->amb_fill > 0) {
        const int16_t *s = &m->amb_ring[m->amb_read * MIXER_CHANNELS];
        float g = amb_base * fade;
        m->out_mix[i * 2] += (float)s[0] * g;
        m->out_mix[i * 2 + 1] += (float)s[1] * g;
        m->amb_read = (m->amb_read + 1) % RING_FRAMES;
        m->amb_fill--;
      }
    }
    m->amb_fade = fade;

    /* Soft-limit final seguro para S16 */
    for (int i = 0; i < chunk * MIXER_CHANNELS; i++)
      out[done * MIXER_CHANNELS + i] = soft_clip_s16(m->out_mix[i]);
    done += chunk;
  }
}

/* ---------- Ciclo de vida ---------- */

mixer_t *mixer_init(void) {
  mixer_t *m = calloc(1, sizeof *m);
  if (!m) return NULL;
  m->amb.aidx = -1;
  m->k_ring = malloc((size_t)RING_FRAMES * MIXER_BYTES_PER_FRAME);
  m->amb_ring = malloc((size_t)RING_FRAMES * MIXER_BYTES_PER_FRAME);
  if (!m->k_ring || !m->amb_ring) {
    mixer_free(m);
    return NULL;
  }
  m->k_vol = 0.5f;
  m->k_gain = 0.25f;
  m->amb_vol = 0.35f;
  pitch_init(&m->k_pitch);
  decode_applause(m);
  shuffle_init(&m->amb_bag, assets_ambient_count(), (unsigned)time(NULL));

  SDL_AudioSpec want, have;
  SDL_zero(want);
  want.freq = MIXER_RATE;
  want.format = AUDIO_S16SYS;
  want.channels = MIXER_CHANNELS;
  want.samples = 1024;
  want.callback = audio_callback;
  want.userdata = m;
  m->dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
  if (!m->dev) {
    printf("[mixer] SDL_OpenAudioDevice falhou: %s\n", SDL_GetError());
    mixer_free(m);
    return NULL;
  }
  if (have.freq != MIXER_RATE || have.channels != MIXER_CHANNELS || have.format != AUDIO_S16SYS) {
    printf("[mixer] formato diferente (%d Hz, %d ch)\n", have.freq, have.channels);
    mixer_free(m);
    return NULL;
  }
  SDL_PauseAudioDevice(m->dev, 0);
  printf("[mixer] dispositivo persistente aberto (48 kHz estereo)\n");
  return m;
}

void mixer_free(mixer_t *m) {
  if (!m) return;
  if (m->dev) SDL_CloseAudioDevice(m->dev);
  amb_stream_close(&m->amb);
  shuffle_free(&m->amb_bag);
  free(m->amb_files);
  free(m->app_pcm);
  free(m->k_ring);
  free(m->amb_ring);
  free(m);
}

/* ---------- Canal Karaokê ---------- */

void mixer_karaoke_begin(mixer_t *m, int semitones) {
  if (!m) return;
  SDL_LockAudioDevice(m->dev);
  m->k_read = m->k_write = m->k_fill = 0;
  m->k_frames_played = 0;
  m->k_paused = 0;
  m->k_active = 1;
  /* Preserva k_vol/k_gain atuais (não estoura aplausos nem desmuta ambiente). */
  m->k_gain = m->k_vol * m->k_vol;
  m->k_rms = 0.0f;
  pitch_init(&m->k_pitch);
  pitch_set_semitones(&m->k_pitch, semitones);
  SDL_UnlockAudioDevice(m->dev);
}

void mixer_karaoke_end(mixer_t *m) {
  if (!m) return;
  SDL_LockAudioDevice(m->dev);
  m->k_active = 0;
  m->k_paused = 0;
  m->k_read = m->k_write = m->k_fill = 0;
  m->k_rms = 0.0f;
  SDL_UnlockAudioDevice(m->dev);
}

void mixer_karaoke_flush(mixer_t *m) {
  if (!m) return;
  SDL_LockAudioDevice(m->dev);
  m->k_read = m->k_write = m->k_fill = 0;
  m->k_frames_played = 0;
  m->k_rms = 0.0f;
  pitch_reset(&m->k_pitch);
  SDL_UnlockAudioDevice(m->dev);
}

int mixer_karaoke_push(mixer_t *m, const int16_t *samples, int frames) {
  if (!m || frames <= 0) return 0;
  SDL_LockAudioDevice(m->dev);
  int space = RING_FRAMES - m->k_fill;
  if (frames > space) frames = space;
  for (int i = 0; i < frames; i++) {
    int16_t *dst = &m->k_ring[((m->k_write + i) % RING_FRAMES) * MIXER_CHANNELS];
    dst[0] = samples[i * 2];
    dst[1] = samples[i * 2 + 1];
  }
  m->k_write = (m->k_write + frames) % RING_FRAMES;
  m->k_fill += frames;
  SDL_UnlockAudioDevice(m->dev);
  return frames;
}

int mixer_karaoke_fill(const mixer_t *m) {
  if (!m) return 0;
  SDL_LockAudioDevice(m->dev);
  int f = m->k_fill;
  SDL_UnlockAudioDevice(m->dev);
  return f;
}

int64_t mixer_karaoke_frames_played(const mixer_t *m) {
  if (!m) return 0;
  SDL_LockAudioDevice(m->dev);
  int64_t p = m->k_frames_played;
  SDL_UnlockAudioDevice(m->dev);
  return p;
}

void mixer_karaoke_set_paused(mixer_t *m, int paused) {
  if (!m) return;
  SDL_LockAudioDevice(m->dev);
  m->k_paused = paused ? 1 : 0;
  SDL_UnlockAudioDevice(m->dev);
}

void mixer_karaoke_set_volume(mixer_t *m, float volume) {
  if (!m) return;
  if (volume < 0) volume = 0;
  if (volume > 1) volume = 1;
  SDL_LockAudioDevice(m->dev);
  m->k_vol = volume;
  if (!m->k_active || m->k_frames_played == 0) m->k_gain = volume * volume;
  SDL_UnlockAudioDevice(m->dev);
}

void mixer_karaoke_set_pitch(mixer_t *m, int semitones) {
  if (!m) return;
  SDL_LockAudioDevice(m->dev);
  pitch_set_semitones(&m->k_pitch, semitones);
  SDL_UnlockAudioDevice(m->dev);
}

float mixer_karaoke_rms(const mixer_t *m) {
  if (!m) return 0.0f;
  SDL_LockAudioDevice(m->dev);
  float r = m->k_rms;
  SDL_UnlockAudioDevice(m->dev);
  return r;
}

/* ---------- Canal Aplausos ---------- */

void mixer_play_applause(mixer_t *m) {
  if (!m || !m->app_pcm || m->app_frames <= 0) return;
  SDL_LockAudioDevice(m->dev);
  m->app_pos = 0;
  SDL_UnlockAudioDevice(m->dev);
  printf("[mixer] aplausos disparados\n");
}

/* ---------- Canal Música Ambiente ---------- */

static int is_ambient_audio(const char *name) {
  static const char *const exts[] = {".mp3", ".m4a", ".aac", ".ogg", ".wav", ".flac"};
  size_t len = strlen(name);
  for (size_t i = 0; i < sizeof exts / sizeof exts[0]; i++) {
    size_t el = strlen(exts[i]);
    if (len > el && strcasecmp(name + len - el, exts[i]) == 0) return 1;
  }
  return 0;
}

static void scan_ambient_dir(mixer_t *m, const char *root) {
  m->amb_file_count = 0;
  if (!m->amb_files) {
    m->amb_files = malloc(AMB_MAX_FILES * sizeof *m->amb_files);
    if (!m->amb_files) return;
  }
  char (*stack)[1024] = malloc(64 * sizeof *stack);
  if (!stack) return;
  int sp = 0;
  snprintf(stack[sp++], 1024, "%s", root);
  while (sp > 0 && m->amb_file_count < AMB_MAX_FILES) {
    char dirpath[1024];
    snprintf(dirpath, sizeof dirpath, "%s", stack[--sp]);
    DIR *d = opendir(dirpath);
    if (!d) continue;
    struct dirent *ent;
    while ((ent = readdir(d)) && m->amb_file_count < AMB_MAX_FILES) {
      const char *name = ent->d_name;
      if (name[0] == '.' || strcmp(name, "__MACOSX") == 0) continue;
      char full[1024];
      snprintf(full, sizeof full, "%s/%s", dirpath, name);
      int is_dir = ent->d_type == DT_DIR;
      if (ent->d_type == DT_UNKNOWN || ent->d_type == DT_LNK) {
        struct stat st;
        if (stat(full, &st) != 0) continue;
        is_dir = S_ISDIR(st.st_mode);
      }
      if (is_dir) {
        if (sp < 64) snprintf(stack[sp++], 1024, "%s", full);
      } else if (is_ambient_audio(name)) {
        snprintf(m->amb_files[m->amb_file_count++], 1024, "%s", full);
      }
    }
    closedir(d);
  }
  free(stack);
}

static void reload_ambient_source(mixer_t *m) {
  amb_stream_close(&m->amb);
  SDL_LockAudioDevice(m->dev);
  m->amb_read = m->amb_write = m->amb_fill = 0;
  SDL_UnlockAudioDevice(m->dev);

  m->amb_using_custom = 0;
  m->amb_zero_streak = 0;
  if (m->amb_use_folder && m->amb_folder[0]) {
    char resolved[512];
    if (config_resolve_usb_path(m->amb_folder, "/mnt/usb", resolved, sizeof resolved)) {
      scan_ambient_dir(m, resolved);
      if (m->amb_file_count > 0) m->amb_using_custom = 1;
    }
  }
  shuffle_free(&m->amb_bag);
  int count = m->amb_using_custom ? m->amb_file_count : assets_ambient_count();
  shuffle_init(&m->amb_bag, count, (unsigned)time(NULL) ^ (unsigned)SDL_GetTicks());
  printf("[mixer] ambiente: %s (%d faixas)\n", m->amb_using_custom ? "pasta USB" : "embutidas", count);
}

void mixer_ambient_configure(mixer_t *m, int enabled, int volume_pct, int use_folder,
                             const char *folder_path) {
  if (!m) return;
  if (volume_pct < 10) volume_pct = 10;
  if (volume_pct > 100) volume_pct = 100;
  int src_changed = (m->amb_use_folder != (use_folder ? 1 : 0)) ||
                    strcmp(m->amb_folder, folder_path ? folder_path : "") != 0;
  m->amb_use_folder = use_folder ? 1 : 0;
  snprintf(m->amb_folder, sizeof m->amb_folder, "%s", folder_path ? folder_path : "");

  SDL_LockAudioDevice(m->dev);
  m->amb_enabled = enabled ? 1 : 0;
  m->amb_vol = volume_pct / 100.0f;
  SDL_UnlockAudioDevice(m->dev);

  if (src_changed) reload_ambient_source(m);
}

void mixer_ambient_set_allowed(mixer_t *m, int allowed) {
  if (!m) return;
  SDL_LockAudioDevice(m->dev);
  m->amb_allowed = allowed ? 1 : 0;
  SDL_UnlockAudioDevice(m->dev);
}

int mixer_ambient_is_busy(const mixer_t *m) {
  if (!m) return 0;
  SDL_LockAudioDevice(m->dev);
  int busy = (m->amb_enabled && m->amb_allowed) || m->amb_fade > 0.0001f;
  SDL_UnlockAudioDevice(m->dev);
  return busy;
}

static void fallback_ambient_builtin(mixer_t *m) {
  printf("[mixer] pasta ambiente falhou, voltando para faixas embutidas\n");
  m->amb_using_custom = 0;
  m->amb_zero_streak = 0;
  shuffle_free(&m->amb_bag);
  shuffle_init(&m->amb_bag, assets_ambient_count(), (unsigned)time(NULL));
}

static int open_next_ambient_track(mixer_t *m) {
  if (m->amb_using_custom && m->amb_file_count > 0) {
    int tries = m->amb_file_count < 5 ? m->amb_file_count : 5;
    for (int i = 0; i < tries; i++) {
      int idx = shuffle_next(&m->amb_bag);
      if (idx >= 0 && idx < m->amb_file_count &&
          amb_stream_open_file(&m->amb, m->amb_files[idx]) == 0)
        return 0;
    }
    fallback_ambient_builtin(m);
  }
  int idx = shuffle_next(&m->amb_bag);
  if (idx < 0) return -1;
  embedded_track_t tr = assets_ambient_track(idx);
  return amb_stream_open_mem(&m->amb, tr.data, (size_t)tr.size);
}

void mixer_ambient_tick(mixer_t *m) {
  if (!m) return;
  SDL_LockAudioDevice(m->dev);
  int want = m->amb_enabled && m->amb_allowed;
  int fading = m->amb_fade > 0.0001f;
  int fill = m->amb_fill;
  SDL_UnlockAudioDevice(m->dev);

  if (!want && !fading) {
    if (m->amb.fmt) {
      amb_stream_close(&m->amb);
      SDL_LockAudioDevice(m->dev);
      m->amb_read = m->amb_write = m->amb_fill = 0;
      SDL_UnlockAudioDevice(m->dev);
    }
    return;
  }

  if (fill >= AMB_AHEAD_FRAMES) return;

  if (!m->amb.fmt) {
    if (!want) return;
    if (open_next_ambient_track(m) != 0) return;
  }

  /* Limita pacotes por tick para nunca travar a UI/navegação. */
  for (int steps = 0; steps < 16 && fill < AMB_AHEAD_FRAMES; steps++) {
    int err = av_read_frame(m->amb.fmt, m->amb.pkt);
    if (err < 0) {
      int had_frames = m->amb.produced_frames;
      amb_stream_close(&m->amb);
      if (m->amb_using_custom && !had_frames) {
        int limit = m->amb_file_count < 5 ? m->amb_file_count : 5;
        if (++m->amb_zero_streak >= limit) fallback_ambient_builtin(m);
      }
      break;
    }
    int match = (m->amb.pkt->stream_index == m->amb.aidx);
    if (match) avcodec_send_packet(m->amb.dec, m->amb.pkt);
    av_packet_unref(m->amb.pkt);
    if (!match) continue;

    while (avcodec_receive_frame(m->amb.dec, m->amb.frame) == 0) {
      int out_n = swr_get_out_samples(m->amb.swr, m->amb.frame->nb_samples);
      int need = out_n * MIXER_BYTES_PER_FRAME;
      if (need > m->amb.abuf_size) {
        av_free(m->amb.abuf);
        m->amb.abuf = av_malloc((size_t)need);
        m->amb.abuf_size = m->amb.abuf ? need : 0;
      }
      if (m->amb.abuf) {
        int got = swr_convert(m->amb.swr, &m->amb.abuf, out_n,
                              (const uint8_t **)m->amb.frame->extended_data,
                              m->amb.frame->nb_samples);
        if (got > 0) {
          m->amb.produced_frames = 1;
          m->amb_zero_streak = 0;
          const int16_t *src = (const int16_t *)m->amb.abuf;
          SDL_LockAudioDevice(m->dev);
          int space = RING_FRAMES - m->amb_fill;
          if (got > space) got = space;
          for (int i = 0; i < got; i++) {
            int16_t *dst = &m->amb_ring[((m->amb_write + i) % RING_FRAMES) * MIXER_CHANNELS];
            dst[0] = src[i * 2];
            dst[1] = src[i * 2 + 1];
          }
          m->amb_write = (m->amb_write + got) % RING_FRAMES;
          m->amb_fill += got;
          fill = m->amb_fill;
          SDL_UnlockAudioDevice(m->dev);
        }
      }
      av_frame_unref(m->amb.frame);
    }
  }
}
