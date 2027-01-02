#include "tr_host_term.h"
#include "tr_json.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TERM_MAX          8
#define TERM_RING         (256u * 1024u)
#define TERM_CHUNK        (16u * 1024u)
#define TERM_IDLE_MS      (24ull * 3600ull * 1000ull)
#define TERM_PING_MS      20000ull
#define TERM_DEAD_MS      70000ull
#define WS_MAX_MESSAGE    (1024u * 1024u)

enum { WS_CONT = 0x0, WS_TEXT = 0x1, WS_BINARY = 0x2, WS_CLOSE = 0x8, WS_PING = 0x9, WS_PONG = 0xA };

typedef struct {
    bool used;
    char id[17];
    pid_t pid;
    int master;
    int wake_fd;            /* the attached screen's wake pipe, or -1 */
    uint64_t attach;        /* which attach owns it; never reused */
    bool kill_requested;
    bool exited;
    int exit_code;
    uint64_t total;         /* bytes the shell has ever written */
    uint64_t detached_ms;
    uint8_t *ring;          /* the last TERM_RING of those bytes */
    struct tr_terminals *owner;
} term_t;

struct tr_terminals {
    pthread_mutex_t mu;
    pthread_cond_t changed; /* a reader finished or a slot was freed */
    int readers;
    bool stopping;
    uint64_t next_attach;
    term_t s[TERM_MAX];
};

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void sleep_ms(unsigned ms) {
    struct timespec ts = { .tv_sec = ms / 1000u, .tv_nsec = (long)(ms % 1000u) * 1000000L };
    nanosleep(&ts, NULL);
}

/* ------------------------------------------------------------------ shells */

static void ring_append(term_t *s, const uint8_t *data, size_t len) {
    if (len > TERM_RING) {
        s->total += len - TERM_RING;
        data += len - TERM_RING;
        len = TERM_RING;
    }
    size_t pos = (size_t)(s->total % TERM_RING);
    size_t first = TERM_RING - pos < len ? TERM_RING - pos : len;
    memcpy(s->ring + pos, data, first);
    memcpy(s->ring, data + first, len - first);
    s->total += len;
}

static size_t ring_read(const term_t *s, uint64_t *from, uint8_t *out, size_t cap) {
    uint64_t oldest = s->total > TERM_RING ? s->total - TERM_RING : 0;
    if (*from < oldest) *from = oldest;
    size_t len = (size_t)(s->total - *from);
    if (len > cap) len = cap;
    size_t pos = (size_t)(*from % TERM_RING);
    size_t first = TERM_RING - pos < len ? TERM_RING - pos : len;
    memcpy(out, s->ring + pos, first);
    memcpy(out + first, s->ring, len - first);
    *from += len;
    return len;
}

static void wake(const term_t *s) {
    if (s->wake_fd >= 0) {
        char byte = 1;
        ssize_t ignored = write(s->wake_fd, &byte, 1);
        (void)ignored;
    }
}

/* Frees an ended shell's slot once no screen is reading it. Called with t->mu held. */
static void release_if_done(tr_terminals_t *t, term_t *s) {
    if (!s->used || !s->exited || s->wake_fd >= 0) return;
    fprintf(stderr, "[terminal] session %s ended (exit %d)\n", s->id, s->exit_code);
    free(s->ring);
    memset(s, 0, sizeof(*s));
    pthread_cond_broadcast(&t->changed);
}

