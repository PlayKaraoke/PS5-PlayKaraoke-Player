/* PlayKaraoke PS5 — cliente HTTP/HTTPS (libcurl). Ver net_http.h. */

#include "net_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <curl/curl.h>

#include "assets.h"

#define PS5_SO_NBIO 0x1200

static int on_sockopt(void *clientp, curl_socket_t curlfd, curlsocktype purpose) {
  (void)clientp;
  (void)purpose;
#if defined(__PROSPERO__) || defined(__ORBIS__)
  int on = 1;
  (void)setsockopt(curlfd, SOL_SOCKET, PS5_SO_NBIO, &on, sizeof on);
#else
  (void)curlfd;
#endif
  return CURL_SOCKOPT_OK;
}

static void configure_easy(CURL *easy, const char *url, const char *const *headers,
                           struct curl_slist **hdr_list) {
  struct curl_blob roots;
  roots.data = (void *)cacert_pem;
  roots.len = (size_t)cacert_pem_size;
  roots.flags = CURL_BLOB_NOCOPY;

  curl_easy_setopt(easy, CURLOPT_URL, url);
  curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(easy, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(easy, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
  curl_easy_setopt(easy, CURLOPT_CAINFO_BLOB, &roots);
  curl_easy_setopt(easy, CURLOPT_CAINFO, NULL);
  curl_easy_setopt(easy, CURLOPT_CAPATH, NULL);
  curl_easy_setopt(easy, CURLOPT_SOCKOPTFUNCTION, on_sockopt);
  curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");

  *hdr_list = NULL;
  if (headers) {
    for (int i = 0; headers[i]; i++)
      *hdr_list = curl_slist_append(*hdr_list, headers[i]);
    if (*hdr_list) curl_easy_setopt(easy, CURLOPT_HTTPHEADER, *hdr_list);
  }
}

int net_http_global_init(void) {
  return curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK ? 0 : -1;
}

void net_http_global_cleanup(void) {
  curl_global_cleanup();
}

static int is_cancelled(int *cancel) {
  return cancel && __atomic_load_n(cancel, __ATOMIC_ACQUIRE) != 0;
}

typedef struct mem_buf {
  char *data;
  size_t len;
  size_t cap;
  size_t max;
  int *cancel;
  int aborted;
} mem_buf_t;

static size_t write_mem_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
  mem_buf_t *b = userdata;
  if (is_cancelled(b->cancel)) { b->aborted = 1; return 0; }
  size_t n = size * nmemb;
  if (b->len + n > b->max) return 0; /* aborta resposta gigante */
  if (b->len + n + 1 > b->cap) {
    size_t ncap = b->cap ? b->cap * 2 : 16384;
    while (ncap < b->len + n + 1) ncap *= 2;
    if (ncap > b->max + 1) ncap = b->max + 1;
    char *nd = realloc(b->data, ncap);
    if (!nd) return 0;
    b->data = nd;
    b->cap = ncap;
  }
  memcpy(b->data + b->len, ptr, n);
  b->len += n;
  b->data[b->len] = '\0';
  return n;
}

static int req_xfer_cb(void *clientp, curl_off_t dltotal, curl_off_t dlnow,
                       curl_off_t ultotal, curl_off_t ulnow) {
  (void)dltotal; (void)dlnow; (void)ultotal; (void)ulnow;
  mem_buf_t *b = clientp;
  if (is_cancelled(b->cancel)) { b->aborted = 1; return 1; }
  return 0;
}

int net_http_request(const char *method, const char *url, const char *const *headers,
                     const char *body, size_t body_len,
                     char **resp_out, size_t *resp_len, long *http_status,
                     size_t max_bytes, int timeout_sec, int *cancel) {
  if (resp_out) *resp_out = NULL;
  if (resp_len) *resp_len = 0;
  if (http_status) *http_status = 0;
  if (!url || !url[0]) return -1;
  if (is_cancelled(cancel)) return -2;

  CURL *easy = curl_easy_init();
  if (!easy) return -1;
  struct curl_slist *hdrs = NULL;
  configure_easy(easy, url, headers, &hdrs);

  mem_buf_t buf = {NULL, 0, 0, max_bytes > 0 ? max_bytes : (4u << 20), cancel, 0};
  curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write_mem_cb);
  curl_easy_setopt(easy, CURLOPT_WRITEDATA, &buf);
  if (cancel) {
    curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, req_xfer_cb);
    curl_easy_setopt(easy, CURLOPT_XFERINFODATA, &buf);
    curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
  }
  curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 10L);
  curl_easy_setopt(easy, CURLOPT_TIMEOUT, (long)(timeout_sec > 0 ? timeout_sec : 15));

  if (method && strcmp(method, "POST") == 0) {
    /* Desativa Expect: 100-continue do libcurl em POSTs HTTP/1.1. */
    hdrs = curl_slist_append(hdrs, "Expect:");
    curl_easy_setopt(easy, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(easy, CURLOPT_POST, 1L);
    curl_easy_setopt(easy, CURLOPT_POSTFIELDS, body ? body : "");
    curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body_len);
  }

  CURLcode rc = curl_easy_perform(easy);
  if (rc == CURLE_SSL_CONNECT_ERROR && !buf.aborted && !is_cancelled(cancel)) {
    /* OpenSSL 3.5 envia key share PQ grande; retry com curvas clássicas se cair. */
    buf.len = 0;
    if (buf.data) buf.data[0] = '\0';
    curl_easy_setopt(easy, CURLOPT_SSL_EC_CURVES, "X25519:P-256:P-384");
    rc = curl_easy_perform(easy);
  }
  long code = 0;
  curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
  if (http_status) *http_status = code;

  curl_slist_free_all(hdrs);
  curl_easy_cleanup(easy);

  if (buf.aborted || is_cancelled(cancel)) {
    free(buf.data);
    return -2;
  }
  if (rc != CURLE_OK) {
    printf("[http] %s %s falhou: %s (HTTP %ld)\n", method ? method : "GET", url,
           curl_easy_strerror(rc), code);
    free(buf.data);
    return -1;
  }

  if (!buf.data) {
    buf.data = calloc(1, 1);
    if (!buf.data) return -1;
  }
  if (resp_out) *resp_out = buf.data;
  else free(buf.data);
  if (resp_len) *resp_len = buf.len;
  return (code >= 200 && code < 300) ? 0 : -1;
}

