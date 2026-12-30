/* PlayKaraoke PS5 — camada de compatibilidade para o build nativo FSELF (eboot.bin). */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern int sceSysmoduleLoadModule(uint16_t id);
extern int sceNetInit(void);
extern int sceNetPoolCreate(const char *name, int size, int flags);
extern int sceNetPoolDestroy(int pool);
extern int sceNetResolverCreate(const char *name, int pool, int flags);
extern int sceNetResolverStartNtoa(int resolver, const char *hostname, struct in_addr *address,
                                   int timeout_us, int retries, int flags);
extern int sceNetResolverDestroy(int resolver);
extern int sceNetSocket(const char *name, int family, int type, int protocol);
extern int sceNetSocketClose(int socket);
extern int sceNetSetsockopt(int socket, int level, int option, const void *value, unsigned int size);
extern int sceNetSendto(int socket, const void *data, size_t length, int flags,
                        const void *address, unsigned int address_length);
extern int sceNetRecv(int socket, void *data, size_t length, int flags);

#ifndef PK_HELPER_ELF
#error "PK_HELPER_ELF não definido"
#endif

__asm__(".section .rodata\n"
        ".global pk_helper_elf\npk_helper_elf:\n"
        ".incbin \"" PK_HELPER_ELF "\"\npk_helper_elf_end:\n"
        ".global pk_helper_elf_size\npk_helper_elf_size:\n"
        ".quad pk_helper_elf_end - pk_helper_elf\n"
        ".previous\n");
extern const uint8_t pk_helper_elf[];
extern const uint64_t pk_helper_elf_size;

static void pk_escape_sandbox(void) {
  if (access("/data/playkaraoke/songs", R_OK) == 0) return;

  (void)sceNetInit();

  FILE *f = fopen("/download0/pk_pid", "w");
  if (!f) return;
  fprintf(f, "%ld\n", (long)getpid());
  fclose(f);

  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd >= 0) {
    struct timeval tv = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9021);
    addr.sin_addr.s_addr = htonl(0x7F000001);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) == 0) {
      size_t off = 0;
      while (off < pk_helper_elf_size) {
        ssize_t n = send(fd, pk_helper_elf + off, pk_helper_elf_size - off, 0);
        if (n <= 0) break;
        off += (size_t)n;
      }
      shutdown(fd, SHUT_WR);
      char tmp[64];
      while (recv(fd, tmp, sizeof tmp, 0) > 0) {}
    }
    close(fd);
  }

  for (int i = 0; i < 30; i++) {
    if (access("/data/playkaraoke/songs", R_OK) == 0) break;
    usleep(50000);
  }
  (void)chdir("/");
}

__attribute__((constructor)) static void pk_native_init_modules(void) {
  sceSysmoduleLoadModule(0x0096); /* SCE_SYSMODULE_IME_DIALOG */
  (void)sceNetInit();
  pk_escape_sandbox();
}

int sceKeyboardInit(void) { return -1; }
int sceKeyboardOpen(int user_id, int type, int index, void *param) {
  (void)user_id; (void)type; (void)index; (void)param; return -1;
}
int sceKeyboardReadState(int handle, void *state) {
  (void)handle; (void)state; return -1;
}

int statfs(const char *path, struct statfs *buf) {
  struct stat st;
  if (stat(path, &st) != 0) return -1;
  memset(buf, 0, sizeof *buf);
  buf->f_bsize = 4096;
  buf->f_blocks = 10000000;
  return 0;
}

char *strcasestr(const char *haystack, const char *needle) {
  if (!*needle) return (char *)haystack;
  size_t nlen = strlen(needle);
  for (; *haystack; haystack++) {
    size_t i = 0;
    while (i < nlen && tolower((unsigned char)haystack[i]) == tolower((unsigned char)needle[i])) i++;
    if (i == nlen) return (char *)haystack;
  }
  return NULL;
}

/* Mantém strdup/strndup no alocador mmap do app (app_cpp_runtime.cpp), evitando
 * o heap interno de 16 MiB da libSceLibcInternal e vazamentos ao chamar free(). */
char *strdup(const char *s) {
  size_t n = strlen(s) + 1;
  char *copy = malloc(n);
  if (copy) memcpy(copy, s, n);
  return copy;
}

