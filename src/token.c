// The sign-in a player on another PC asks for: a five-minute token OpenBao signs for this PC
// (audience shows), kept here until it's nearly spent. ix/auth-client asks for it as the machine,
// with the key the TPM keeps, as `romaine-auth home-token` does; in the one process that is a call,
// not an app started and waited on (ORD-737). A renewal's thread is joined, by the next renewal or
// at the run's end; the Rust let it go.
#include "internal.h"

// A request and the player's check both have to land inside the token's life.
enum : uint64_t { TOKEN_RENEW_BEFORE_SECONDS = 30 };
// Sign-in takes seconds, so an open stream replaces the token before a request has to wait for
// it. Two of the player's 30-second heartbeats land inside this margin.
enum : uint64_t { TOKEN_RENEW_AHEAD_SECONDS = 90 };

static uint64_t token_now(void) {
    int64_t ms = platform_unix_ms();
    return ms > 0 ? (uint64_t)ms / 1000 : 0;
}

void shows_remote_held_init(struct shows_remote_held *h) {
    *h = (struct shows_remote_held){.token = SHOWS_REMOTE_BUF};
    platform_mutex_init(&h->lock);
    atomic_init(&h->renewing, false);
}

void shows_remote_token_join(struct shows_remote_held *h) {
    if (h->renewal != nullptr) {
        platform_thread_join(h->renewal);
        h->renewal = nullptr;
    }
}

void shows_remote_held_drop(struct shows_remote_held *h) {
    shows_remote_token_join(h);
    platform_mutex_finish(&h->lock);
    buf_drop(&h->token);
}

void shows_remote_held_set(struct shows_remote_held *h, str token, uint64_t expires) {
    platform_mutex_lock(&h->lock);
    buf_clear(&h->token);
    buf_put(&h->token, token);
    h->expires = expires;
    h->has = true;
    platform_mutex_unlock(&h->lock);
}

enum status shows_remote_token_current(struct shows_remote_held *h, shows_remote_sign_in_fn *sign_in, void *ctx,
                                       struct buf *out, struct error *err) {
    platform_mutex_lock(&h->lock);
    if (h->has && token_now() + TOKEN_RENEW_BEFORE_SECONDS < h->expires) {
        buf_put(out, buf_str(&h->token));
        platform_mutex_unlock(&h->lock);
        return status_ok;
    }
    struct buf token = SHOWS_REMOTE_BUF;
    uint64_t expires = 0;
    if (sign_in(ctx, &token, &expires, err) != status_ok) {
        platform_mutex_unlock(&h->lock);
        buf_drop(&token);
        SHOWS_REMOTE_WARN("sign-in-failed", SHOWS_REMOTE_F("error", error_text(err)));
        return status_failed;
    }
    char text[24];
    SHOWS_REMOTE_INFO("signed-in", SHOWS_REMOTE_F("expires", shows_remote_u64_text(expires, text)));
    buf_clear(&h->token);
    buf_put(&h->token, buf_str(&token));
    h->expires = expires;
    h->has = true;
    buf_put(out, buf_str(&token));
    platform_mutex_unlock(&h->lock);
    buf_drop(&token);
    return status_ok;
}

// A renewal's thread: what it renews and how.
struct renewal {
    struct shows_remote_held *held;
    shows_remote_sign_in_fn *sign_in;
    void *ctx;
};

static void renewal_run(void *arg) {
    struct renewal *r = arg;
    struct buf token = SHOWS_REMOTE_BUF;
    uint64_t expires = 0;
    struct error err;
    if (r->sign_in(r->ctx, &token, &expires, &err) == status_ok) {
        char text[24];
        SHOWS_REMOTE_INFO("signed-in", SHOWS_REMOTE_F("expires", shows_remote_u64_text(expires, text)));
        shows_remote_held_set(r->held, buf_str(&token), expires);
    } else {
        SHOWS_REMOTE_WARN("sign-in-failed", SHOWS_REMOTE_F("error", error_text(&err)));
    }
    buf_drop(&token);
    atomic_store(&r->held->renewing, false);
    ALLOC_DROP(alloc_heap(), r, 1);
}

