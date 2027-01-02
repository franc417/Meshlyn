#include "tr_host_internal.h"
#include "tr_host_term.h"
#include "tr_settings.h"
#include "transfer/tr_transfer_internal.h"
#include "tr_tailscale_proxy_peer.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define TR_AUTH_MAX_FAILS            5
#define TR_AUTH_WINDOW_MS            60000ULL

static bool is_loopback_ip(const char *ip) {
    return ip && (strcmp(ip, "127.0.0.1") == 0 || strcmp(ip, "::1") == 0);
}

static bool extract_xff_last_ip(const tailhttp_req_t *req, char *out, size_t cap) {
    if (!req || !out || cap == 0) return false;
    const char *xff = tailhttp_header(req, "X-Forwarded-For");
    if (!xff || !xff[0]) return false;
    const char *last = strrchr(xff, ',');
    const char *p = last ? last + 1 : xff;
    while (*p == ' ' || *p == '\t') p++;
    snprintf(out, cap, "%s", p);
    size_t l = strlen(out);
    while (l > 0 && (out[l - 1] == ' ' || out[l - 1] == '\t')) out[--l] = '\0';
    return out[0] != '\0';
}

void tr_host_get_caller_ip(const tr_host_t *host, const tailhttp_req_t *req, bool is_direct_req,
                           char *out, size_t cap) {
    if (!is_direct_req && !host->cfg.direct_mode) {
        if (extract_xff_last_ip(req, out, cap)) {
            return;
        }
    }
    snprintf(out, cap, "%s", req->peer_ip);
}

bool tr_host_is_local_request(const tr_host_t *host, const tailhttp_req_t *req, bool is_direct_req) {
    if (!host || !req || is_direct_req || host->cfg.direct_mode) return false;
    if (!is_loopback_ip(req->peer_ip)) return false;
    if (tailhttp_header(req, "X-Forwarded-For") != NULL) return false;
    const char *host_hdr = tailhttp_header(req, "Host");
    if (!host_hdr || !host_hdr[0]) return false;
    uint16_t bound_port = host->http ? tailhttp_port(host->http) : host->cfg.port;
    char expected_host[64];
    snprintf(expected_host, sizeof(expected_host), "127.0.0.1:%u", (unsigned)bound_port);
    if (strcmp(host_hdr, expected_host) != 0) return false;
    const char *local_hdr = tailhttp_header(req, TR_LOCAL_KEY_HEADER);
    if (!local_hdr || !local_hdr[0] || !host->local_key[0]) return false;
    return tailhttp_const_time_eq(local_hdr, host->local_key);
}

static bool is_tailnet_ip(const char *ip) {
    if (!ip || !ip[0]) return false;
    struct in_addr v4;
    if (inet_pton(AF_INET, ip, &v4) == 1) {
        uint32_t addr = ntohl(v4.s_addr);
        return (addr & 0xFFC00000u) == 0x64400000u;
    }
    struct in6_addr v6;
    if (inet_pton(AF_INET6, ip, &v6) == 1) {
        return v6.s6_addr[0] == 0xfd && v6.s6_addr[1] == 0x7a &&
               v6.s6_addr[2] == 0x11 && v6.s6_addr[3] == 0x5c &&
               v6.s6_addr[4] == 0xa1 && v6.s6_addr[5] == 0xe0;
    }
    return false;
}

static int auth_rate_limit_retry_after(tr_host_t *host, const char *ip) {
    uint64_t now = tr_host_now_ms();
    int retry_after = 0;
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_AUTH_TRACK; ++i) {
        if (host->auth_fails[i].ip[0] && strcmp(host->auth_fails[i].ip, ip) == 0) {
            if (now - host->auth_fails[i].window_start_ms >= TR_AUTH_WINDOW_MS) {
                host->auth_fails[i].ip[0] = '\0';
                host->auth_fails[i].fails = 0;
            } else if (host->auth_fails[i].fails >= TR_AUTH_MAX_FAILS) {
                uint64_t elapsed = now - host->auth_fails[i].window_start_ms;
                uint64_t rem = (elapsed < TR_AUTH_WINDOW_MS) ? (TR_AUTH_WINDOW_MS - elapsed) : 1000ULL;
                retry_after = (int)((rem + 999ULL) / 1000ULL);
            }
            break;
        }
    }
    pthread_mutex_unlock(&host->mu);
    if (retry_after > 60) retry_after = 60;
    return retry_after;
}

#define TR_CLEAR_AUTH_COOKIE_HDR "Set-Cookie: tr_auth=; HttpOnly; SameSite=Lax; Path=/; Max-Age=0\r\n"

static void auth_send_rate_limited(tailhttp_conn_t *conn, int retry_after, bool clear_cookie) {
    if (retry_after < 1) retry_after = 1;
    char extra[160];
    snprintf(extra, sizeof(extra), "Retry-After: %d\r\n%s",
             retry_after, clear_cookie ? TR_CLEAR_AUTH_COOKIE_HDR : "");
    static const char body[] =
        "{\"error\":\"Too many failed attempts. Try again in a minute.\",\"authRequired\":true}";
    tailhttp_send_json(conn, 429, body, sizeof(body) - 1, extra);
}