char *strndup(const char *s, size_t max) {
  size_t n = 0;
  while (n < max && s[n]) n++;
  char *copy = malloc(n + 1);
  if (!copy) return NULL;
  memcpy(copy, s, n);
  copy[n] = '\0';
  return copy;
}

static size_t read_dev_random(const char *path, unsigned char *p, size_t need) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) return 0;
  size_t got = 0;
  while (got < need) {
    ssize_t n = read(fd, p + got, need - got);
    if (n <= 0) break;
    got += (size_t)n;
  }
  close(fd);
  return got;
}

void arc4random_buf(void *buf, size_t nbytes) {
  unsigned char *p = buf;
  size_t got = read_dev_random("/dev/urandom", p, nbytes);
  if (got < nbytes) got += read_dev_random("/dev/random", p + got, nbytes - got);
  if (got < nbytes) {
    static int warned = 0;
    if (!__atomic_exchange_n(&warned, 1, __ATOMIC_RELAXED))
      printf("[compat] aviso: /dev/urandom e /dev/random indisponiveis, usando PRNG fallback\n");
    static uint64_t ctr = 0;
    uint64_t step = __atomic_fetch_add(&ctr, 1, __ATOMIC_RELAXED) + 1;
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t s = ((uint64_t)ts.tv_nsec << 24) ^ (uint64_t)ts.tv_sec ^ (uintptr_t)buf ^ (step * 0x9E3779B97F4A7C15ULL);
    for (size_t i = got; i < nbytes; i++) {
      s = s * 6364136223846793005ULL + 1442695040888963407ULL;
      p[i] = (unsigned char)(s >> 56);
    }
  }
}

int isatty(int fd) { (void)fd; return 0; }

int mkstemp(char *tmpl) {
  size_t len = strlen(tmpl);
  if (len < 6) { errno = EINVAL; return -1; }
  uint32_t s = (uint32_t)time(NULL);
  for (int tries = 0; tries < 64; tries++) {
    for (int i = 0; i < 6; i++) {
      s = s * 1664525u + 1013904223u;
      tmpl[len - 6 + i] = "abcdefghijklmnopqrstuvwxyz0123456789"[(s >> 24) % 36];
    }
    int fd = open(tmpl, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) return fd;
  }
  return -1;
}

/* ---- fcntl em sockets PS5 (--wrap=fcntl) ---- */

extern int __real_fcntl(int fd, int cmd, ...);

int __wrap_fcntl(int fd, int cmd, ...) {
  va_list ap;
  va_start(ap, cmd);
  intptr_t arg = va_arg(ap, intptr_t);
  va_end(ap);
  int r = __real_fcntl(fd, cmd, arg);
  if (r >= 0 || errno != EINVAL) return r;
  if (cmd == F_GETFD || cmd == F_SETFD) return 0;
  if (cmd == F_SETFL) {
    int on = ((int)arg & O_NONBLOCK) != 0;
    return setsockopt(fd, SOL_SOCKET, 0x1200, &on, sizeof on);
  }
  if (cmd == F_GETFL) {
    int on = 0;
    socklen_t len = sizeof on;
    if (getsockopt(fd, SOL_SOCKET, 0x1200, &on, &len) < 0) return -1;
    return O_RDWR | (on ? O_NONBLOCK : 0);
  }
  return r;
}

/* ---- DNS real no PS5 (UDP A-record p/ CNAMEs como www.youtube.com + fallback sceNetResolver) ---- */

#define PK_DNS_MAX 4
#define PK_DNS_CACHE 16
#define PK_DNS_TTL 300

typedef struct pk_dns_entry {
  char name[128];
  uint32_t addrs[PK_DNS_MAX];
  int count;
  time_t stored;
} pk_dns_entry_t;

static pthread_mutex_t g_dns_lock = PTHREAD_MUTEX_INITIALIZER;
static pk_dns_entry_t g_dns_cache[PK_DNS_CACHE];
static int g_dns_next = 0;

