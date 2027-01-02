#pragma once

#include "../tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Sign-in for a browser that reaches Meshlyn through Tailscale Funnel. Such a
 * browser has no Tailscale identity, so the owner asks for a one-time code on a
 * device that has one and types it into the browser. Anonymous visitors can only
 * guess at a code; they cannot make anything appear on the owner's screens.
 * Everything is kept in memory: a restart signs every browser out. */

#define TR_PUBLIC_HTTPS_PORT 8443 /* one of the ports Funnel allows */
#define TR_PUBLIC_LOCAL_PORT 7465 /* Funnel forwards to this loopback port */
#define TR_PUBLIC_COOKIE "__Host-meshlyn"
#define TR_PUBLIC_CODE_CHARS 8 /* from 32 symbols: 40 bits */
#define TR_PUBLIC_CODE_TTL_MS (3ULL * 60 * 1000)
#define TR_PUBLIC_SESSION_TTL_MS (12ULL * 60 * 60 * 1000)
#define TR_PUBLIC_MAX_SESSIONS 8
#define TR_PUBLIC_TOKEN_CHARS 64

typedef struct tr_public tr_public_t;

tr_public_t *tr_public_create(void);
void tr_public_destroy(tr_public_t *p);

/* Writes a fresh "XXXX-XXXX". It replaces any code given out before. */
bool tr_public_new_code(tr_public_t *p, uint64_t now_ms, char out[TR_PUBLIC_CODE_CHARS + 2]);

/* Uses up the code and starts a session. False for a wrong, used or expired one.
 * Case, spaces and dashes in what was typed do not matter. */
bool tr_public_redeem(tr_public_t *p, const char *typed, const char *ip, const char *agent,
                      uint64_t now_ms, char token[TR_PUBLIC_TOKEN_CHARS + 1]);

/* The session a cookie belongs to, or 0. `left_ms` may be NULL. */
uint32_t tr_public_session_for(tr_public_t *p, const char *token, uint64_t now_ms,
                               uint64_t *left_ms);
bool tr_public_session_live(tr_public_t *p, uint32_t id, uint64_t now_ms);
bool tr_public_end(tr_public_t *p, uint32_t id);
/* Ends every session and withdraws the unused code. */
void tr_public_end_all(tr_public_t *p);

/* Writes "sessions": [{"id","ip","agent","ageSec","leftSec"}] into an object. */
void tr_public_list(tr_public_t *p, tr_jb_t *jb, uint64_t now_ms);