static void auth_record_failure(tr_host_t *host, const char *ip) {
    uint64_t now = tr_host_now_ms();
    pthread_mutex_lock(&host->mu);
    int slot = -1;
    int oldest_slot = 0;
    uint64_t oldest_ms = UINT64_MAX;
    for (int i = 0; i < TR_MAX_AUTH_TRACK; ++i) {
        auth_fail_entry_t *cur = &host->auth_fails[i];
        if (cur->ip[0] && strcmp(cur->ip, ip) == 0) {
            slot = i;
            break;
        }
        if (!cur->ip[0] || now - cur->window_start_ms >= TR_AUTH_WINDOW_MS) {
            if (slot < 0) slot = i;
        } else if (cur->window_start_ms < oldest_ms) {
            oldest_ms = cur->window_start_ms;
            oldest_slot = i;
        }
    }
    if (slot < 0) slot = oldest_slot;
    auth_fail_entry_t *e = &host->auth_fails[slot];
    if (strcmp(e->ip, ip) != 0 || now - e->window_start_ms >= TR_AUTH_WINDOW_MS) {
        snprintf(e->ip, sizeof(e->ip), "%s", ip);
        e->fails = 1;
        e->window_start_ms = now;
    } else {
        e->fails++;
    }
    pthread_mutex_unlock(&host->mu);
}

static void auth_clear_failures(tr_host_t *host, const char *ip) {
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_AUTH_TRACK; ++i) {
        if (host->auth_fails[i].ip[0] && strcmp(host->auth_fails[i].ip, ip) == 0) {
            host->auth_fails[i].ip[0] = '\0';
            host->auth_fails[i].fails = 0;
            break;
        }
    }
    pthread_mutex_unlock(&host->mu);
}

static void auth_clear_all_failures_locked(tr_host_t *host) {
    memset(host->auth_fails, 0, sizeof(host->auth_fails));
}

static bool host_is_streaming(const tailhttp_req_t *req, void *userdata) {
    (void)userdata;
    return strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/files/upload") == 0;
}

static void host_on_direct_request(tailhttp_conn_t *conn, const tailhttp_req_t *req, void *userdata);

tailhttp_server_t *tr_host_start_direct_listener(tr_host_t *host, uint16_t port) {
    tailhttp_config_t dcfg;
    memset(&dcfg, 0, sizeof(dcfg));
    dcfg.bind_addr = "0.0.0.0";
    dcfg.port = port;
    dcfg.on_request = host_on_direct_request;
    dcfg.is_streaming = host_is_streaming;
    dcfg.userdata = host;
    tailhttp_server_t *srv = tailhttp_create(&dcfg);
    if (srv && tailhttp_start(srv) == 0) {
        return srv;
    }
    if (srv) tailhttp_destroy(srv);
    return NULL;
}

static void handle_direct_control(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    const tr_jv_t *en_val = tr_jv_get(body, "enabled");
    const tr_jv_t *port_val = tr_jv_get(body, "port");
    bool want_rotate = tr_jv_bool(tr_jv_get(body, "rotate"), false) ||
                       tr_jv_bool(tr_jv_get(body, "rotateToken"), false);
    bool has_enabled = (en_val != NULL);
    bool want_enabled = has_enabled ? tr_jv_bool(en_val, false) : false;
    bool has_port = (port_val != NULL);
    uint16_t main_port = host->http ? tailhttp_port(host->http) : host->cfg.port;
    uint16_t parsed_port = 0;
    bool port_ok = !has_port || tr_settings_parse_direct_port_jv(port_val, main_port, &parsed_port);
    tr_json_free(body);

    if (!port_ok) {
        tailhttp_send_error(conn, 400,
                            "Port must be between 1024 and 65535 (excluding 7443 and 17581).",
                            NULL, false);
        return;
    }

    pthread_mutex_lock(&host->direct_ctrl_mu);

    pthread_mutex_lock(&host->mu);
    bool direct_mode = host->cfg.direct_mode;
    bool was_enabled = (host->direct_http != NULL);
    uint16_t prev_port = host->direct_port ? host->direct_port : TR_DIRECT_DEFAULT_PORT;
    char cand_tok[65];
    snprintf(cand_tok, sizeof(cand_tok), "%s", host->direct_token);
    pthread_mutex_unlock(&host->mu);

    if (want_rotate) {
        if (tr_host_generate_direct_token(cand_tok, sizeof(cand_tok)) != 0) {
            pthread_mutex_unlock(&host->direct_ctrl_mu);
            tailhttp_send_error(conn, 500, "Failed to generate Direct Network token.", NULL, false);
            return;
        }
    }

    uint16_t target_port = has_port ? parsed_port : prev_port;
    bool port_changed = has_port && (target_port != prev_port);
    bool next_enabled = direct_mode ? true : (has_enabled ? want_enabled : was_enabled);
    bool need_start = !direct_mode && next_enabled && (!was_enabled || port_changed);

    tailhttp_server_t *new_srv = NULL;
    if (need_start) {
        new_srv = tr_host_start_direct_listener(host, target_port);
        if (!new_srv) {
            pthread_mutex_lock(&host->mu);
            snprintf(host->direct_error, sizeof(host->direct_error),
                     "Failed to bind Direct Network port %u.", (unsigned)target_port);
            pthread_mutex_unlock(&host->mu);
            pthread_mutex_unlock(&host->direct_ctrl_mu);
            char emsg[128];
            snprintf(emsg, sizeof(emsg), "Failed to bind Direct Network port %u.", (unsigned)target_port);
            tailhttp_send_error(conn, 500, emsg, NULL, false);
            return;
        }
        target_port = tailhttp_port(new_srv);
    }

    if (!direct_mode) {
        tr_direct_settings_t ds;
        memset(&ds, 0, sizeof(ds));
        ds.enabled = next_enabled;
        ds.port = target_port;
        snprintf(ds.token, sizeof(ds.token), "%s", cand_tok);
        if (!tr_settings_save_direct(&ds)) {
            if (new_srv) {
                tailhttp_stop(new_srv);
                tailhttp_destroy(new_srv);
            }
            pthread_mutex_unlock(&host->direct_ctrl_mu);
            tailhttp_send_error(conn, 500, "Failed to persist Direct Network settings.", NULL, false);
            return;
        }
    }

    tailhttp_server_t *to_stop = NULL;
    tr_session_t *to_close[TR_MAX_SESSIONS];
    int close_count = 0;
    bool need_wake = false;

    pthread_mutex_lock(&host->mu);
    snprintf(host->direct_token, sizeof(host->direct_token), "%s", cand_tok);
    if (!direct_mode) {
        if (new_srv) {
            to_stop = host->direct_http;
            host->direct_http = new_srv;
        } else if (!next_enabled && host->direct_http) {
            to_stop = host->direct_http;
            host->direct_http = NULL;
        }
        host->direct_port = target_port;
        host->direct_want_enabled = next_enabled;
        host->direct_error[0] = '\0';
    }
    if (want_rotate || port_changed || (has_enabled && !want_enabled)) {
        auth_clear_all_failures_locked(host);
        host->direct_auth_gen++;
        for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
            tr_session_t *s = host->sessions[i];
            if (s && s->direct) {
                tr_host_detach_session_locked(host, s);
                to_close[close_count++] = s;
            }
        }
        if (close_count > 0) {
            tr_host_refresh_idle_inhibit_locked(host);
            need_wake = tr_host_update_idle_state_locked(host);
        }
    }
    bool enabled = direct_mode || (host->direct_http != NULL);
    uint16_t port = direct_mode
                        ? (host->http ? tailhttp_port(host->http) : host->cfg.port)
                        : (host->direct_port ? host->direct_port : TR_DIRECT_DEFAULT_PORT);
    pthread_mutex_unlock(&host->mu);

    pthread_mutex_unlock(&host->direct_ctrl_mu);

    tr_host_sync_direct_mdns(host);

    if (close_count > 0) {
        tr_host_sync_sleep_inhibit(host);
    }
    for (int i = 0; i < close_count; ++i) {
        tr_host_teardown_session_resources(to_close[i]);
    }
    if (need_wake) tr_host_wake_reaper(host);
    if (to_stop) {
        tailhttp_stop(to_stop);
        tailhttp_destroy(to_stop);
    }

    tr_jb_t jb;
    tr_jb_init(&jb, 192);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_bool(&jb, "enabled", enabled);
    tr_jb_kv_uint(&jb, "port", port);
    tr_jb_kv_str(&jb, "token", cand_tok);
    tr_jb_obj_end(&jb);
    size_t jlen = 0;
    char *json = tr_jb_take(&jb, &jlen);
    tailhttp_send_json(conn, 200, json, jlen, NULL);
    free(json);
}