static int dns_build_a(uint8_t *buf, size_t cap, uint16_t id, const char *name) {
  if (!buf || !name || cap < 24) return -1;
  memset(buf, 0, 12);
  buf[0] = (uint8_t)(id >> 8);
  buf[1] = (uint8_t)(id & 0xFF);
  buf[2] = 0x01; /* RD */
  buf[5] = 1;    /* QDCOUNT=1 */
  size_t o = 12;
  const char *p = name;
  while (*p) {
    const char *dot = strchr(p, '.');
    size_t n = dot ? (size_t)(dot - p) : strlen(p);
    if (n == 0 || n > 63 || o + 1 + n + 5 > cap) return -1;
    buf[o++] = (uint8_t)n;
    memcpy(buf + o, p, n);
    o += n;
    if (!dot) break;
    p = dot + 1;
  }
  buf[o++] = 0;
  buf[o++] = 0; buf[o++] = 1; /* TYPE A */
  buf[o++] = 0; buf[o++] = 1; /* CLASS IN */
  return (int)o;
}

static size_t dns_skip_name(const uint8_t *pkt, size_t len, size_t at) {
  for (int i = 0; i < 64 && at < len; i++) {
    uint8_t b = pkt[at];
    if (b == 0) return at + 1;
    if ((b & 0xC0) == 0xC0) return at + 2 <= len ? at + 2 : 0;
    at += 1u + b;
  }
  return 0;
}

static int dns_parse_a(const uint8_t *pkt, size_t len, uint16_t id, uint32_t *out, int max) {
  if (len < 12) return -1;
  if (((uint16_t)pkt[0] << 8 | pkt[1]) != id) return -1;
  if ((pkt[2] & 0x80) == 0 || (pkt[3] & 0x0F) != 0) return -1;
  unsigned qd = ((unsigned)pkt[4] << 8) | pkt[5];
  unsigned an = ((unsigned)pkt[6] << 8) | pkt[7];
  size_t at = 12;
  for (unsigned i = 0; i < qd; i++) {
    at = dns_skip_name(pkt, len, at);
    if (!at || at + 4 > len) return -1;
    at += 4;
  }
  int found = 0;
  for (unsigned i = 0; i < an && found < max; i++) {
    at = dns_skip_name(pkt, len, at);
    if (!at || at + 10 > len) break;
    unsigned type = ((unsigned)pkt[at] << 8) | pkt[at + 1];
    unsigned cls = ((unsigned)pkt[at + 2] << 8) | pkt[at + 3];
    unsigned rdlen = ((unsigned)pkt[at + 8] << 8) | pkt[at + 9];
    at += 10;
    if (at + rdlen > len) break;
    if (type == 1 && cls == 1 && rdlen == 4) {
      uint32_t ip;
      memcpy(&ip, pkt + at, 4);
      if (ip != 0) out[found++] = ip;
    }
    at += rdlen;
  }
  return found;
}

