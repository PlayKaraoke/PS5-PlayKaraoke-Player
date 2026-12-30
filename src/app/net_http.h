/* PlayKaraoke PS5 — cliente HTTP/HTTPS sobre libcurl + OpenSSL + CA bundle Mozilla. */

#pragma once

#include <stddef.h>
#include <stdint.h>

int net_http_global_init(void);
void net_http_global_cleanup(void);

/* Faz requisição GET ou POST em memória. `headers` termina em NULL.
 * Em sucesso devolve 0 e preenche `*resp_out` (alocado com malloc; chamador dá free). */
int net_http_request(const char *method, const char *url, const char *const *headers,
                     const char *body, size_t body_len,
                     char **resp_out, size_t *resp_len, long *http_status,
                     size_t max_bytes, int timeout_sec);

/* Baixa URL diretamente para arquivo em disco com progresso e cancelamento.
 * Devolve 0 em HTTP 2xx, -2 se cancelado, -1 em erro de rede/HTTP/disco. */
int net_http_download_file(const char *url, const char *const *headers, const char *dst_path,
                           int (*progress_cb)(void *ctx, uint64_t got, uint64_t total),
                           void *ctx, volatile int *cancel, long *http_status);