/* A Tailscale address proves the device is in the tailnet, not whose it is.
 * Serve adds the signed-in user (and strips any the client sent); tagged devices
 * have none. Only the owner of this computer, or someone it lists, gets in. */
static bool login_is_allowed(tr_host_t *host, const char *login) {
    if (host->cfg.any_user) return true;
    if (!login || !login[0]) return false;
    pthread_mutex_lock(&host->mu);
    bool owner = host->ts.owner_login[0] && strcasecmp(login, host->ts.owner_login) == 0;
    pthread_mutex_unlock(&host->mu);
    return owner || tr_settings_login_is_allowed(login);
}

static void send_stranger_refusal(tailhttp_conn_t *conn, const tailhttp_req_t *req,
                                  const char *login) {
    if (strncmp(req->path, "/api/", 5) == 0) {
        tailhttp_send_error(conn, 403, "This computer only lets its owner in.", "not_owner", false);
        return;
    }
    char who[200] = {0};
    size_t n = 0;
    for (const char *p = login ? login : ""; *p && n + 1 < sizeof(who); ++p) {
        if (!strchr("<>&\"'", *p) && (unsigned char)*p >= 0x20) who[n++] = *p;
    }
    char page[768];
    int len = snprintf(page, sizeof(page),
        "<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width\">"
        "<title>Meshlyn</title><body style=\"background:#000;color:#fff;font:15px monospace;padding:24px\">"
        "<p>This computer only lets its owner in.</p><p>%s%s</p>",
        who[0] ? "You are signed in to Tailscale as " : "This device is not signed in as a person.",
        who);
    tailhttp_send_bytes(conn, 403, "text/html; charset=utf-8", page, (size_t)len,
                        "Cache-Control: no-store\r\n");
}

/* Terminal-only access. A shell is offered over Tailscale HTTPS or on this
 * computer, never on the unencrypted Direct Network link. */
static void handle_terminal(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req,
                            bool is_direct_req, const char *expected_origin, const char *who,
                            tr_terminals_allowed_cb allowed, void *allowed_ctx) {
    if (is_direct_req) {
        tailhttp_send_error(conn, 403, "The terminal needs the private Tailscale link.", NULL, false);
        return;
    }
    if (host->cfg.no_terminal) {
        tailhttp_send_error(conn, 403, "The terminal is turned off on this computer.", NULL, false);
        return;
    }
    if (geteuid() == 0) {
        tailhttp_send_error(conn, 403, "Meshlyn does not open a terminal while running as root.",
                            NULL, false);
        return;
    }
    bool get = strcmp(req->method, "GET") == 0;
    if (get && strcmp(req->path, "/api/terminal") == 0) {
        /* Browsers let any page open a WebSocket, so only our own page may. They
         * always send Origin here; the shared helper would let a missing one by. */
        const char *origin = tailhttp_header(req, "Origin");
        if (!origin || !origin[0] || !tailhttp_origin_matches(origin, expected_origin)) {
            tailhttp_send_error(conn, 403, "Open the terminal from Meshlyn.", NULL, false);
            return;
        }
        tr_terminals_attach(host->terminals, conn, req, who, allowed, allowed_ctx);
    } else if (get && strcmp(req->path, "/api/terminal/sessions") == 0) {
        tr_terminals_list(host->terminals, conn);
    } else if (strcmp(req->method, "DELETE") == 0 &&
               strncmp(req->path, "/api/terminal/sessions/", 23) == 0) {
        tr_terminals_kill(host->terminals, conn, req->path + 23, who);
    } else {
        tailhttp_send_error(conn, 404, "Endpoint not implemented", NULL, false);
    }
}