#define DL_CHUNK_BYTES (4ULL * 1024ULL * 1024ULL)

typedef struct dl_ctx {
  FILE *f;
  int (*progress_cb)(void *ctx, uint64_t got, uint64_t total);
  void *user;
  int *cancel;
  int aborted;
  uint64_t base_got;
  uint64_t chunk_got;
  uint64_t total_expected;
} dl_ctx_t;

static size_t write_file_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
  dl_ctx_t *d = userdata;
  if (is_cancelled(d->cancel)) {
    d->aborted = 1;
    return 0;
  }
  size_t w = fwrite(ptr, size, nmemb, d->f);
  d->chunk_got += w * size;
  return w;
}

static int xfer_cb(void *clientp, curl_off_t dltotal, curl_off_t dlnow,
                   curl_off_t ultotal, curl_off_t ulnow) {
  (void)ultotal;
  (void)ulnow;
  dl_ctx_t *d = clientp;
  if (is_cancelled(d->cancel)) {
    d->aborted = 1;
    return 1;
  }
  if (d->progress_cb && (d->base_got > 0 || dlnow > 0)) {
    uint64_t got = d->base_got + (dlnow > 0 ? (uint64_t)dlnow : 0);
    uint64_t tot = d->total_expected > 0 ? d->total_expected
                 : (dltotal > 0 ? (uint64_t)dltotal : 0);
    if (d->progress_cb(d->user, got, tot) != 0) {
      d->aborted = 1;
      return 1;
    }
  }
  return 0;
}

