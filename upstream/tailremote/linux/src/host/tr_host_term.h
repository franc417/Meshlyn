#pragma once

#include "tailhttp/tailhttp.h"

/* Terminal-only access: shells on this computer, carried to the viewer over a
 * WebSocket. A shell keeps running when its screen disconnects (a phone locking,
 * a network change), and the next attach replays what was missed. */
typedef struct tr_terminals tr_terminals_t;

tr_terminals_t *tr_terminals_create(void);
/* Ends every shell. Call before the HTTP server stops. */
void tr_terminals_shutdown(tr_terminals_t *t);
/* Call only after the HTTP server has stopped. */
void tr_terminals_destroy(tr_terminals_t *t);

/* The three routes. The caller has already authorised the request (and, for
 * attach, checked its Origin); `who` names the person for the log. */
void tr_terminals_attach(tr_terminals_t *t, tailhttp_conn_t *conn,
                         const tailhttp_req_t *req, const char *who);
void tr_terminals_list(tr_terminals_t *t, tailhttp_conn_t *conn);
void tr_terminals_kill(tr_terminals_t *t, tailhttp_conn_t *conn, const char *id,
                       const char *who);