/* ---- the laptop link: a browser without Tailscale, through Funnel ---- */

typedef struct {
    tr_public_t *auth;
    uint32_t session;
} public_session_t;

static bool public_session_allowed(void *ctx) {
    const public_session_t *s = ctx;
    return tr_public_session_live(s->auth, s->session, tr_host_now_ms());
}

#define PUBLIC_COOKIE_TAIL "; Path=/; Secure; HttpOnly; SameSite=Strict"
#define PUBLIC_CLEAR_COOKIE_HDR "Set-Cookie: " TR_PUBLIC_COOKIE "=; Max-Age=0" PUBLIC_COOKIE_TAIL "\r\n"

/* Only the sign-in page and what it shows are for anyone. */
static bool public_open_file(const char *path) {
    return strncmp(path, "/signin/", 8) == 0 || strcmp(path, "/icon.svg") == 0 ||
           strcmp(path, "/icon-180.png") == 0;
}

static bool public_member_file(const char *path) {
    return strncmp(path, "/terminal/", 10) == 0 || strncmp(path, "/vendor/xterm/", 14) == 0 ||
           strcmp(path, "/viewer.webmanifest") == 0 || strcmp(path, "/icon-maskable.svg") == 0;
}

static void public_page(tr_host_t *host, tailhttp_conn_t *conn, const char *name,
                        const char *policy) {
    char path[PATH_MAX], headers[768];
    snprintf(path, sizeof(path), "%s/%s", host->web_dir, name);
    snprintf(headers, sizeof(headers),
             "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
             "Content-Security-Policy: default-src 'none'; %s; base-uri 'none'; "
             "frame-ancestors 'none'\r\n",
             policy);
    if (tailhttp_send_file(conn, path, "text/html; charset=utf-8", headers) != 0)
        tailhttp_send_error(conn, 404, "Not found", NULL, false);
}

static void public_redirect(tailhttp_conn_t *conn, const char *to) {
    char headers[128];
    snprintf(headers, sizeof(headers), "Location: %s\r\nCache-Control: no-store\r\n", to);
    tailhttp_send_bytes(conn, 302, "text/plain; charset=utf-8", "", 0, headers);
}

static void public_sign_in(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req,
                           const char *ip) {
    int wait = auth_rate_limit_retry_after(host, ip);
    if (wait > 0) {
        auth_send_rate_limited(conn, wait, false);
        return;
    }
    if (!req->body || req->body_len > 256) {
        tailhttp_send_error(conn, 400, "Send the code.", NULL, false);
        return;
    }
    tr_jv_t *body = tr_json_parse(req->body, req->body_len);
    char token[TR_PUBLIC_TOKEN_CHARS + 1];
    bool ok = tr_public_redeem(host->public_auth, tr_jv_str(tr_jv_get(body, "code"), ""), ip,
                               tailhttp_header(req, "User-Agent"), tr_host_now_ms(), token);
    tr_json_free(body);
    if (!ok) {
        auth_record_failure(host, ip);
        fprintf(stderr, "[laptop] wrong or expired code from %s\n", ip);
        tailhttp_send_error(conn, 401, "That code is wrong or has expired.", NULL, false);
        return;
    }
    auth_clear_failures(host, ip);
    fprintf(stderr, "[laptop] signed in from %s\n", ip);
    char cookie[256];
    snprintf(cookie, sizeof(cookie), "Set-Cookie: " TR_PUBLIC_COOKIE "=%s; Max-Age=%llu"
             PUBLIC_COOKIE_TAIL "\r\n", token,
             (unsigned long long)(TR_PUBLIC_SESSION_TTL_MS / 1000));
    tailhttp_send_json(conn, 200, "{}", 2, cookie);
}

/* A request from the public internet. It carries no identity, so only the routes
 * listed here exist for it, and all but the sign-in page need a signed-in cookie. */