int net_http_download_file(const char *url, const char *const *headers, const char *dst_path,
                           uint64_t known_size,
                           int (*progress_cb)(void *ctx, uint64_t got, uint64_t total),
                           void *ctx, int *cancel, long *http_status) {
  if (http_status) *http_status = 0;
  if (!url || !dst_path) return -1;
  if (is_cancelled(cancel)) return -2;

  FILE *f = fopen(dst_path, "wb");
  if (!f) return -1;
  (void)setvbuf(f, NULL, _IOFBF, 256 * 1024);

  CURL *easy = curl_easy_init();
  if (!easy) {
    fclose(f);
    unlink(dst_path);
    return -1;
  }
  struct curl_slist *hdrs = NULL;
  configure_easy(easy, url, headers, &hdrs);
  /* Desativa gzip em download binário de mídia (já comprimido). */
  curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, NULL);

  dl_ctx_t d = {f, progress_cb, ctx, cancel, 0, 0, 0, known_size};
  curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write_file_cb);
  curl_easy_setopt(easy, CURLOPT_WRITEDATA, &d);
  curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, xfer_cb);
  curl_easy_setopt(easy, CURLOPT_XFERINFODATA, &d);
  curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 12L);
  curl_easy_setopt(easy, CURLOPT_BUFFERSIZE, 256L << 10);
  curl_easy_setopt(easy, CURLOPT_LOW_SPEED_LIMIT, 1024L);
  curl_easy_setopt(easy, CURLOPT_LOW_SPEED_TIME, 15L);
  curl_easy_setopt(easy, CURLOPT_FAILONERROR, 1L);

  CURLcode rc = CURLE_OK;
  long code = 0;

  /* Sempre usa Range (blocos de até 4 MB): googlevideo trava HTTP 200 sem Range após 256 KB. */
  uint64_t pos = 0;
  while (!d.aborted && !is_cancelled(cancel)) {
    if (known_size > 0 && pos >= known_size) break;
    uint64_t end = pos + DL_CHUNK_BYTES - 1;
    if (known_size > 0 && end >= known_size) end = known_size - 1;
    char range[64];
    snprintf(range, sizeof range, "%llu-%llu",
             (unsigned long long)pos, (unsigned long long)end);
    d.base_got = pos;
    d.chunk_got = 0;
    curl_easy_setopt(easy, CURLOPT_RANGE, range);
    rc = curl_easy_perform(easy);
    if (rc == CURLE_SSL_CONNECT_ERROR && pos == 0 && !d.aborted && !is_cancelled(cancel)) {
      d.chunk_got = 0;
      rewind(f);
      curl_easy_setopt(easy, CURLOPT_SSL_EC_CURVES, "X25519:P-256:P-384");
      rc = curl_easy_perform(easy);
    }
    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
    if (code == 416 && pos > 0) {
      /* Passou do fim quando known_size == 0: arquivo completo. */
      rc = CURLE_OK;
      code = 206;
      break;
    }
    if (rc != CURLE_OK || code < 200 || code >= 300) break;
    if (code == 200 && pos == 0) {
      /* Servidor ignorou Range e já mandou o arquivo inteiro. */
      pos = d.chunk_got;
      break;
    }
    if (d.chunk_got == 0) {
      if (known_size == 0 && pos > 0) break;
      rc = CURLE_PARTIAL_FILE;
      break;
    }
    pos += d.chunk_got;
    if (known_size == 0 && d.chunk_got < DL_CHUNK_BYTES) break;
  }
  if (http_status) *http_status = code;

  curl_slist_free_all(hdrs);
  curl_easy_cleanup(easy);
  int close_err = fclose(f);

  if (d.aborted || is_cancelled(cancel)) {
    unlink(dst_path);
    return -2;
  }
  if (rc != CURLE_OK || close_err != 0 || code < 200 || code >= 300) {
    printf("[http] download falhou: %s (HTTP %ld)\n", curl_easy_strerror(rc), code);
    unlink(dst_path);
    return -1;
  }
  return 0;
}