static void *term_reader(void *arg) {
    term_t *s = (term_t *)arg;
    tr_terminals_t *t = s->owner;
    uint8_t buf[8192];
    uint64_t hangup_ms = 0;
    int status = 0;
    bool reaped = false;

    for (;;) {
        struct pollfd p = { .fd = s->master, .events = POLLIN };
        if (poll(&p, 1, 200) > 0) {
            ssize_t n = read(s->master, buf, sizeof(buf));
            if (n > 0) {
                pthread_mutex_lock(&t->mu);
                ring_append(s, buf, (size_t)n);
                wake(s);
                pthread_mutex_unlock(&t->mu);
            } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
                break; /* the terminal closed */
            }
        }
        /* A background job can keep the terminal open after the shell has gone. */
        if (waitpid(s->pid, &status, WNOHANG) == s->pid) {
            reaped = true;
            ssize_t n;
            for (int i = 0; i < 32 && (n = read(s->master, buf, sizeof(buf))) > 0; ++i) {
                pthread_mutex_lock(&t->mu);
                ring_append(s, buf, (size_t)n);
                pthread_mutex_unlock(&t->mu);
            }
            break;
        }
        pthread_mutex_lock(&t->mu);
        bool end = t->stopping || s->kill_requested ||
                   (s->wake_fd < 0 && now_ms() - s->detached_ms > TERM_IDLE_MS);
        pthread_mutex_unlock(&t->mu);
        if (end) {
            if (!hangup_ms) {
                hangup_ms = now_ms();
                kill(-s->pid, SIGHUP);
            } else if (now_ms() - hangup_ms > 1000) {
                kill(-s->pid, SIGKILL);
            }
        }
    }

    for (int i = 0; !reaped; ++i) {
        pid_t done = waitpid(s->pid, &status, WNOHANG);
        if (done == s->pid || (done < 0 && errno != EINTR)) break;
        if (i == 20) kill(-s->pid, SIGHUP);
        if (i == 60) kill(-s->pid, SIGKILL);
        sleep_ms(50);
    }

    pthread_mutex_lock(&t->mu);
    close(s->master);
    s->master = -1;
    s->exited = true;
    s->exit_code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
    /* An attached screen reads the last lines first, then frees the slot. */
    wake(s);
    release_if_done(t, s);
    t->readers--;
    pthread_cond_broadcast(&t->changed);
    pthread_mutex_unlock(&t->mu);
    return NULL;
}

static void close_other_fds(int highest) {
#ifdef SYS_close_range
    if (syscall(SYS_close_range, 3u, ~0u, 0u) == 0) return;
#endif
    for (int fd = 3; fd < highest; ++fd) close(fd);
}

extern char **environ;

/* Starts the user's login shell on a new terminal. Called with t->mu held. */
static bool spawn_shell(term_t *s, unsigned cols, unsigned rows) {
    struct passwd pwd, *pw = NULL;
    char pwbuf[4096];
    if (getpwuid_r(getuid(), &pwd, pwbuf, sizeof(pwbuf), &pw) != 0) pw = NULL;

    const char *shell = pw && pw->pw_shell && pw->pw_shell[0] ? pw->pw_shell : getenv("SHELL");
    if (!shell || access(shell, X_OK) != 0 || strstr(shell, "nologin") || strstr(shell, "/false")) {
        shell = "/bin/sh";
    }
    const char *home = getenv("HOME");
    if ((!home || !home[0]) && pw) home = pw->pw_dir;
    if (!home || !home[0]) home = "/";

    const char *base = strrchr(shell, '/');
    char argv0[128];
    snprintf(argv0, sizeof(argv0), "-%s", base ? base + 1 : shell); /* "-" makes it a login shell */
    char *argv[] = { argv0, NULL };

    size_t count = 0;
    while (environ && environ[count]) ++count;
    char **envp = calloc(count + 5, sizeof(*envp));
    if (!envp) return false;
    size_t n = 0;
    bool have_lang = false;
    for (size_t i = 0; i < count; ++i) {
        if (strncmp(environ[i], "TERM=", 5) == 0 || strncmp(environ[i], "COLORTERM=", 10) == 0) continue;
        if (strncmp(environ[i], "LANG=", 5) == 0) have_lang = true;
        envp[n++] = environ[i];
    }
    static char term_env[] = "TERM=xterm-256color";
    static char color_env[] = "COLORTERM=truecolor";
    static char mark_env[] = "MESHLYN_TERMINAL=1";
    static char lang_env[] = "LANG=C.UTF-8";
    envp[n++] = term_env;
    envp[n++] = color_env;
    envp[n++] = mark_env;
    if (!have_lang) envp[n++] = lang_env;

    long open_max = sysconf(_SC_OPEN_MAX);
    int highest = open_max > 0 && open_max < 65536 ? (int)open_max : 65536;

    struct winsize ws = { .ws_col = (unsigned short)cols, .ws_row = (unsigned short)rows };
    int master = -1;
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid == 0) {
        /* The host has other threads: only async-signal-safe calls from here. */
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        for (int sig = 1; sig < 32; ++sig) signal(sig, SIG_DFL);
        close_other_fds(highest); /* the shell must not inherit the server's sockets */
        if (chdir(home) != 0 && chdir("/") != 0) _exit(126);
        execve(shell, argv, envp);
        _exit(127);
    }
    free(envp);
    if (pid < 0) return false;
    fcntl(master, F_SETFD, FD_CLOEXEC);
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    s->master = master;
    s->pid = pid;
    return true;
}