static void handle_public_request(tr_host_t *host, tailhttp_conn_t *conn,
                                  const tailhttp_req_t *req) {
    char authority[320] = "";
    uint16_t port = 0;
    pthread_mutex_lock(&host->mu);
    if (host->public_enabled && host->ts.dns[0])
        snprintf(authority, sizeof(authority), "%s:%u", host->ts.dns,
                 (unsigned)TR_PUBLIC_HTTPS_PORT);
    port = host->public_port;
    pthread_mutex_unlock(&host->mu);

    char ip[64] = {0};
    const char *host_hdr = tailhttp_header(req, "Host");
    if (!authority[0] || !port || !host_hdr || strcasecmp(host_hdr, authority) != 0 ||
        !is_loopback_ip(req->peer_ip) ||
        !tr_tailscale_is_trusted_loopback_proxy(req->peer_ip, req->peer_port, port) ||
        !extract_xff_last_ip(req, ip, sizeof(ip))) {
        tailhttp_send_error(conn, 403, "Private connection required.", NULL, false);
        return;
    }

    char origin[336];
    snprintf(origin, sizeof(origin), "https://%s", authority);
    bool read = strcmp(req->method, "GET") == 0 || strcmp(req->method, "HEAD") == 0;
    const char *sent_origin = tailhttp_header(req, "Origin");
    if (!read && (!sent_origin || !sent_origin[0] || !tailhttp_origin_matches(sent_origin, origin))) {
        tailhttp_send_error(conn, 403, "Open this action from Meshlyn.", NULL, false);
        return;
    }

    char token[TR_PUBLIC_TOKEN_CHARS + 1] = {0};
    uint64_t left_ms = 0;
    uint32_t session = 0;
    if (tailhttp_cookie(req, TR_PUBLIC_COOKIE, token, sizeof(token)))
        session = tr_public_session_for(host->public_auth, token, tr_host_now_ms(), &left_ms);

    if (strcmp(req->path, "/api/signin") == 0) {
        if (strcmp(req->method, "POST") == 0) {
            public_sign_in(host, conn, req, ip);
        } else if (!session) {
            tailhttp_send_error(conn, 401, "Sign in first.", NULL, true);
        } else if (strcmp(req->method, "GET") == 0) {
            char answer[64];
            int n = snprintf(answer, sizeof(answer), "{\"leftSec\":%llu}",
                             (unsigned long long)(left_ms / 1000));
            tailhttp_send_json(conn, 200, answer, (size_t)n, NULL);
        } else if (strcmp(req->method, "DELETE") == 0) {
            tr_public_end(host->public_auth, session);
            fprintf(stderr, "[laptop] signed out from %s\n", ip);
            tailhttp_send_json(conn, 200, "{}", 2, PUBLIC_CLEAR_COOKIE_HDR);
        } else {
            tailhttp_send_error(conn, 405, "Method not allowed.", NULL, false);
        }
        return;
    }

    if (strcmp(req->path, "/api/terminal") == 0 || strncmp(req->path, "/api/terminal/", 14) == 0) {
        if (!session) {
            tailhttp_send_error(conn, 401, "Sign in first.", NULL, true);
            return;
        }
        public_session_t ctx = {host->public_auth, session};
        char who[96];
        snprintf(who, sizeof(who), "a signed-in browser at %s", ip);
        handle_terminal(host, conn, req, false, origin, who, public_session_allowed, &ctx);
        return;
    }

    if (!read) {
        tailhttp_send_error(conn, 404, "Not found", NULL, false);
        return;
    }
    bool terminal = strcmp(req->path, "/terminal") == 0 || strcmp(req->path, "/terminal.html") == 0;
    if (strcmp(req->path, "/") == 0) {
        if (session) public_redirect(conn, "/terminal");
        else public_page(host, conn, "signin.html",
                         "script-src 'self'; style-src 'self'; img-src 'self'; connect-src 'self'");
    } else if (terminal) {
        char policy[640];
        snprintf(policy, sizeof(policy),
                 "script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; "
                 "font-src 'self' data:; manifest-src 'self'; connect-src 'self' wss://%s", authority);
        if (session) public_page(host, conn, "terminal.html", policy);
        else public_redirect(conn, "/");
    } else if (public_open_file(req->path) || (session && public_member_file(req->path))) {
        tailhttp_serve_static(conn, host->web_dir, req->path);
    } else {
        tailhttp_send_error(conn, 404, "Not found", NULL, false);
    }
}

/* The owner's controls for the link: only over Tailscale or on this computer. */
static void send_public_state(tr_host_t *host, tailhttp_conn_t *conn, int status) {
    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_obj_begin(&jb);
    pthread_mutex_lock(&host->mu);
    bool published = host->public_published;
    tr_jb_kv_bool(&jb, "available",
                  !host->cfg.direct_mode && !host->cfg.no_terminal && geteuid() != 0);
    tr_jb_kv_bool(&jb, "enabled", host->public_enabled);
    tr_jb_kv_bool(&jb, "published", published);
    tr_jb_kv_str(&jb, "error", host->public_error);
    tr_jb_kv_str(&jb, "helpUrl", host->public_help);
    char url[300] = "";
    if (host->ts.dns[0])
        snprintf(url, sizeof(url), "https://%s:%u/", host->ts.dns, (unsigned)TR_PUBLIC_HTTPS_PORT);
    tr_jb_kv_str(&jb, "url", url);
    pthread_mutex_unlock(&host->mu);
    tr_public_list(host->public_auth, &jb, tr_host_now_ms());
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    if (json) tailhttp_send_json(conn, status, json, len, NULL);
    else tailhttp_send_error(conn, 500, "Out of memory", NULL, false);
    free(json);
}

static void handle_public_controls(tr_host_t *host, tailhttp_conn_t *conn,
                                   const tailhttp_req_t *req, bool is_direct_req, const char *who) {
    if (is_direct_req || host->cfg.direct_mode || !host->public_auth) {
        tailhttp_send_error(conn, 403, "The laptop link needs Tailscale.", NULL, false);
        return;
    }
    if (strcmp(req->method, "GET") != 0 && !tr_host_is_local_request(host, req, false) &&
        !tailhttp_header(req, "Origin")) {
        tailhttp_send_error(conn, 403, "Open this action from Meshlyn.", NULL, false);
        return;
    }
    if (strcmp(req->path, "/api/public") == 0 && strcmp(req->method, "GET") == 0) {
        send_public_state(host, conn, 200);
    } else if (strcmp(req->path, "/api/public") == 0 && strcmp(req->method, "POST") == 0) {
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        const tr_jv_t *value = tr_jv_get(body, "enabled");
        bool valid = tr_jv_is_bool(value);
        bool enable = tr_jv_bool(value, false);
        tr_json_free(body);
        if (!valid) {
            tailhttp_send_error(conn, 400, "Say whether to turn it on.", NULL, false);
        } else if (enable && (host->cfg.no_terminal || geteuid() == 0)) {
            tailhttp_send_error(conn, 409, "The laptop link needs the terminal, which is off.",
                                NULL, false);
        } else if (!tr_settings_save_public(enable)) {
            tailhttp_send_error(conn, 500, "Could not save the setting.", NULL, false);
        } else {
            pthread_mutex_lock(&host->mu);
            host->public_enabled = enable;
            pthread_mutex_unlock(&host->mu);
            fprintf(stderr, "[laptop] %s turned the link %s\n", who, enable ? "on" : "off");
            tr_host_public_sync(host, true);
            send_public_state(host, conn, 200);
        }
    } else if (strcmp(req->path, "/api/public/code") == 0 && strcmp(req->method, "POST") == 0) {
        pthread_mutex_lock(&host->mu);
        bool published = host->public_published;
        pthread_mutex_unlock(&host->mu);
        char code[TR_PUBLIC_CODE_CHARS + 2];
        if (!published) {
            tailhttp_send_error(conn, 409, "Turn the laptop link on first.", NULL, false);
        } else if (!tr_public_new_code(host->public_auth, tr_host_now_ms(), code)) {
            tailhttp_send_error(conn, 500, "Could not make a code.", NULL, false);
        } else {
            char answer[96];
            int n = snprintf(answer, sizeof(answer), "{\"code\":\"%s\",\"leftSec\":%llu}", code,
                             (unsigned long long)(TR_PUBLIC_CODE_TTL_MS / 1000));
            tailhttp_send_json(conn, 200, answer, (size_t)n, NULL);
        }
    } else if (strncmp(req->path, "/api/public/sessions/", 21) == 0 &&
               strcmp(req->method, "DELETE") == 0) {
        char *end = NULL;
        unsigned long id = strtoul(req->path + 21, &end, 10);
        if (end && *end == '\0' && id > 0 && id <= UINT32_MAX &&
            tr_public_end(host->public_auth, (uint32_t)id)) {
            fprintf(stderr, "[laptop] %s signed a browser out\n", who);
            send_public_state(host, conn, 200);
        } else {
            tailhttp_send_error(conn, 404, "That sign-in has already ended.", NULL, false);
        }
    } else {
        tailhttp_send_error(conn, 404, "Endpoint not implemented", NULL, false);
    }
}

