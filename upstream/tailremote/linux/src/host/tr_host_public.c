#include "tr_host_public.h"
#include "tr_host_internal.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

/* 32 symbols, without the ones that are easy to confuse (I, O, 0, 1). */
static const char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
_Static_assert(sizeof(kAlphabet) - 1 == 32, "one symbol per five bits");

typedef struct {
    uint32_t id; /* 0: free */
    char token[TR_PUBLIC_TOKEN_CHARS + 1];
    char ip[64];
    char agent[128];
    uint64_t started_ms;
    uint64_t expires_ms;
} session_t;

struct tr_public {
    pthread_mutex_t mu;
    char code[TR_PUBLIC_CODE_CHARS + 1]; /* empty: none waiting */
    uint64_t code_expires_ms;
    session_t sessions[TR_PUBLIC_MAX_SESSIONS];
    uint32_t next_id;
};

static bool random_bytes(void *out, size_t len) {
    uint8_t *p = out;
    while (len) {
        ssize_t n = getrandom(p, len, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        len -= (size_t)n;
    }
    return true;
}

tr_public_t *tr_public_create(void) {
    tr_public_t *p = calloc(1, sizeof(*p));
    if (p) pthread_mutex_init(&p->mu, NULL);
    return p;
}

void tr_public_destroy(tr_public_t *p) {
    if (!p) return;
    pthread_mutex_destroy(&p->mu);
    free(p);
}

bool tr_public_new_code(tr_public_t *p, uint64_t now_ms, char out[TR_PUBLIC_CODE_CHARS + 2]) {
    uint8_t r[TR_PUBLIC_CODE_CHARS];
    if (!p || !random_bytes(r, sizeof(r))) return false;
    pthread_mutex_lock(&p->mu);
    for (int i = 0; i < TR_PUBLIC_CODE_CHARS; ++i) p->code[i] = kAlphabet[r[i] & 31];
    p->code[TR_PUBLIC_CODE_CHARS] = '\0';
    p->code_expires_ms = now_ms + TR_PUBLIC_CODE_TTL_MS;
    snprintf(out, TR_PUBLIC_CODE_CHARS + 2, "%.4s-%.4s", p->code, p->code + 4);
    pthread_mutex_unlock(&p->mu);
    return true;
}

/* Upper case, without the spaces and dashes a person may type. */
static void tidy_code(const char *typed, char *out, size_t cap) {
    size_t n = 0;
    for (; typed && *typed && n + 1 < cap; ++typed) {
        char c = *typed;
        if (c == ' ' || c == '-') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[n++] = c;
    }
    out[n] = '\0';
}

bool tr_public_redeem(tr_public_t *p, const char *typed, const char *ip, const char *agent,
                      uint64_t now_ms, char token[TR_PUBLIC_TOKEN_CHARS + 1]) {
    uint8_t r[TR_PUBLIC_TOKEN_CHARS / 2];
    if (!p || !random_bytes(r, sizeof(r))) return false;
    char code[TR_PUBLIC_CODE_CHARS + 4];
    tidy_code(typed, code, sizeof(code));

    pthread_mutex_lock(&p->mu);
    bool ok = p->code[0] && now_ms < p->code_expires_ms && tailhttp_const_time_eq(code, p->code);
    if (!ok) {
        pthread_mutex_unlock(&p->mu);
        return false;
    }
    p->code[0] = '\0'; /* one use */

    /* A free place, or else the one signed in longest. */
    session_t *s = &p->sessions[0];
    for (int i = 0; i < TR_PUBLIC_MAX_SESSIONS; ++i) {
        session_t *c = &p->sessions[i];
        if (!c->id || now_ms >= c->expires_ms) {
            s = c;
            break;
        }
        if (c->started_ms < s->started_ms) s = c;
    }
    memset(s, 0, sizeof(*s));
    s->id = ++p->next_id;
    for (size_t i = 0; i < sizeof(r); ++i) snprintf(s->token + 2 * i, 3, "%02x", r[i]);
    snprintf(s->ip, sizeof(s->ip), "%s", ip ? ip : "");
    /* The browser names itself: keep it to plain, printable text. */
    size_t n = 0;
    for (const char *a = agent ? agent : ""; *a && n + 1 < sizeof(s->agent); ++a) {
        if (*a >= 0x20 && *a < 0x7f) s->agent[n++] = *a;
    }
    s->started_ms = now_ms;
    s->expires_ms = now_ms + TR_PUBLIC_SESSION_TTL_MS;
    snprintf(token, TR_PUBLIC_TOKEN_CHARS + 1, "%s", s->token);
    pthread_mutex_unlock(&p->mu);
    return true;
}

uint32_t tr_public_session_for(tr_public_t *p, const char *token, uint64_t now_ms,
                               uint64_t *left_ms) {
    if (!p || !token || strlen(token) != TR_PUBLIC_TOKEN_CHARS) return 0;
    uint32_t id = 0;
    pthread_mutex_lock(&p->mu);
    for (int i = 0; i < TR_PUBLIC_MAX_SESSIONS; ++i) {
        const session_t *s = &p->sessions[i];
        if (s->id && now_ms < s->expires_ms && tailhttp_const_time_eq(token, s->token)) {
            id = s->id;
            if (left_ms) *left_ms = s->expires_ms - now_ms;
        }
    }
    pthread_mutex_unlock(&p->mu);
    return id;
}

bool tr_public_session_live(tr_public_t *p, uint32_t id, uint64_t now_ms) {
    if (!p || !id) return false;
    bool live = false;
    pthread_mutex_lock(&p->mu);
    for (int i = 0; i < TR_PUBLIC_MAX_SESSIONS; ++i) {
        if (p->sessions[i].id == id && now_ms < p->sessions[i].expires_ms) live = true;
    }
    pthread_mutex_unlock(&p->mu);
    return live;
}

bool tr_public_end(tr_public_t *p, uint32_t id) {
    if (!p || !id) return false;
    bool found = false;
    pthread_mutex_lock(&p->mu);
    for (int i = 0; i < TR_PUBLIC_MAX_SESSIONS; ++i) {
        if (p->sessions[i].id == id) {
            memset(&p->sessions[i], 0, sizeof(p->sessions[i]));
            found = true;
        }
    }
    pthread_mutex_unlock(&p->mu);
    return found;
}

void tr_public_end_all(tr_public_t *p) {
    if (!p) return;
    pthread_mutex_lock(&p->mu);
    p->code[0] = '\0';
    memset(p->sessions, 0, sizeof(p->sessions));
    pthread_mutex_unlock(&p->mu);
}

void tr_public_list(tr_public_t *p, tr_jb_t *jb, uint64_t now_ms) {
    tr_jb_kv_arr_begin(jb, "sessions");
    if (p) {
        pthread_mutex_lock(&p->mu);
        for (int i = 0; i < TR_PUBLIC_MAX_SESSIONS; ++i) {
            const session_t *s = &p->sessions[i];
            if (!s->id || now_ms >= s->expires_ms) continue;
            tr_jb_obj_begin(jb);
            tr_jb_kv_uint(jb, "id", s->id);
            tr_jb_kv_str(jb, "ip", s->ip);
            tr_jb_kv_str(jb, "agent", s->agent);
            tr_jb_kv_uint(jb, "ageSec", (now_ms - s->started_ms) / 1000);
            tr_jb_kv_uint(jb, "leftSec", (s->expires_ms - now_ms) / 1000);
            tr_jb_obj_end(jb);
        }
        pthread_mutex_unlock(&p->mu);
    }
    tr_jb_arr_end(jb);
}

/* ---- publishing ---- */

#define PUBLIC_RETRY_MS (5ULL * 60 * 1000)

static void set_public_state(tr_host_t *host, bool published, const char *error, const char *help,
                             uint64_t retry_ms) {
    pthread_mutex_lock(&host->mu);
    host->public_published = published;
    snprintf(host->public_error, sizeof(host->public_error), "%s", error ? error : "");
    snprintf(host->public_help, sizeof(host->public_help), "%s", help ? help : "");
    host->public_retry_ms = retry_ms;
    pthread_mutex_unlock(&host->mu);
}

/* Call with public_mu held. */
static void close_public_link(tr_host_t *host, bool published) {
    if (published) (void)tr_tailscale_funnel_stop(TR_PUBLIC_HTTPS_PORT);
    if (host->public_http) {
        tailhttp_stop(host->public_http);
        tailhttp_destroy(host->public_http);
        host->public_http = NULL;
    }
    pthread_mutex_lock(&host->mu);
    host->public_port = 0;
    pthread_mutex_unlock(&host->mu);
}

void tr_host_public_sync(tr_host_t *host, bool now) {
    if (!host || !host->public_auth) return;
    pthread_mutex_lock(&host->public_mu);
    pthread_mutex_lock(&host->mu);
    bool want = host->public_enabled && !host->stopping;
    bool published = host->public_published;
    bool ready = host->ts.running && host->ts.dns[0] && !host->cfg.direct_mode &&
                 !host->cfg.no_terminal && geteuid() != 0;
    char dns[sizeof(host->ts.dns)];
    snprintf(dns, sizeof(dns), "%s", host->ts.dns);
    uint64_t retry_ms = host->public_retry_ms;
    pthread_mutex_unlock(&host->mu);

    if (!want) {
        close_public_link(host, published);
        tr_public_end_all(host->public_auth);
        set_public_state(host, false, NULL, NULL, 0);
    } else if (!published && (now || tr_host_now_ms() >= retry_ms)) {
        if (!ready) {
            set_public_state(host, false, "Waiting for Tailscale to connect.", NULL, 0);
        } else {
            if (!host->public_http)
                host->public_http = tr_host_start_public_listener(host, TR_PUBLIC_LOCAL_PORT);
            char error[256] = "", help[256] = "";
            uint16_t port = 0;
            if (host->public_http) {
                port = tailhttp_port(host->public_http);
                pthread_mutex_lock(&host->mu);
                host->public_port = port;
                pthread_mutex_unlock(&host->mu);
            }
            if (port && tr_tailscale_funnel_start(dns, port, TR_PUBLIC_HTTPS_PORT, error,
                                                  sizeof(error), help, sizeof(help)) == 0) {
                set_public_state(host, true, NULL, NULL, 0);
                fprintf(stderr, "[laptop] link published at https://%s:%u/\n", dns,
                        (unsigned)TR_PUBLIC_HTTPS_PORT);
            } else {
                if (!port)
                    snprintf(error, sizeof(error), "Port %u on this computer is in use.",
                             (unsigned)TR_PUBLIC_LOCAL_PORT);
                fprintf(stderr, "[laptop] link not published: %s\n", error);
                set_public_state(host, false, error, help, tr_host_now_ms() + PUBLIC_RETRY_MS);
            }
        }
    }
    pthread_mutex_unlock(&host->public_mu);
}

void tr_host_public_stop(tr_host_t *host) {
    if (!host) return;
    pthread_mutex_lock(&host->public_mu);
    pthread_mutex_lock(&host->mu);
    bool published = host->public_published;
    host->public_published = false;
    pthread_mutex_unlock(&host->mu);
    close_public_link(host, published);
    tr_public_end_all(host->public_auth);
    pthread_mutex_unlock(&host->public_mu);
}