static term_t *find_session(tr_terminals_t *t, const char *id) {
    for (int i = 0; i < TERM_MAX; ++i) {
        if (t->s[i].used && !t->s[i].exited && strcmp(t->s[i].id, id) == 0) return &t->s[i];
    }
    return NULL;
}

/* Returns the new session, or NULL with *full telling why. Called with t->mu held. */
static term_t *new_session(tr_terminals_t *t, unsigned cols, unsigned rows, bool *full) {
    term_t *s = NULL;
    for (int i = 0; i < TERM_MAX && !s; ++i) {
        if (!t->s[i].used) s = &t->s[i];
    }
    *full = !s;
    if (!s) return NULL;

    uint8_t random[8];
    if (getrandom(random, sizeof(random), 0) != (ssize_t)sizeof(random)) return NULL;
    memset(s, 0, sizeof(*s));
    for (size_t i = 0; i < sizeof(random); ++i) snprintf(s->id + i * 2, 3, "%02x", random[i]);
    s->owner = t;
    s->wake_fd = -1;
    s->detached_ms = now_ms();
    s->ring = malloc(TERM_RING);
    if (!s->ring || !spawn_shell(s, cols, rows)) {
        free(s->ring);
        memset(s, 0, sizeof(*s));
        return NULL;
    }
    s->used = true;

    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&thread, &attr, term_reader, s);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        kill(-s->pid, SIGKILL);
        waitpid(s->pid, NULL, 0);
        close(s->master);
        free(s->ring);
        memset(s, 0, sizeof(*s));
        return NULL;
    }
    t->readers++;
    return s;
}

/* --------------------------------------------------------------- WebSocket */

static uint32_t rotl(uint32_t v, int bits) { return (v << bits) | (v >> (32 - bits)); }

/* SHA-1 as RFC 6455 requires it for the handshake; nothing secret depends on it. */
static void sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    uint32_t h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    size_t total = ((len + 8) / 64 + 1) * 64;
    for (size_t offset = 0; offset < total; offset += 64) {
        uint32_t w[80];
        uint8_t block[64] = {0};
        if (offset < len) memcpy(block, data + offset, len - offset < 64 ? len - offset : 64);
        if (len >= offset && len < offset + 64) block[len - offset] = 0x80;
        if (offset + 64 == total) {
            uint64_t bits = (uint64_t)len * 8;
            for (int i = 0; i < 8; ++i) block[63 - i] = (uint8_t)(bits >> (8 * i));
        }
        for (int i = 0; i < 16; ++i) {
            w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
                   ((uint32_t)block[i * 4 + 2] << 8) | block[i * 4 + 3];
        }
        for (int i = 16; i < 80; ++i) w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            uint32_t next = rotl(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rotl(b, 30); b = a; a = next;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    for (int i = 0; i < 20; ++i) out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
}

static void base64_20(const uint8_t in[20], char out[29]) {
    static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < 20; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < 20) v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < 20) v |= in[i + 2];
        out[o++] = set[(v >> 18) & 63];
        out[o++] = set[(v >> 12) & 63];
        out[o++] = i + 1 < 20 ? set[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < 20 ? set[v & 63] : '=';
    }
    out[o] = '\0';
}

static bool header_has(const tailhttp_req_t *req, const char *name, const char *token) {
    const char *v = tailhttp_header(req, name);
    size_t len = strlen(token);
    for (; v && *v; ++v) {
        if (strncasecmp(v, token, len) == 0) return true;
    }
    return false;
}

static bool is_websocket_request(const tailhttp_req_t *req) {
    const char *key = tailhttp_header(req, "Sec-WebSocket-Key");
    const char *version = tailhttp_header(req, "Sec-WebSocket-Version");
    return header_has(req, "Upgrade", "websocket") && header_has(req, "Connection", "upgrade") &&
           version && strcmp(version, "13") == 0 && key && strlen(key) == 24;
}