/* `via_public` is set for the listener that Funnel forwards to: browsers on the
 * tailnet reach it too, at the port in that link. */
static void host_handle_request(tr_host_t *host, tailhttp_conn_t *conn,
                                const tailhttp_req_t *req, bool is_direct_req, bool via_public) {
    /* Reject public Tailscale Funnel requests */
    if (tailhttp_header(req, "Tailscale-Funnel-Request") != NULL) {
        tailhttp_send_error(conn, 403, "Private connection required.", NULL, false);
        return;
    }

    const char *host_hdr = tailhttp_header(req, "Host");
    if (!host_hdr || !host_hdr[0]) {
        tailhttp_send_error(conn, 403, "Host header required.", NULL, false);
        return;
    }

    bool local = tr_host_is_local_request(host, req, is_direct_req);
    char expected_origin[320];
    expected_origin[0] = '\0';
    char who[256] = "this computer";

    if (is_direct_req) {
        snprintf(expected_origin, sizeof(expected_origin), "http://%s", host_hdr);
    } else if (local) {
        uint16_t bound_port = host->http ? tailhttp_port(host->http) : host->cfg.port;
        snprintf(expected_origin, sizeof(expected_origin), "http://127.0.0.1:%u",
                 (unsigned)bound_port);
    } else {
        char caller_ip[64] = {0};
        uint16_t bound_port = host->http ? tailhttp_port(host->http) : host->cfg.port;
        if (via_public) {
            pthread_mutex_lock(&host->mu);
            bound_port = host->public_port;
            pthread_mutex_unlock(&host->mu);
        }
        if (!is_loopback_ip(req->peer_ip) ||
            !tr_tailscale_is_trusted_loopback_proxy(req->peer_ip, req->peer_port, bound_port) ||
            !extract_xff_last_ip(req, caller_ip, sizeof(caller_ip))) {
            tailhttp_send_error(conn, 403, "Private connection required.", NULL, false);
            return;
        }
        bool allowed = false;
        char ts_authority[320] = "";
        pthread_mutex_lock(&host->mu);
        if (via_public) {
            if (host->ts.dns[0])
                snprintf(ts_authority, sizeof(ts_authority), "%s:%u", host->ts.dns,
                         (unsigned)TR_PUBLIC_HTTPS_PORT);
        } else if (strncmp(host->ts.url, "https://", 8) == 0) {
            snprintf(ts_authority, sizeof(ts_authority), "%s", host->ts.url + 8);
        }
        pthread_mutex_unlock(&host->mu);
        if (ts_authority[0] && strcmp(host_hdr, ts_authority) == 0 && is_tailnet_ip(caller_ip)) {
            snprintf(expected_origin, sizeof(expected_origin), "https://%.300s", ts_authority);
            allowed = true;
        }
        if (!allowed) {
            tailhttp_send_error(conn, 403, "Unknown host.", NULL, false);
            return;
        }
        const char *login = tailhttp_header(req, "Tailscale-User-Login");
        if (!login_is_allowed(host, login)) {
            send_stranger_refusal(conn, req, login);
            return;
        }
        snprintf(who, sizeof(who), "%s", login && login[0] ? login : "a tailnet device");
    }

    /* Enforce Origin match on state-changing API requests */
    if (strcmp(req->method, "POST") == 0 || strcmp(req->method, "DELETE") == 0 ||
        strcmp(req->method, "PUT") == 0 || strcmp(req->method, "PATCH") == 0) {
        const char *origin = tailhttp_header(req, "Origin");
        if (!tailhttp_origin_matches(origin, expected_origin)) {
            tailhttp_send_error(conn, 403, "Open this action from Meshlyn.", NULL, false);
            return;
        }
    }

    /* Direct Network authentication */
    uint64_t direct_auth_gen = 0;
    bool direct_cookie_auth = false;
    bool clear_stale_cookie = false;
    if (is_direct_req) {
        if (strcmp(req->method, "GET") == 0 &&
            (strncmp(req->path, "/T/", 3) == 0 || strncmp(req->path, "/t/", 3) == 0)) {
            const char *ptok = req->path + 3;
            if (ptok[0] && strchr(ptok, '/') == NULL) {
                int retry_after = auth_rate_limit_retry_after(host, req->peer_ip);
                if (retry_after > 0) {
                    auth_send_rate_limited(conn, retry_after, false);
                    return;
                }
                char cur_tok[65] = {0};
                pthread_mutex_lock(&host->mu);
                snprintf(cur_tok, sizeof(cur_tok), "%s", host->direct_token);
                pthread_mutex_unlock(&host->mu);
                if (tr_host_direct_token_matches(ptok, cur_tok)) {
                    auth_clear_failures(host, req->peer_ip);
                    char hdr[320];
                    snprintf(hdr, sizeof(hdr),
                             "Location: /\r\n"
                             "Cache-Control: no-store\r\n"
                             "Referrer-Policy: no-referrer\r\n"
                             "X-Frame-Options: DENY\r\n"
                             "Set-Cookie: tr_auth=%s; HttpOnly; SameSite=Lax; Path=/; Max-Age=31536000\r\n",
                             cur_tok);
                    tailhttp_send_bytes(conn, 302, "text/plain", "", 0, hdr);
                    return;
                }
                auth_record_failure(host, req->peer_ip);
                tailhttp_send_bytes(conn, 302, "text/plain", "", 0,
                                    "Location: /\r\nCache-Control: no-store\r\nX-Frame-Options: DENY\r\n");
                return;
            }
        }

        char qtok[128] = {0};
        if (strcmp(req->method, "GET") == 0 && strncmp(req->path, "/api/", 5) != 0 &&
            tailhttp_query_param(req, "token", qtok, sizeof(qtok)) && qtok[0]) {
            int retry_after = auth_rate_limit_retry_after(host, req->peer_ip);
            if (retry_after > 0) {
                auth_send_rate_limited(conn, retry_after, false);
                return;
            }
            char cur_tok[65] = {0};
            pthread_mutex_lock(&host->mu);
            snprintf(cur_tok, sizeof(cur_tok), "%s", host->direct_token);
            pthread_mutex_unlock(&host->mu);
            if (tr_host_direct_token_matches(qtok, cur_tok)) {
                auth_clear_failures(host, req->peer_ip);
                char cookie_hdr[256];
                snprintf(cookie_hdr, sizeof(cookie_hdr),
                         "Cache-Control: no-store\r\n"
                         "Referrer-Policy: no-referrer\r\n"
                         "Set-Cookie: tr_auth=%s; HttpOnly; SameSite=Strict; Path=/; Max-Age=31536000\r\n",
                         cur_tok);
                tr_host_handle_index_html(host, conn, req, is_direct_req, true, cookie_hdr);
                return;
            }
            auth_record_failure(host, req->peer_ip);
        }

        if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/auth") == 0) {
            int retry_after = auth_rate_limit_retry_after(host, req->peer_ip);
            if (retry_after > 0) {
                auth_send_rate_limited(conn, retry_after, false);
                return;
            }
            tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
            const char *tok = tr_jv_str(tr_jv_get(body, "token"), "");
            char cur_tok[65] = {0};
            pthread_mutex_lock(&host->mu);
            snprintf(cur_tok, sizeof(cur_tok), "%s", host->direct_token);
            pthread_mutex_unlock(&host->mu);
            bool valid = tr_host_direct_token_matches(tok, cur_tok);
            tr_json_free(body);
            if (!valid) {
                auth_record_failure(host, req->peer_ip);
                tailhttp_send_error(conn, 401, "Invalid access token.", NULL, true);
                return;
            }
            auth_clear_failures(host, req->peer_ip);
            char cookie_hdr[256];
            snprintf(cookie_hdr, sizeof(cookie_hdr),
                     "Set-Cookie: tr_auth=%s; HttpOnly; SameSite=Strict; Path=/; Max-Age=31536000\r\n",
                     cur_tok);
            tailhttp_send_json(conn, 200, "{}", 2, cookie_hdr);
            return;
        }

        char cookie_val[128] = {0};
        if (tailhttp_cookie(req, "tr_auth", cookie_val, sizeof(cookie_val))) {
            int retry_after = auth_rate_limit_retry_after(host, req->peer_ip);
            if (retry_after > 0) {
                auth_send_rate_limited(conn, retry_after, false);
                return;
            }
            char cur_tok[65] = {0};
            uint64_t gen = 0;
            pthread_mutex_lock(&host->mu);
            snprintf(cur_tok, sizeof(cur_tok), "%s", host->direct_token);
            gen = host->direct_auth_gen;
            pthread_mutex_unlock(&host->mu);
            if (cur_tok[0] && tailhttp_const_time_eq(cookie_val, cur_tok)) {
                direct_cookie_auth = true;
                direct_auth_gen = gen;
            } else {
                auth_record_failure(host, req->peer_ip);
                retry_after = auth_rate_limit_retry_after(host, req->peer_ip);
                if (retry_after > 0) {
                    auth_send_rate_limited(conn, retry_after, true);
                    return;
                }
                clear_stale_cookie = true;
            }
        }

        if (strncmp(req->path, "/api/", 5) == 0 && !direct_cookie_auth) {
            if (clear_stale_cookie) {
                static const char unauth[] = "{\"error\":\"Authentication required.\",\"authRequired\":true}";
                tailhttp_send_json(conn, 401, unauth, sizeof(unauth) - 1, TR_CLEAR_AUTH_COOKIE_HDR);
            } else {
                tailhttp_send_error(conn, 401, "Authentication required.", NULL, true);
            }
            return;
        }
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/unlock") == 0) {
        tr_host_handle_unlock(host, conn, req);
        return;
    }

    /* API Routes */
    if (strcmp(req->path, "/api/public") == 0 || strncmp(req->path, "/api/public/", 12) == 0) {
        handle_public_controls(host, conn, req, is_direct_req, who);
        return;
    }
    if (strcmp(req->path, "/api/terminal") == 0 || strncmp(req->path, "/api/terminal/", 14) == 0) {
        handle_terminal(host, conn, req, is_direct_req, expected_origin, who, NULL, NULL);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/device") == 0) {
        tr_host_handle_device(host, conn, req, is_direct_req);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/status") == 0) {
        tr_host_handle_status(host, conn, req, is_direct_req);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/peers") == 0) {
        if (is_direct_req) {
            tailhttp_send_error(conn, 403, "Tailnet access required.", NULL, false);
            return;
        }
        tr_host_handle_peers(host, conn, req);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/update/install") == 0) {
        tr_host_handle_update_install(host, conn);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/wake") == 0) {
        tr_host_handle_wake(host, conn, req, is_direct_req, local);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/direct") == 0) {
        if (!local || is_direct_req) {
            tailhttp_send_error(conn, 403, "Local access required.", NULL, false);
            return;
        }
        handle_direct_control(host, conn, req);
        return;
    }

    if ((strcmp(req->method, "GET") == 0 || strcmp(req->method, "POST") == 0) &&
        strcmp(req->path, "/api/control-state") == 0) {
        tr_host_handle_control_state(host, conn, req, is_direct_req);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/offer") == 0) {
        tr_host_handle_offer(host, conn, req, is_direct_req, direct_auth_gen);
        return;
    }

    if (strncmp(req->path, "/api/sessions/", 14) == 0) {
        tr_host_handle_session_routes(host, conn, req, is_direct_req);
        return;
    }

    if (strcmp(req->path, "/api/displays") == 0 || strncmp(req->path, "/api/displays/", 14) == 0) {
        tr_host_handle_displays(host, conn, req);
        return;
    }

    if (strcmp(req->path, "/api/drop-target") == 0) {
        tr_host_handle_drop_target(host, conn, req);
        return;
    }

    if (strcmp(req->path, "/api/clipboard") == 0) {
        bool writing = strcmp(req->method, "POST") == 0;
        if (writing) tr_transfer_clipboard_begin(host->transfer);
        tr_host_handle_clipboard(host, conn, req);
        if (writing) tr_transfer_clipboard_suppress(host->transfer);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/files/upload") == 0) {
        tr_host_handle_upload(host, conn, req);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/files/download") == 0) {
        tr_transfer_download(host->transfer, conn, req);
        return;
    }

    if (strncmp(req->path, "/api/", 5) == 0) {
        tailhttp_send_error(conn, 404, "Endpoint not implemented", NULL, false);
        return;
    }

    /* SPA entry points & static web/ assets */
    if (strcmp(req->path, "/") == 0 || strcmp(req->path, "/index.html") == 0 ||
        strncmp(req->path, "/display/", 9) == 0) {
        bool allow_inline = !is_direct_req || direct_cookie_auth;
        const char *extra = clear_stale_cookie
            ? "Cache-Control: no-store\r\n" TR_CLEAR_AUTH_COOKIE_HDR
            : NULL;
        tr_host_handle_index_html(host, conn, req, is_direct_req, allow_inline, extra);
        return;
    }

    bool terminal_page = strcmp(req->path, "/terminal") == 0;
    tailhttp_serve_static(conn, host->web_dir, terminal_page ? "/terminal.html" : req->path);
}

