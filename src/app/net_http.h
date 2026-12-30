/* PlayKaraoke PS5 — cliente HTTP/HTTPS sobre libcurl + OpenSSL + CA bundle Mozilla. */

#pragma once

#include <stddef.h>
#include <stdint.h>

int net_http_global_init(void);
void net_http_global_cleanup(void);

/* Faz requisição GET ou POST em memória. `headers` termina em NULL.
 * Em sucesso devolve 0 e preenche `*resp_out` (alocado com malloc; chamador dá free).
 * Se `cancel` for não-NULL e virar != 0 (acessado atomicamente), aborta e devolve -2. */
int net_http_request(const char *method, const char *url, const char *const *headers,
                     const char *body, size_t body_len,
                     char **resp_out, size_t *resp_len, long *http_status,
                     size_t max_bytes, int timeout_sec, int *cancel);

/* Baixa URL diretamente para arquivo em disco com progresso e cancelamento.
 * Se `known_size > 0`, baixa em blocos HTTP Range de 4 MB (evita throttle do YouTube).
 * Devolve 0 em HTTP 2xx, -2 se cancelado, -1 em erro de rede/HTTP/disco. */
int net_http_download_file(const char *url, const char *const *headers, const char *dst_path,
                           uint64_t known_size,
                           int (*progress_cb)(void *ctx, uint64_t got, uint64_t total),
                           void *ctx, int *cancel, long *http_status);