static int dns_query_udp(const char *server_ip, const char *name, uint32_t *out, int max) {
  static uint16_t seq = 0x4242;
  uint8_t q[512], r[512];
  uint16_t id = (__atomic_fetch_add(&seq, 1, __ATOMIC_RELAXED) + 1) ^ (uint16_t)time(NULL);
  int qlen = dns_build_a(q, sizeof q, id, name);
  if (qlen < 0) return 0;

  int fd = sceNetSocket("pk_dns", AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return 0;
  int rcv_to = 1500000; /* 1.5 s em microssegundos (SCE_NET_SO_RCVTIMEO/SNDTIMEO) */
  (void)sceNetSetsockopt(fd, 0xffff, 0x1106, &rcv_to, sizeof rcv_to);
  (void)sceNetSetsockopt(fd, 0xffff, 0x1105, &rcv_to, sizeof rcv_to);

  struct sockaddr_in dst = {0};
  dst.sin_len = sizeof dst;
  dst.sin_family = AF_INET;
  dst.sin_port = htons(53);
  inet_pton(AF_INET, server_ip, &dst.sin_addr);

  int found = 0;
  if (sceNetSendto(fd, q, (size_t)qlen, 0, &dst, sizeof dst) == qlen) {
    int n = sceNetRecv(fd, r, sizeof r, 0);
    if (n > 12) found = dns_parse_a(r, (size_t)n, id, out, max);
  }
  sceNetSocketClose(fd);
  return found > 0 ? found : 0;
}

static int dns_lookup_system(const char *name, struct in_addr *addr) {
  int pool = sceNetPoolCreate("pk_dns_sys", 16 * 1024, 0);
  if (pool < 0) return EAI_MEMORY;
  int res = EAI_FAIL;
  int r = sceNetResolverCreate("pk_dns_sys", pool, 0);
  if (r >= 0) {
    res = sceNetResolverStartNtoa(r, name, addr, 2000000, 1, 0) < 0 ? EAI_NONAME : 0;
    sceNetResolverDestroy(r);
  }
  sceNetPoolDestroy(pool);
  return res;
}

static int dns_resolve_ipv4(const char *name, uint32_t *out, int *count) {
  struct in_addr num;
  if (inet_pton(AF_INET, name, &num) == 1) {
    out[0] = num.s_addr;
    *count = 1;
    return 0;
  }

  time_t now = time(NULL);
  pthread_mutex_lock(&g_dns_lock);
  for (int i = 0; i < PK_DNS_CACHE; i++) {
    if (g_dns_cache[i].count > 0 && now - g_dns_cache[i].stored < PK_DNS_TTL &&
        strcasecmp(g_dns_cache[i].name, name) == 0) {
      *count = g_dns_cache[i].count;
      memcpy(out, g_dns_cache[i].addrs, (size_t)*count * sizeof out[0]);
      pthread_mutex_unlock(&g_dns_lock);
      return 0;
    }
  }
  pthread_mutex_unlock(&g_dns_lock);

  static const char *const servers[] = {"1.1.1.1", "8.8.8.8", "9.9.9.9"};
  int found = 0;
  for (size_t i = 0; i < 3 && found == 0; i++)
    found = dns_query_udp(servers[i], name, out, PK_DNS_MAX);

  if (found == 0) {
    struct in_addr sys_addr;
    if (dns_lookup_system(name, &sys_addr) != 0) return EAI_NONAME;
    out[0] = sys_addr.s_addr;
    found = 1;
  }

  pthread_mutex_lock(&g_dns_lock);
  pk_dns_entry_t *e = &g_dns_cache[g_dns_next++ % PK_DNS_CACHE];
  snprintf(e->name, sizeof e->name, "%s", name);
  memcpy(e->addrs, out, (size_t)found * sizeof out[0]);
  e->count = found;
  e->stored = now;
  pthread_mutex_unlock(&g_dns_lock);

  *count = found;
  return 0;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **res) {
  if (!res) return EAI_FAIL;
  *res = NULL;
  int family = hints ? hints->ai_family : AF_UNSPEC;
  if (family != AF_UNSPEC && family != AF_INET) return EAI_FAMILY;

  uint32_t addrs[PK_DNS_MAX];
  int count = 1;
  addrs[0] = htonl(INADDR_LOOPBACK);
  if (node) {
    if (hints && (hints->ai_flags & AI_NUMERICHOST)) {
      struct in_addr num;
      if (inet_pton(AF_INET, node, &num) != 1) return EAI_NONAME;
      addrs[0] = num.s_addr;
    } else {
      int err = dns_resolve_ipv4(node, addrs, &count);
      if (err != 0) return err;
    }
  } else if (hints && (hints->ai_flags & AI_PASSIVE)) {
    addrs[0] = htonl(INADDR_ANY);
  }

  struct addrinfo *head = NULL, **tail = &head;
  for (int i = 0; i < count; i++) {
    struct addrinfo *ai = calloc(1, sizeof *ai + sizeof(struct sockaddr_in));
    if (!ai) { freeaddrinfo(head); return EAI_MEMORY; }
    struct sockaddr_in *in = (struct sockaddr_in *)(ai + 1);
    in->sin_len = sizeof *in;
    in->sin_family = AF_INET;
    in->sin_port = htons((uint16_t)(service ? atoi(service) : 0));
    in->sin_addr.s_addr = addrs[i];
    ai->ai_family = AF_INET;
    ai->ai_socktype = (hints && hints->ai_socktype) ? hints->ai_socktype : SOCK_STREAM;
    ai->ai_protocol = hints ? hints->ai_protocol : 0;
    ai->ai_addrlen = sizeof *in;
    ai->ai_addr = (struct sockaddr *)in;
    *tail = ai;
    tail = &ai->ai_next;
  }
  *res = head;
  return 0;
}

void freeaddrinfo(struct addrinfo *ai) {
  while (ai) {
    struct addrinfo *next = ai->ai_next;
    free(ai);
    ai = next;
  }
}

int getnameinfo(const struct sockaddr *sa, socklen_t sl, char *host, size_t hl,
                char *serv, size_t svl, int flags) {
  (void)flags;
  if (!sa || sa->sa_family != AF_INET || sl < sizeof(struct sockaddr_in)) return EAI_FAMILY;
  const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
  if (host && hl && !inet_ntop(AF_INET, &in->sin_addr, host, (socklen_t)hl)) return EAI_FAIL;
  if (serv && svl) snprintf(serv, svl, "%u", (unsigned)ntohs(in->sin_port));
  return 0;
}

const char *gai_strerror(int e) {
  switch (e) {
    case 0: return "no error";
    case EAI_NONAME: return "name not found";
    case EAI_FAMILY: return "address family not supported";
    case EAI_MEMORY: return "out of memory";
    default: return "name lookup failed";
  }
}

struct hostent *gethostbyname(const char *name) { (void)name; return NULL; }

int fnmatch(const char *pattern, const char *text, int flags) {
  for (; *pattern; pattern++, text++) {
    if (*pattern == '*') {
      while (*pattern == '*') pattern++;
      if (!*pattern) return 0;
      for (; *text; text++)
        if (fnmatch(pattern, text, flags) == 0) return 0;
      return FNM_NOMATCH;
    }
    if (!*text || (*pattern != '?' && *pattern != *text)) return FNM_NOMATCH;
  }
  return *text ? FNM_NOMATCH : 0;
}

struct passwd;
int getpwuid_r(unsigned uid, struct passwd *pwd, char *buf, size_t sz, struct passwd **res) {
  (void)uid; (void)pwd; (void)buf; (void)sz;
  if (res) *res = NULL;
  return ENOENT;
}
void closelog(void) {}
unsigned if_nametoindex(const char *name) { (void)name; return 0; }
ssize_t recvmmsg(int s, struct mmsghdr * __restrict m, size_t v, int f,
                 const struct timespec * __restrict t) {
  (void)s; (void)m; (void)v; (void)f; (void)t; errno = ENOSYS; return -1;
}
ssize_t sendmmsg(int s, struct mmsghdr * __restrict m, size_t v, int f) {
  (void)s; (void)m; (void)v; (void)f; errno = ENOSYS; return -1;
}
unsigned long long ZSTD_trace_compress_begin(const void *c) { (void)c; return 0; }
void ZSTD_trace_compress_end(unsigned long long id, const void *c) { (void)id; (void)c; }
unsigned long long ZSTD_trace_decompress_begin(const void *c) { (void)c; return 0; }
void ZSTD_trace_decompress_end(unsigned long long id, const void *c) { (void)id; (void)c; }

void __assert(const char *func, const char *file, int line, const char *expr) {
  (void)func; (void)file; (void)line; (void)expr;
  abort();
}

struct tm *localtime_r(const time_t *t, struct tm *res) {
  struct tm *p = localtime(t);
  if (!p) return NULL;
  *res = *p;
  return res;
}

struct tm *gmtime_r(const time_t *t, struct tm *res) {
  struct tm *p = gmtime(t);
  if (!p) return NULL;
  *res = *p;
  return res;
}

int pipe2(int fds[2], int flags) {
  if (pipe(fds) != 0) return -1;
  if (flags & O_CLOEXEC) {
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
  }
  if (flags & O_NONBLOCK) {
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    fcntl(fds[1], F_SETFL, O_NONBLOCK);
  }
  return 0;
}

void *tsearch(const void *key, void **rootp, int (*compar)(const void *, const void *)) {
  (void)key; (void)rootp; (void)compar; return NULL;
}
void *tfind(const void *key, void *const *rootp, int (*compar)(const void *, const void *)) {
  (void)key; (void)rootp; (void)compar; return NULL;
}
void *tdelete(const void *key, void **rootp, int (*compar)(const void *, const void *)) {
  (void)key; (void)rootp; (void)compar; return NULL;
}

char *nl_langinfo(int item) { (void)item; return "UTF-8"; }
int ___mb_cur_max(void) { return 4; }
int dladdr(const void *addr, void *info) { (void)addr; (void)info; return 0; }
int _setjmp(jmp_buf env) { return setjmp(env); }
void _longjmp(jmp_buf env, int val) { longjmp(env, val); }