static void host_on_request(tailhttp_conn_t *conn, const tailhttp_req_t *req, void *userdata) {
    tr_host_t *host = (tr_host_t *)userdata;
    host_handle_request(host, conn, req, host->cfg.direct_mode, false);
}

static void host_on_direct_request(tailhttp_conn_t *conn, const tailhttp_req_t *req, void *userdata) {
    tr_host_t *host = (tr_host_t *)userdata;
    host_handle_request(host, conn, req, true, false);
}

/* Funnel sends strangers here; tailnet devices using the same link arrive too,
 * with their identity, and are treated as on the private link. */
static void host_on_public_request(tailhttp_conn_t *conn, const tailhttp_req_t *req,
                                   void *userdata) {
    tr_host_t *host = (tr_host_t *)userdata;
    if (tailhttp_header(req, "Tailscale-Funnel-Request") != NULL)
        handle_public_request(host, conn, req);
    else
        host_handle_request(host, conn, req, false, true);
}

/* From a stranger, the only body worth reading is the short sign-in one. The
 * rest are left unread, which closes the connection after the answer. */
static bool host_public_is_streaming(const tailhttp_req_t *req, void *userdata) {
    if (tailhttp_header(req, "Tailscale-Funnel-Request") == NULL)
        return host_is_streaming(req, userdata);
    return !(strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/signin") == 0 &&
             !req->chunked && req->content_length <= 256);
}

/* A listener of its own, so that a flood from outside cannot use up the
 * connections of the private link. */
tailhttp_server_t *tr_host_start_public_listener(tr_host_t *host, uint16_t port) {
    tailhttp_config_t pcfg;
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.bind_addr = "127.0.0.1";
    pcfg.port = port;
    pcfg.on_request = host_on_public_request;
    pcfg.is_streaming = host_public_is_streaming;
    pcfg.userdata = host;
    tailhttp_server_t *srv = tailhttp_create(&pcfg);
    if (srv && tailhttp_start(srv) == 0) return srv;
    if (srv) tailhttp_destroy(srv);
    return NULL;
}

int tr_host_start_http(tr_host_t *host) {
    tailhttp_config_t hcfg;
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.bind_addr = host->cfg.direct_mode ? "0.0.0.0" : "127.0.0.1";
    hcfg.port = host->cfg.port;
    hcfg.on_request = host_on_request;
    hcfg.is_streaming = host_is_streaming;
    hcfg.userdata = host;

    host->http = tailhttp_create(&hcfg);
    if (!host->http || tailhttp_start(host->http) != 0) {
        return -1;
    }
    return 0;
}