/* Answers the upgrade and returns the socket, or -1. */
static int websocket_accept(tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    char joined[64];
    snprintf(joined, sizeof(joined), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
             tailhttp_header(req, "Sec-WebSocket-Key"));
    uint8_t digest[20];
    char accept[29];
    sha1((const uint8_t *)joined, strlen(joined), digest);
    base64_20(digest, accept);
    char headers[160];
    snprintf(headers, sizeof(headers),
             "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n", accept);
    if (tailhttp_send_bytes(conn, 101, NULL, NULL, 0, headers) != 0) return -1;
    return tailhttp_take_over(conn);
}

static bool send_all_fd(int fd, const void *data, size_t len) {
    const uint8_t *p = data;
    while (len) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        len -= (size_t)n;
    }
    return true;
}

static bool ws_send(int fd, unsigned opcode, const void *data, size_t len) {
    uint8_t head[10];
    size_t n = 2;
    head[0] = (uint8_t)(0x80 | opcode);
    if (len < 126) {
        head[1] = (uint8_t)len;
    } else if (len <= 0xFFFF) {
        head[1] = 126;
        head[2] = (uint8_t)(len >> 8);
        head[3] = (uint8_t)len;
        n = 4;
    } else {
        head[1] = 127;
        for (int i = 0; i < 8; ++i) head[2 + i] = (uint8_t)((uint64_t)len >> (56 - 8 * i));
        n = 10;
    }
    return send_all_fd(fd, head, n) && (!len || send_all_fd(fd, data, len));
}

static bool ws_send_text(int fd, const char *text) {
    return ws_send(fd, WS_TEXT, text, strlen(text));
}

typedef struct {
    uint8_t *data;
    size_t len, cap;
} buffer_t;

static bool buffer_add(buffer_t *b, const uint8_t *data, size_t len) {
    if (b->len + len > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->len + len) cap *= 2;
        uint8_t *grown = realloc(b->data, cap);
        if (!grown) return false;
        b->data = grown;
        b->cap = cap;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    return true;
}

static void buffer_drop(buffer_t *b, size_t len) {
    memmove(b->data, b->data + len, b->len - len);
    b->len -= len;
}

typedef struct {
    int fd;
    int pty;
    buffer_t rx;        /* bytes from the socket not yet parsed */
    buffer_t message;   /* a message arriving in fragments */
    unsigned message_op;
    bool close_sent; /* the screen closed first and has had its answer */
    buffer_t input;     /* typed bytes the shell has not taken yet */
} link_t;

static void on_message(link_t *l, unsigned op, const uint8_t *data, size_t len) {
    if (op == WS_BINARY) {
        buffer_add(&l->input, data, len);
        return;
    }
    tr_jv_t *json = tr_json_parse((const char *)data, len);
    if (strcmp(tr_jv_str(tr_jv_get(json, "type"), ""), "resize") == 0 && l->pty >= 0) {
        int64_t cols = tr_jv_i64(tr_jv_get(json, "cols"), 0);
        int64_t rows = tr_jv_i64(tr_jv_get(json, "rows"), 0);
        if (cols >= 2 && cols <= 1000 && rows >= 2 && rows <= 500) {
            struct winsize ws = { .ws_col = (unsigned short)cols, .ws_row = (unsigned short)rows };
            ioctl(l->pty, TIOCSWINSZ, &ws);
        }
    }
    tr_json_free(json);
}

/* Parses every complete frame received so far. False ends the connection. */
static bool read_frames(link_t *l) {
    for (;;) {
        const uint8_t *p = l->rx.data;
        if (l->rx.len < 2) return true;
        unsigned op = p[0] & 0x0F;
        bool fin = (p[0] & 0x80) != 0;
        if (!(p[1] & 0x80)) return false; /* clients must mask */
        uint64_t len = p[1] & 0x7F;
        size_t head = 2;
        if (len == 126) {
            if (l->rx.len < 4) return true;
            len = ((uint64_t)p[2] << 8) | p[3];
            head = 4;
        } else if (len == 127) {
            if (l->rx.len < 10) return true;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | p[2 + i];
            head = 10;
        }
        if (len > WS_MAX_MESSAGE) return false;
        if (l->rx.len < head + 4 + len) return true;
        const uint8_t *mask = l->rx.data + head;
        uint8_t *payload = l->rx.data + head + 4;
        for (size_t i = 0; i < len; ++i) payload[i] ^= mask[i & 3];

        if (op == WS_CLOSE) {
            ws_send(l->fd, WS_CLOSE, NULL, 0);
            l->close_sent = true;
            return false;
        } else if (op == WS_PING) {
            if (len > 125 || !ws_send(l->fd, WS_PONG, payload, (size_t)len)) return false;
        } else if (op == WS_TEXT || op == WS_BINARY) {
            l->message.len = 0;
            l->message_op = op;
            if (fin) on_message(l, op, payload, (size_t)len);
            else if (!buffer_add(&l->message, payload, (size_t)len)) return false;
        } else if (op == WS_CONT) {
            if (!l->message_op || l->message.len + len > WS_MAX_MESSAGE ||
                !buffer_add(&l->message, payload, (size_t)len)) {
                return false;
            }
            if (fin) {
                on_message(l, l->message_op, l->message.data, l->message.len);
                l->message.len = 0;
            }
        }
        buffer_drop(&l->rx, head + 4 + (size_t)len);
    }
}

