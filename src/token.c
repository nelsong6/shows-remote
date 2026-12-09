// The sign-in a player on another PC asks for: a five-minute token OpenBao signs for this PC, saved
// by `romaine-auth home-token` and kept here until it's nearly spent. The TPM key stays with
// romaine-auth; this app never touches it.
//
// romaine-auth is a role of the world, started by the role call. A role's output is never
// captured (it has a log), so its words go to a log file of the request's own, read as the Rust
// read its stderr. A renewal's thread is joined, by the next renewal or at the run's end; the Rust
// let it go.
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

enum status shows_remote_token_parsed(str saved, struct buf *token, uint64_t *expires, struct error *err) {
    struct shows_remote_json j;
    struct error e;
    if (shows_remote_json_parse(saved, &j, &e) != status_ok) {
        error_set(err, "romaine-auth saved no token: %.*s", (int)error_text(&e).len, error_text(&e).ptr);
        return status_failed;
    }
    yyjson_val *root = shows_remote_json_root(&j);
    yyjson_val *at = shows_remote_get(root, "expires_at");
    str text;
    bool ok = shows_remote_str(shows_remote_get(root, "token"), &text) && text.len > 0 && at != nullptr &&
              yyjson_is_uint(at);
    if (ok) {
        buf_put(token, text);
        *expires = yyjson_get_uint(at);
    }
    shows_remote_json_drop(&j);
    if (!ok) {
        error_set(err, "romaine-auth saved no token");
        return status_failed;
    }
    return status_ok;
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

// ---- romaine-auth

static atomic_uint_fast64_t token_next_file;

static str token_trimmed(str s) {
    size_t start = 0, end = s.len;
    while (start < end && (s.ptr[start] == ' ' || s.ptr[start] == '\t' || s.ptr[start] == '\r' ||
                           s.ptr[start] == '\n')) {
        start++;
    }
    while (end > start && (s.ptr[end - 1] == ' ' || s.ptr[end - 1] == '\t' || s.ptr[end - 1] == '\r' ||
                           s.ptr[end - 1] == '\n')) {
        end--;
    }
    return str_slice(s, start, end - start);
}

// Runs the role and waits for its exit; *ok whether it exited 0.
STATUS static enum status token_run(const str *args, size_t count, str log_path, bool *ok, struct error *err) {
    struct platform_file log;
    if (platform_file_open(log_path, platform_open_create, &log, err) != status_ok) {
        return status_failed;
    }
    struct platform_queue *exits = platform_queue_new(alloc_heap(), sizeof(struct platform_input));
    struct platform_spawn spawn = {
        .run = platform_run_role,
        .role = STR("romaine-auth"),
        .args = args,
        .arg_count = count,
        .hidden = true,
        .log = &log,
    };
    struct platform_started started;
    enum status result = platform_process_start(1, &spawn, exits, &started, err);
    platform_file_close(&log);
    if (result == status_ok) {
        struct platform_input in;
        while (platform_queue_recv(exits, &in)) {
            bool done = in.kind == platform_input_exited && platform_input_exited_pid(&in) == started.pid;
            if (done) {
                struct platform_exit_status status = platform_input_exit_status(&in);
                *ok = status.kind == platform_exit_code && status.code == 0;
            }
            platform_input_free(&in);
            if (done) {
                break;
            }
        }
    }
    struct platform_input in;
    while (platform_queue_try_recv(exits, &in)) {
        platform_input_free(&in);
    }
    platform_queue_unref(exits);
    return result;
}

enum status shows_remote_token_requested(void *ctx, struct buf *token, uint64_t *expires, struct error *err) {
    (void)ctx;
    // romaine-auth is a role of the world: this build's ix.exe runs it. Outside a world there is
    // none, and the error says so.
    struct buf exe = SHOWS_REMOTE_BUF, file = SHOWS_REMOTE_BUF;
    struct error why;
    enum status found = platform_current_exe(&exe, &why);
    if (found == status_ok) {
        found = lang_self_command(STR("romaine-auth"), buf_str(&exe), &file, &why);
    }
    buf_drop(&exe);
    buf_drop(&file);
    if (found != status_ok) {
        error_set(err, "could not run romaine-auth: %.*s", (int)error_text(&why).len, error_text(&why).ptr);
        return status_failed;
    }
    struct buf dir = SHOWS_REMOTE_BUF, name = SHOWS_REMOTE_BUF, out = SHOWS_REMOTE_BUF, log = SHOWS_REMOTE_BUF;
    platform_temp_dir(&dir);
    uint64_t n = atomic_fetch_add(&token_next_file, 1);
    buf_format(&name, "shows-remote-token-%u-%llu.json", (unsigned)platform_process_id(), (unsigned long long)n);
    platform_path_join(&out, buf_str(&dir), buf_str(&name));
    buf_clear(&name);
    buf_format(&name, "shows-remote-token-%u-%llu.log", (unsigned)platform_process_id(), (unsigned long long)n);
    platform_path_join(&log, buf_str(&dir), buf_str(&name));
    const str args[] = {STR("home-token"), STR("--role"), STR("shows"), STR("--out"), buf_str(&out)};
    bool ok = false;
    struct error run_err;
    enum status result = status_ok;
    if (token_run(args, sizeof args / sizeof args[0], buf_str(&log), &ok, &run_err) != status_ok) {
        error_set(err, "could not run romaine-auth: %.*s", (int)error_text(&run_err).len, error_text(&run_err).ptr);
        result = status_failed;
    }
    struct buf saved = SHOWS_REMOTE_BUF, said = SHOWS_REMOTE_BUF;
    struct error read_err, ignored;
    bool has_saved = result == status_ok && platform_file_read(buf_str(&out), &saved, &read_err) == status_ok;
    (void)platform_file_remove(buf_str(&out), &ignored);
    if (result == status_ok) {
        (void)platform_file_read(buf_str(&log), &said, &ignored);
    }
    (void)platform_file_remove(buf_str(&log), &ignored);
    if (result == status_ok && !ok) {
        str reason = token_trimmed(buf_str(&said));
        error_set(err, "could not sign in to OpenBao: %.*s", (int)reason.len, reason.ptr);
        result = status_failed;
    } else if (result == status_ok && !has_saved) {
        error_set(err, "romaine-auth saved no token: %.*s", (int)error_text(&read_err).len, error_text(&read_err).ptr);
        result = status_failed;
    } else if (result == status_ok) {
        result = shows_remote_token_parsed(buf_str(&saved), token, expires, err);
    }
    buf_drop(&saved);
    buf_drop(&said);
    buf_drop(&dir);
    buf_drop(&name);
    buf_drop(&out);
    buf_drop(&log);
    return result;
}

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
    return shows_remote_token_current(token_the_held(), shows_remote_token_requested, nullptr, token, err);
}

void shows_remote_token_renew_ahead(void) {
    (void)shows_remote_token_renewed_ahead(token_the_held(), shows_remote_token_requested, nullptr);
}

void shows_remote_token_finish(void) {
    platform_mutex_lock(&token_once);
    if (token_held_ready) {
        shows_remote_held_drop(&token_held);
        token_held_ready = false;
    }
    platform_mutex_unlock(&token_once);
}
