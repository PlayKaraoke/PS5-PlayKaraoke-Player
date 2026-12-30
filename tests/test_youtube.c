#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "youtube.h"

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { fails++; printf("FAIL: %s\n", msg); } else printf("ok   %s\n", msg); } while (0)

static void write_sized(const char *path, size_t n, time_t mtime) {
  FILE *f = fopen(path, "wb");
  if (!f) return;
  for (size_t i = 0; i < n; i++) fputc('x', f);
  fclose(f);
  struct utimbuf tb = {mtime, mtime};
  utime(path, &tb);
}

int main(void) {
  /* 1. Query builder */
  char q[256];
  yt_build_search_query("Evidências", q, sizeof q);
  CHECK(strcmp(q, "Evidências karaoke") == 0, "appends ' karaoke' when missing");
  yt_build_search_query("Evidencias karaoke", q, sizeof q);
  CHECK(strcmp(q, "Evidencias karaoke") == 0, "keeps existing 'karaoke'");
  yt_build_search_query("Evidências KARAOKÊ versão", q, sizeof q);
  CHECK(strcmp(q, "Evidências KARAOKÊ versão") == 0, "recognizes accented uppercase KARAOKÊ");
  yt_build_search_query("Bohemian Rhapsody instrumental", q, sizeof q);
  CHECK(strcmp(q, "Bohemian Rhapsody instrumental") == 0, "recognizes instrumental");
  yt_build_search_query("Adele Hello playback", q, sizeof q);
  CHECK(strcmp(q, "Adele Hello playback") == 0, "recognizes playback");

  /* 2. ID & yt:// path validation */
  CHECK(yt_valid_id("tfhwXKd1W_o") == 1, "valid 11-char ID");
  CHECK(yt_valid_id("-TkjoqA5j_U") == 1, "valid ID with leading dash");
  CHECK(yt_valid_id("short123") == 0, "rejects short ID");
  CHECK(yt_valid_id("toolong12345") == 0, "rejects 12-char ID");
  CHECK(yt_valid_id("../etc/pass") == 0, "rejects traversal chars in ID");
  CHECK(yt_valid_id("abc/defghij") == 0, "rejects slash in ID");

  char p[512], id[12];
  CHECK(yt_make_path("tfhwXKd1W_o", "Singer / Karaokê", "Evidências.. (Ao Vivo)\n", p, sizeof p) == 0,
        "yt_make_path succeeds");
  CHECK(yt_is_path(p) == 1, "yt_is_path recognizes created path");
  CHECK(strstr(p, "..") == NULL && strchr(p, '\n') == NULL, "yt_make_path strips traversal and newlines");
  CHECK(yt_extract_id(p, id) == 1 && strcmp(id, "tfhwXKd1W_o") == 0, "yt_extract_id roundtrips");
  CHECK(yt_is_path("yt://../evil/x.mp4") == 0, "yt_is_path rejects malformed ID");
  CHECK(yt_is_path("/mnt/usb0/song.mp4") == 0, "yt_is_path false for local paths");

  /* 3. InnerTube /search JSON parser (skips ads & lives, extracts visitorData) */
  const char *search_json =
      "{"
      "\"responseContext\":{\"visitorData\":\"CgsTESTVISITOR123\"},"
      "\"contents\":{\"twoColumnSearchResultsRenderer\":{\"primaryContents\":{"
      "\"sectionListRenderer\":{\"contents\":[{\"itemSectionRenderer\":{\"contents\":["
      "  {\"adSlotRenderer\":{\"fulfillmentContent\":{\"videoRenderer\":{\"videoId\":\"ADVIDEO1234\","
      "    \"title\":{\"runs\":[{\"text\":\"Ad Song\"}]},\"lengthText\":{\"simpleText\":\"0:30\"}}}}},"
      "  {\"videoRenderer\":{\"videoId\":\"LIVEVIDEO12\","
      "    \"title\":{\"runs\":[{\"text\":\"Karaoke 24/7 Live\"}]},"
      "    \"ownerText\":{\"runs\":[{\"text\":\"LiveCh\"}]}}},"
      "  {\"videoRenderer\":{\"videoId\":\"tfhwXKd1W_o\","
      "    \"title\":{\"runs\":[{\"text\":\"Evidências \"},{\"text\":\"(Karaokê)\"}]},"
      "    \"ownerText\":{\"runs\":[{\"text\":\"Singer! Karaokê\"}]},"
      "    \"lengthText\":{\"simpleText\":\"4:58\"}}},"
      "  {\"videoRenderer\":{\"videoId\":\"TGXkdU9S0OU\","
      "    \"title\":{\"simpleText\":\"Bohemian Rhapsody Karaoke\"},"
      "    \"longBylineText\":{\"runs\":[{\"text\":\"Queen Karaoke\"}]},"
      "    \"lengthText\":{\"simpleText\":\"5:55\"}}}"
      "]}}]}}}}}";

  yt_result_t res[10];
  char visitor[256] = "";
  int nr = yt_parse_search_json(search_json, strlen(search_json), res, 10, visitor, sizeof visitor);
  CHECK(strcmp(visitor, "CgsTESTVISITOR123") == 0, "extracts visitorData from search response");
  CHECK(nr == 2, "returns exactly 2 valid videos (skips adSlotRenderer and live without duration)");
  CHECK(nr >= 1 && strcmp(res[0].video_id, "tfhwXKd1W_o") == 0 &&
        strcmp(res[0].title, "Evidências (Karaokê)") == 0 &&
        strcmp(res[0].channel, "Singer! Karaokê") == 0 &&
        strcmp(res[0].duration, "4:58") == 0 && yt_is_path(res[0].path),
        "parses first videoRenderer accurately");
  CHECK(nr >= 2 && strcmp(res[1].video_id, "TGXkdU9S0OU") == 0 &&
        strcmp(res[1].title, "Bohemian Rhapsody Karaoke") == 0 &&
        strcmp(res[1].channel, "Queen Karaoke") == 0 &&
        strcmp(res[1].duration, "5:55") == 0,
        "parses second videoRenderer with simpleText/longBylineText");

  /* 4. InnerTube /player JSON parser */
  const char *player_ok =
      "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
      "\"formats\":[{\"itag\":18,\"mimeType\":\"video/mp4\",\"url\":\"https://ex/18.mp4\"}],"
      "\"adaptiveFormats\":["
      "  {\"itag\":137,\"mimeType\":\"video/mp4; codecs=\\\"avc1.640028\\\"\",\"url\":\"https://ex/1080.mp4\"},"
      "  {\"itag\":136,\"mimeType\":\"video/mp4; codecs=\\\"avc1.4D401F\\\"\",\"url\":\"https://ex/720.mp4\",\"contentLength\":\"6700000\"},"
      "  {\"itag\":135,\"mimeType\":\"video/mp4; codecs=\\\"avc1.4D401E\\\"\",\"url\":\"https://ex/480.mp4\"},"
      "  {\"itag\":139,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.5\\\"\",\"url\":\"https://ex/139.m4a\"},"
      "  {\"itag\":140,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\",\"url\":\"https://ex/140.m4a\",\"contentLength\":\"4800000\"},"
      "  {\"itag\":251,\"mimeType\":\"audio/webm; codecs=\\\"opus\\\"\",\"url\":\"https://ex/251.webm\"}"
      "]}}";

  yt_streams_t st;
  CHECK(yt_parse_player_json(player_ok, strlen(player_ok), &st) == 0, "parses OK player response");
  CHECK(!st.is_progressive && strcmp(st.video_url, "https://ex/720.mp4") == 0 &&
        strcmp(st.audio_url, "https://ex/140.m4a") == 0,
        "prefers 720p (136) + AAC 128k (140) over 1080p/480p/139/opus");

  /* Fallback to progressive when only opus audio or ciphered adaptive */
  const char *player_prog =
      "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
      "\"formats\":[{\"itag\":18,\"mimeType\":\"video/mp4\",\"url\":\"https://ex/18.mp4\"}],"
      "\"adaptiveFormats\":["
      "  {\"itag\":136,\"mimeType\":\"video/mp4\",\"signatureCipher\":\"s=xyz\"},"
      "  {\"itag\":251,\"mimeType\":\"audio/webm; codecs=\\\"opus\\\"\",\"url\":\"https://ex/251.webm\"}"
      "]}}";
  CHECK(yt_parse_player_json(player_prog, strlen(player_prog), &st) == 0 &&
        st.is_progressive && strcmp(st.video_url, "https://ex/18.mp4") == 0 && st.audio_url[0] == '\0',
        "falls back to progressive itag 18 when adaptive AAC/direct URL missing");

  const char *player_fail = "{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\",\"reason\":\"Sign in\"}}";
  CHECK(yt_parse_player_json(player_fail, strlen(player_fail), &st) != 0, "rejects LOGIN_REQUIRED");

  /* Cap at 720p max: skips 1080p (itag 137) and picks 480p (135) + extracts clen from URL */
  const char *player_no1080 =
      "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"adaptiveFormats\":["
      "  {\"itag\":137,\"mimeType\":\"video/mp4\",\"url\":\"https://ex/1080.mp4\"},"
      "  {\"itag\":135,\"mimeType\":\"video/mp4\",\"url\":\"https://ex/480.mp4?clen=2345678\"},"
      "  {\"itag\":140,\"mimeType\":\"audio/mp4\",\"url\":\"https://ex/140.m4a&clen=1234567\"}"
      "]}}";
  CHECK(yt_parse_player_json(player_no1080, strlen(player_no1080), &st) == 0 &&
        strcmp(st.video_url, "https://ex/480.mp4?clen=2345678") == 0 &&
        st.video_bytes == 2345678ULL && st.audio_bytes == 1234567ULL,
        "never selects 1080p (137), caps at <=720p and falls back to URL clen=");

  /* Long URL (>= 2048 bytes preserved, >= 4096 bytes skipped without silent truncation) */
  {
    char long2500[2600];
    memcpy(long2500, "https://rr1.googlevideo.com/videoplayback?", 42);
    memset(long2500 + 42, 'a', 2500 - 42);
    long2500[2500] = '\0';
    char long4500[4600];
    memcpy(long4500, "https://rr2.googlevideo.com/videoplayback?", 42);
    memset(long4500 + 42, 'b', 4500 - 42);
    long4500[4500] = '\0';
    char *big = malloc(12000);
    snprintf(big, 12000,
             "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"adaptiveFormats\":["
             "{\"itag\":136,\"mimeType\":\"video/mp4\",\"url\":\"%s\"},"
             "{\"itag\":140,\"mimeType\":\"audio/mp4\",\"url\":\"https://ex/140.m4a\"}"
             "]}}",
             long2500);
    CHECK(yt_parse_player_json(big, strlen(big), &st) == 0 && strlen(st.video_url) == 2500 &&
          strcmp(st.video_url, long2500) == 0,
          "preserves 2500-byte googlevideo URL without truncation");
    snprintf(big, 12000,
             "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"adaptiveFormats\":["
             "{\"itag\":136,\"mimeType\":\"video/mp4\",\"url\":\"%s\"},"
             "{\"itag\":135,\"mimeType\":\"video/mp4\",\"url\":\"https://ex/480.mp4\"},"
             "{\"itag\":140,\"mimeType\":\"audio/mp4\",\"url\":\"https://ex/140.m4a\"}"
             "]}}",
             long4500);
    CHECK(yt_parse_player_json(big, strlen(big), &st) == 0 &&
          strcmp(st.video_url, "https://ex/480.mp4") == 0,
          "skips oversized >=4096-byte URL instead of truncating and selects next itag");
    free(big);
  }

  /* 5. Cache temp cleanup & LRU eviction */
  char tmp[] = "/tmp/pk_ytcache_XXXXXX";
  CHECK(mkdtemp(tmp) != NULL, "mkdtemp ok");
  char f1[512], f2[512], f3[512], fp[512], ft[512];
  snprintf(f1, sizeof f1, "%s/OLDEST11111.mp4", tmp);
  snprintf(f2, sizeof f2, "%s/MIDDLE22222.mp4", tmp);
  snprintf(f3, sizeof f3, "%s/NEWEST33333.mp4", tmp);
  snprintf(fp, sizeof fp, "%s/DEAD4444444.v.part", tmp);
  snprintf(ft, sizeof ft, "%s/DEAD5555555.mp4.tmp", tmp);
  write_sized(f1, 1000, 1000);
  write_sized(f2, 1000, 2000);
  write_sized(f3, 1000, 3000);
  write_sized(fp, 500, 4000);
  write_sized(ft, 500, 4000);

  yt_cache_clean_temps(tmp);
  CHECK(access(fp, F_OK) != 0 && access(ft, F_OK) != 0 && access(f1, F_OK) == 0,
        "yt_cache_clean_temps removes .part/.tmp and preserves .mp4");

  /* Evict down to 1500 bytes while protecting OLDEST11111 -> should evict MIDDLE22222 and NEWEST33333 */
  yt_cache_evict(tmp, 1500, "OLDEST11111", NULL);
  CHECK(access(f1, F_OK) == 0 && access(f2, F_OK) != 0 && access(f3, F_OK) != 0,
        "yt_cache_evict protects keep_id and removes oldest unprotected files until <= max_bytes");

  /* Re-populate and verify TWO protected IDs (prefetch keep_id + active playing protect_id) both survive */
  write_sized(f2, 1000, 2000);
  write_sized(f3, 1000, 3000);
  yt_cache_evict(tmp, 1500, "NEWEST33333", "OLDEST11111");
  CHECK(access(f1, F_OK) == 0 && access(f2, F_OK) != 0 && access(f3, F_OK) == 0,
        "yt_cache_evict protects both keep_id and playing protect_id");

  /* Re-populate and test normal oldest-first eviction */
  write_sized(f2, 1000, 2000);
  yt_cache_evict(tmp, 2200, NULL, NULL);
  CHECK(access(f1, F_OK) != 0 && access(f2, F_OK) == 0 && access(f3, F_OK) == 0,
        "yt_cache_evict deletes oldest mtime first when keep_id and protect_id are NULL");

  char cmd[512];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", tmp);
  (void)system(cmd);
  printf("%d falha(s)\n", fails);
  return fails != 0;
}