/* ------------------------------------------------------------------ routes */

tr_terminals_t *tr_terminals_create(void) {
    tr_terminals_t *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    pthread_mutex_init(&t->mu, NULL);
    pthread_cond_init(&t->changed, NULL);
    return t;
}

void tr_terminals_shutdown(tr_terminals_t *t) {
    if (!t) return;
    pthread_mutex_lock(&t->mu);
    t->stopping = true;
    while (t->readers > 0) pthread_cond_wait(&t->changed, &t->mu);
    pthread_mutex_unlock(&t->mu);
}

void tr_terminals_destroy(tr_terminals_t *t) {
    if (!t) return;
    tr_terminals_shutdown(t);
    for (int i = 0; i < TERM_MAX; ++i) free(t->s[i].ring);
    pthread_cond_destroy(&t->changed);
    pthread_mutex_destroy(&t->mu);
    free(t);
}

static unsigned query_size(const tailhttp_req_t *req, const char *key, unsigned fallback,
                           unsigned highest) {
    char value[16] = {0};
    if (!tailhttp_query_param(req, key, value, sizeof(value))) return fallback;
    long n = strtol(value, NULL, 10);
    return n >= 2 && n <= (long)highest ? (unsigned)n : fallback;
}

void tr_terminals_attach(tr_terminals_t *t, tailhttp_conn_t *conn,
                         const tailhttp_req_t *req, const char *who,
                         tr_terminals_allowed_cb allowed, void *ctx) {
    if (!t) {
        tailhttp_send_error(conn, 404, "Terminal unavailable.", NULL, false);
        return;
    }
    if (!is_websocket_request(req)) {
        tailhttp_send_error(conn, 400, "This address is for the terminal screen.", NULL, false);
        return;
    }

    char id[32] = {0};
    tailhttp_query_param(req, "id", id, sizeof(id));
    unsigned cols = query_size(req, "cols", 80, 1000);
    unsigned rows = query_size(req, "rows", 24, 500);

    bool full = false, created = false;
    pthread_mutex_lock(&t->mu);
    if (t->stopping) {
        pthread_mutex_unlock(&t->mu);
        tailhttp_send_error(conn, 503, "Meshlyn is stopping.", NULL, false);
        return;
    }
    term_t *s = id[0] ? find_session(t, id) : NULL;
    if (!id[0]) {
        s = new_session(t, cols, rows, &full);
        created = s != NULL;
    }
    char session[17] = {0};
    if (s) snprintf(session, sizeof(session), "%s", s->id);
    pthread_mutex_unlock(&t->mu);
    if (!id[0] && !s) {
        tailhttp_send_error(conn, full ? 429 : 500,
                            full ? "All terminals are in use. Close one first."
                                 : "Could not start a shell.", NULL, false);
        return;
    }

    link_t l = { .fd = websocket_accept(conn, req), .pty = -1 };
    if (l.fd < 0) {
        pthread_mutex_lock(&t->mu);
        if (created && s->used && strcmp(s->id, session) == 0) s->kill_requested = true;
        pthread_mutex_unlock(&t->mu);
        return;
    }
    if (!s) {
        ws_send_text(l.fd, "{\"type\":\"gone\"}");
        ws_send(l.fd, WS_CLOSE, NULL, 0);
        return;
    }

    int wake_pipe[2];
    if (pipe2(wake_pipe, O_NONBLOCK | O_CLOEXEC) != 0) return;

    pthread_mutex_lock(&t->mu);
    /* The slot can have ended and been reused since it was looked up. */
    if (!s->used || strcmp(s->id, session) != 0) {
        pthread_mutex_unlock(&t->mu);
        close(wake_pipe[0]);
        close(wake_pipe[1]);
        ws_send_text(l.fd, "{\"type\":\"gone\"}");
        return;
    }
    wake(s); /* a screen already attached sees that it has been replaced */
    uint64_t attach = ++t->next_attach;
    s->attach = attach;
    s->wake_fd = wake_pipe[1];
    if (s->master >= 0) l.pty = fcntl(s->master, F_DUPFD_CLOEXEC, 3);
    uint64_t sent = 0, replay_end = s->total;
    pthread_mutex_unlock(&t->mu);

    fprintf(stderr, "[terminal] %s %s session %s\n", who, created ? "opened" : "returned to", session);

    uint8_t *chunk = malloc(TERM_CHUNK);
    char note[96];
    snprintf(note, sizeof(note), "{\"type\":\"hello\",\"id\":\"%s\",\"reattached\":%s}",
             session, created ? "false" : "true");
    bool ok = chunk && ws_send_text(l.fd, note);
    bool replaying = !created; /* a new shell has nothing to replay */
    bool first_chunk = true;
    uint64_t last_rx = now_ms(), last_ping = last_rx;
    bool finished = false;
    int finished_code = 0;

    /* A short queue in the socket, so a slow screen sees Ctrl+C take effect
     * soon: what it cannot keep up with is dropped from the ring instead. */
    int send_buffer = 64 * 1024;
    setsockopt(l.fd, SOL_SOCKET, SO_SNDBUF, &send_buffer, sizeof(send_buffer));

    while (ok && tailhttp_server_running(conn)) {
        pthread_mutex_lock(&t->mu);
        bool stopping = t->stopping;
        bool replaced = !stopping && s->attach != attach;
        bool pending = sent < s->total;
        bool exited = s->exited;
        int exit_code = s->exit_code;
        pthread_mutex_unlock(&t->mu);
        if (stopping) break;
        if (allowed && !allowed(ctx)) {
            ws_send_text(l.fd, "{\"type\":\"signed-out\"}");
            break;
        }
        if (replaced) {
            ws_send_text(l.fd, "{\"type\":\"taken\"}");
            break;
        }
        if (replaying && sent >= replay_end) {
            replaying = false;
            ok = ws_send_text(l.fd, "{\"type\":\"replay-end\"}");
            continue;
        }
        if (!pending && exited) {
            finished = true;
            finished_code = exit_code;
            break;
        }

        bool listen = l.input.len < WS_MAX_MESSAGE;
        struct pollfd p[3] = {
            { .fd = listen || pending ? l.fd : -1,
              .events = (short)((listen ? POLLIN : 0) | (pending ? POLLOUT : 0)) },
            { .fd = wake_pipe[0], .events = POLLIN },
            { .fd = l.input.len ? l.pty : -1, .events = POLLOUT },
        };
        if (poll(p, 3, 500) < 0 && errno != EINTR) break;

        if (p[1].revents & POLLIN) {
            char drain[64];
            while (read(wake_pipe[0], drain, sizeof(drain)) > 0) {}
        }
        /* What was typed goes first, ahead of more output. */
        if (listen && (p[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            uint8_t received[4096];
            ssize_t n = recv(l.fd, received, sizeof(received), 0);
            if (n <= 0 || !buffer_add(&l.rx, received, (size_t)n) || !read_frames(&l)) break;
            last_rx = now_ms();
        } else if (p[0].revents & (POLLHUP | POLLERR)) {
            break;
        }
        if (l.input.len) {
            ssize_t n = l.pty >= 0 ? write(l.pty, l.input.data, l.input.len) : -1;
            if (n > 0) buffer_drop(&l.input, (size_t)n);
            else if (l.pty < 0 || (errno != EAGAIN && errno != EINTR)) l.input.len = 0;
        }
        /* One piece of output at a time, and only when the socket has room. */
        if (p[0].revents & POLLOUT) {
            size_t n = 0;
            bool dropped = false;
            pthread_mutex_lock(&t->mu);
            if (!t->stopping && s->attach == attach) {
                uint64_t before = sent;
                n = ring_read(s, &sent, chunk, TERM_CHUNK);
                dropped = sent - n > before;
            }
            pthread_mutex_unlock(&t->mu);
            if (n) {
                /* Old output was dropped: start at a line, not inside an escape code. */
                const uint8_t *from = chunk;
                if (dropped) {
                    const uint8_t *newline = memchr(chunk, '\n', n);
                    if (newline) {
                        n -= (size_t)(newline + 1 - chunk);
                        from = newline + 1;
                    }
                    /* CAN ends an escape code the last piece left open. */
                    if (!first_chunk) ok = ws_send(l.fd, WS_BINARY, "\x18\r\n", 3);
                }
                first_chunk = false;
                if (ok && n) ok = ws_send(l.fd, WS_BINARY, from, n);
            }
        }
        uint64_t now = now_ms();
        if (now - last_ping >= TERM_PING_MS) {
            last_ping = now;
            ok = ok && ws_send(l.fd, WS_PING, NULL, 0);
        }
        if (now - last_rx >= TERM_DEAD_MS) break; /* the screen vanished */
    }

    pthread_mutex_lock(&t->mu);
    if (s->used && s->attach == attach) {
        s->wake_fd = -1;
        s->detached_ms = now_ms();
        release_if_done(t, s);
    }
    pthread_mutex_unlock(&t->mu);
    if (finished) { /* said after the slot is free, so a new shell can follow at once */
        snprintf(note, sizeof(note), "{\"type\":\"exit\",\"code\":%d}", finished_code);
        ws_send_text(l.fd, note);
    }
    if (!l.close_sent) ws_send(l.fd, WS_CLOSE, NULL, 0);
    close(wake_pipe[0]);
    close(wake_pipe[1]);
    if (l.pty >= 0) close(l.pty);
    free(chunk);
    free(l.rx.data);
    free(l.message.data);
    free(l.input.data);
}

/* The program in the foreground, for the tab's name. */
static void foreground_name(int master, char *out, size_t cap) {
    out[0] = '\0';
    pid_t group = master >= 0 ? tcgetpgrp(master) : -1;
    if (group <= 0) return;
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/comm", (int)group);
    FILE *f = fopen(path, "re");
    if (!f) return;
    if (fgets(out, (int)cap, f)) out[strcspn(out, "\n")] = '\0';
    fclose(f);
}

void tr_terminals_list(tr_terminals_t *t, tailhttp_conn_t *conn) {
    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_int(&jb, "max", TERM_MAX);
    tr_jb_kv_arr_begin(&jb, "sessions");
    if (t) {
        pthread_mutex_lock(&t->mu);
        for (int i = 0; i < TERM_MAX; ++i) {
            const term_t *s = &t->s[i];
            if (!s->used || s->exited) continue;
            char name[64];
            foreground_name(s->master, name, sizeof(name));
            tr_jb_obj_begin(&jb);
            tr_jb_kv_str(&jb, "id", s->id);
            tr_jb_kv_str(&jb, "name", name);
            tr_jb_kv_bool(&jb, "attached", s->wake_fd >= 0);
            tr_jb_obj_end(&jb);
        }
        pthread_mutex_unlock(&t->mu);
    }
    tr_jb_arr_end(&jb);
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    tailhttp_send_json(conn, 200, json, len, NULL);
    free(json);
}

void tr_terminals_kill(tr_terminals_t *t, tailhttp_conn_t *conn, const char *id,
                       const char *who) {
    bool found = false;
    if (t) {
        pthread_mutex_lock(&t->mu);
        term_t *s = find_session(t, id);
        if (s) {
            s->kill_requested = true;
            kill(-s->pid, SIGHUP);
            found = true;
            /* Answer once the slot is free, so "closed" means a new one can open. */
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_sec += 3;
            while (!t->stopping && s->used && strcmp(s->id, id) == 0) {
                if (pthread_cond_timedwait(&t->changed, &t->mu, &until) != 0) break;
            }
        }
        pthread_mutex_unlock(&t->mu);
    }
    if (!found) {
        tailhttp_send_error(conn, 404, "That terminal has already ended.", NULL, false);
        return;
    }
    fprintf(stderr, "[terminal] %s closed session %s\n", who, id);
    tailhttp_send_json(conn, 200, "{}", 2, NULL);
}