// Requests keep using the held token while its replacement is fetched. A failure leaves it in
// place for the next heartbeat to retry, and current reports it if it runs out.
bool shows_remote_token_renewed_ahead(struct shows_remote_held *h, shows_remote_sign_in_fn *sign_in, void *ctx) {
    platform_mutex_lock(&h->lock);
    bool has = h->has;
    uint64_t expires = h->expires;
    platform_mutex_unlock(&h->lock);
    if (!has || token_now() + TOKEN_RENEW_AHEAD_SECONDS < expires || atomic_exchange(&h->renewing, true)) {
        return false;
    }
    // The last renewal has ended (renewing was false); its thread is joined before the next.
    shows_remote_token_join(h);
    struct renewal *r = ALLOC(alloc_heap(), struct renewal, 1);
    *r = (struct renewal){.held = h, .sign_in = sign_in, .ctx = ctx};
    struct error err;
    if (platform_thread_start(renewal_run, r, 0, "shows-sign-in", &h->renewal, &err) != status_ok) {
        h->renewal = nullptr;
        ALLOC_DROP(alloc_heap(), r, 1);
        SHOWS_REMOTE_WARN("sign-in-failed", SHOWS_REMOTE_F("error", error_text(&err)));
        atomic_store(&h->renewing, false);
        return false;
    }
    return true;
}

// ---- OpenBao, through ix/auth-client

enum status shows_remote_token_signed(enum status st, const struct authclient_credentials *c,
                                      const struct authclient_error *e, struct buf *token, uint64_t *expires,
                                      struct error *err) {
    if (st != status_ok) {
        str why = authclient_error_text(e);
        error_set(err, "could not sign in to OpenBao: %.*s", (int)why.len, why.ptr);
        return status_failed;
    }
    if (c->token.len == 0 || c->expires_at <= 0) {
        error_set(err, "OpenBao gave no token");
        return status_failed;
    }
    buf_put(token, buf_str(&c->token));
    *expires = (uint64_t)c->expires_at;
    return status_ok;
}

enum status shows_remote_token_requested(void *ctx, struct buf *token, uint64_t *expires, struct error *err) {
    (void)ctx;
    struct authclient_credentials c;
    struct authclient_error e;
    enum status st = authclient_home_token(nullptr, STR("shows"), &c, &e);
    st = shows_remote_token_signed(st, &c, &e, token, expires, err);
    authclient_credentials_drop(&c);
    return st;
}

shows_remote_sign_in_fn *shows_remote_sign_in = shows_remote_token_requested;

// ---- the process's one token

static struct shows_remote_held token_held;
static bool token_held_ready;
static struct platform_mutex token_once = PLATFORM_MUTEX_INIT;

// The held token, made on first use, from whichever thread asks first (discovery probes PCs at
// once).
static struct shows_remote_held *token_the_held(void) {
    platform_mutex_lock(&token_once);
    if (!token_held_ready) {
        shows_remote_held_init(&token_held);
        token_held_ready = true;
    }
    platform_mutex_unlock(&token_once);
    return &token_held;
}

enum status shows_remote_token_source(void *ctx, struct buf *token, struct error *err) {
    (void)ctx;
    return shows_remote_token_current(token_the_held(), shows_remote_sign_in, nullptr, token, err);
}

void shows_remote_token_renew_ahead(void) {
    (void)shows_remote_token_renewed_ahead(token_the_held(), shows_remote_sign_in, nullptr);
}

void shows_remote_token_finish(void) {
    platform_mutex_lock(&token_once);
    if (token_held_ready) {
        shows_remote_held_drop(&token_held);
        token_held_ready = false;
    }
    platform_mutex_unlock(&token_once);
}
