// One connection to a player: a worker thread runs commands in order, and a second thread follows
// the player's status stream once something asks to watch. What comes back reaches the session's
// events as frames. A closed session cancels its client's requests (shows-control's cancel) and
// joins both threads; the Rust left them to end on their own.
#include "internal.h"

#include <stdatomic.h>

#include <retry.h>

bool shows_remote_valid_host(str host) {
    if (host.len == 0 || host.len > 253) {
        return false;
    }
    for (size_t i = 0; i < host.len; i++) {
        char c = host.ptr[i];
        bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!alnum && (i == 0 || (c != '-' && c != '.'))) {
            return false;
        }
    }
    return true;
}

// A string's text, or "-".
static str dash_text(yyjson_val *v) {
    str s;
    return shows_remote_str(v, &s) ? s : STR("-");
}

void shows_remote_playback_state(yyjson_val *status, struct buf *out) {
    uint64_t pos = shows_remote_u64_or(shows_remote_get(status, "round_pos"), 0);
    yyjson_val *entry = shows_remote_at(shows_remote_get(status, "round"), (size_t)pos);
    str phase = dash_text(shows_remote_get(status, "phase"));
    buf_format(out, "phase=%.*s paused=", (int)phase.len, phase.ptr);
    shows_remote_display(shows_remote_get(shows_remote_get(status, "playback"), "paused"), out);
    str show = dash_text(shows_remote_get(entry, "show_name"));
    str episode = dash_text(shows_remote_get(entry, "episode_id"));
    buf_format(out, " pos=%llu show=%.*s episode=%.*s fullscreen=", (unsigned long long)pos, (int)show.len,
               show.ptr, (int)episode.len, episode.ptr);
    shows_remote_display(shows_remote_get(status, "window_fullscreen"), out);
    buf_put(out, STR(" alerts="));
    yyjson_val *alerts = shows_remote_get(status, "alerts");
    bool first = true;
    for (size_t i = 0; i < shows_remote_len(alerts); i++) {
        str message;
        if (shows_remote_str(shows_remote_get(shows_remote_at(alerts, i), "message"), &message)) {
            if (!first) {
                buf_put(out, STR("; "));
            }
            buf_put(out, message);
            first = false;
        }
    }
}

void shows_remote_reply_summary(yyjson_val *value, struct buf *out) {
    str message;
    if (shows_remote_get(value, "phase") != nullptr) {
        shows_remote_playback_state(value, out);
    } else if (shows_remote_str(shows_remote_get(value, "message"), &message)) {
        buf_put(out, message);
    } else if (value != nullptr && yyjson_is_arr(value)) {
        buf_format(out, "%zu entries", yyjson_arr_size(value));
    } else {
        buf_put(out, STR("accepted"));
    }
}

// The Rust's Debug of a string: quoted, with its escapes.
static void debug_quote(str s, struct buf *out) {
    buf_put_byte(out, '"');
    for (size_t i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        switch (c) {
        case '"': buf_put(out, STR("\\\"")); continue;
        case '\\': buf_put(out, STR("\\\\")); continue;
        case '\n': buf_put(out, STR("\\n")); continue;
        case '\r': buf_put(out, STR("\\r")); continue;
        case '\t': buf_put(out, STR("\\t")); continue;
        case '\0': buf_put(out, STR("\\0")); continue;
        default: break;
        }
        if (c < 0x20 || c == 0x7f) {
            buf_format(out, "\\u{%x}", (unsigned)c);
            continue;
        }
        buf_put_byte(out, (char)c);
    }
    buf_put_byte(out, '"');
}

void shows_remote_command_label(const struct shows_control_command *c, struct buf *out) {
    static const char *const names[] = {
        [SHOWS_CONTROL_STATUS] = "Status",       [SHOWS_CONTROL_QUEUE] = "Queue",
        [SHOWS_CONTROL_WATCH] = "Watch",         [SHOWS_CONTROL_PREVIEW] = "Preview",
        [SHOWS_CONTROL_PLAY] = "Play",           [SHOWS_CONTROL_PAUSE] = "Pause",
        [SHOWS_CONTROL_SKIP] = "Skip",           [SHOWS_CONTROL_PREVIOUS] = "Previous",
        [SHOWS_CONTROL_DEFER] = "Defer",         [SHOWS_CONTROL_SEEK] = "Seek",
        [SHOWS_CONTROL_VOLUME] = "Volume",       [SHOWS_CONTROL_FULLSCREEN] = "Fullscreen",
        [SHOWS_CONTROL_PLAY_SHOW] = "PlayShow",  [SHOWS_CONTROL_SELECT_PLAYLIST] = "SelectPlaylist",
    };
    buf_put(out, str_from(names[c->action]));
    char number[32];
    if (c->action == SHOWS_CONTROL_SEEK) {
        buf_format(out, " { seconds: %.*s }", (int)decl_format_f64(c->number, number, sizeof number), number);
    } else if (c->action == SHOWS_CONTROL_VOLUME) {
        buf_format(out, " { level: %.*s }", (int)decl_format_f64(c->number, number, sizeof number), number);
    } else if (c->action == SHOWS_CONTROL_PLAY_SHOW) {
        buf_put(out, STR(" { show_id: "));
        debug_quote(buf_str(&c->text), out);
        buf_put(out, STR(" }"));
    } else if (c->action == SHOWS_CONTROL_SELECT_PLAYLIST) {
        buf_put(out, STR(" { playlist: "));
        debug_quote(buf_str(&c->text), out);
        buf_put(out, STR(" }"));
    }
}

struct shows_control_command shows_remote_command(enum shows_control_action action, double number, str text) {
    struct shows_control_command c = {.action = action, .number = number, .text = SHOWS_REMOTE_BUF};
    buf_put(&c.text, text);
    return c;
}

void shows_remote_command_copy(const struct shows_control_command *from, struct shows_control_command *to) {
    *to = shows_remote_command(from->action, from->number, buf_str(&from->text));
}

// ---- Replies

void shows_remote_replies_init(struct shows_remote_replies *r, str target) {
    *r = (struct shows_remote_replies){.target = SHOWS_REMOTE_BUF, .preview_error = SHOWS_REMOTE_BUF};
    buf_put(&r->target, target);
}

void shows_remote_replies_drop(struct shows_remote_replies *r) {
    buf_drop(&r->target);
    buf_drop(&r->preview_error);
}

bool shows_remote_preview_changed(struct shows_remote_replies *r, bool ok, str error) {
    bool changed = !r->has_preview || r->preview_ok != ok || (!ok && !str_eq(buf_str(&r->preview_error), error));
    r->has_preview = true;
    r->preview_ok = ok;
    buf_clear(&r->preview_error);
    if (!ok) {
        buf_put(&r->preview_error, error);
    }
    return changed;
}

void shows_remote_replies_logged(struct shows_remote_replies *r, uint64_t id, const struct shows_control_command *c,
                                 uint64_t began_ms, bool ok, str text) {
    if (c->action == SHOWS_CONTROL_PREVIEW && !shows_remote_preview_changed(r, ok, text)) {
        return;
    }
    struct buf label = SHOWS_REMOTE_BUF, value = SHOWS_REMOTE_BUF;
    shows_remote_command_label(c, &label);
    char id_text[24], ms_text[24];
    str ms = shows_remote_u64_text(platform_timer_ms() - began_ms, ms_text);
    if (ok) {
        struct shows_remote_json j;
        struct error err;
        if (shows_remote_json_parse(text, &j, &err) == status_ok) {
            shows_remote_reply_summary(shows_remote_json_root(&j), &value);
            shows_remote_json_drop(&j);
        } else {
            buf_put(&value, STR("accepted"));
        }
        SHOWS_REMOTE_INFO("reply", SHOWS_REMOTE_F("target", buf_str(&r->target)),
                          SHOWS_REMOTE_F("id", shows_remote_u64_text(id, id_text)),
                          SHOWS_REMOTE_F("command", buf_str(&label)), SHOWS_REMOTE_F("ms", ms),
                          SHOWS_REMOTE_F("result", buf_str(&value)));
    } else {
        SHOWS_REMOTE_WARN("rejected", SHOWS_REMOTE_F("target", buf_str(&r->target)),
                          SHOWS_REMOTE_F("id", shows_remote_u64_text(id, id_text)),
                          SHOWS_REMOTE_F("command", buf_str(&label)), SHOWS_REMOTE_F("ms", ms),
                          SHOWS_REMOTE_F("error", text));
    }
    buf_drop(&label);
    buf_drop(&value);
}

// ---- The session

// A request for the worker; stop ends it.
struct request {
    struct shows_control_command command;
    uint64_t id;
    bool stop;
};

// A request sent and not yet answered.
struct waiting {
    struct shows_control_command command;
    uint64_t id;
    uint64_t began;
};

struct shows_remote_session {
    struct shows_control_client client;
    struct buf target;
    struct platform_mutex lock; // waiting
    struct waiting *waiting;
    size_t waiting_len, waiting_cap;
    struct platform_queue *requests; // struct request
    struct platform_queue *events;   // struct shows_control_frame
    struct retry_ready *heard;       // told after each frame on events: a call's wait for its answer (ix/retry)
    struct platform_thread *worker;
    struct platform_thread *watcher; // the worker's, read once it is joined
    uint64_t next_id;
    atomic_bool closing;
    bool local;
};

static void frame_send(struct shows_remote_session *s, enum shows_control_frame_kind kind, uint64_t id, bool ok,
                       str text) {
    struct shows_control_frame f = {.kind = kind, .id = id, .ok = ok, .text = SHOWS_REMOTE_BUF};
    buf_put(&f.text, text);
    if (!platform_queue_send(s->events, &f)) {
        shows_control_frame_drop(&f);
    }
    retry_ready_tell(s->heard);
}

static void waiting_push(struct shows_remote_session *s, uint64_t id, const struct shows_control_command *c) {
    platform_mutex_lock(&s->lock);
    if (s->waiting_len == s->waiting_cap) {
        size_t cap = s->waiting_cap != 0 ? s->waiting_cap * 2 : 8;
        struct waiting *items = ALLOC(alloc_heap(), struct waiting, cap);
        for (size_t i = 0; i < s->waiting_len; i++) {
            items[i] = s->waiting[i];
        }
        if (s->waiting != nullptr) {
            ALLOC_DROP(alloc_heap(), s->waiting, s->waiting_cap);
        }
        s->waiting = items;
        s->waiting_cap = cap;
    }
    struct waiting *w = &s->waiting[s->waiting_len++];
    shows_remote_command_copy(c, &w->command);
    w->id = id;
    w->began = platform_timer_ms();
    platform_mutex_unlock(&s->lock);
}

// Takes the waiting request id out into *out; false when there is none.
static bool waiting_take(struct shows_remote_session *s, uint64_t id, struct waiting *out) {
    platform_mutex_lock(&s->lock);
    bool found = false;
    for (size_t i = 0; i < s->waiting_len; i++) {
        if (s->waiting[i].id == id) {
            *out = s->waiting[i];
            for (size_t k = i + 1; k < s->waiting_len; k++) {
                s->waiting[k - 1] = s->waiting[k];
            }
            s->waiting_len--;
            found = true;
            break;
        }
    }
    platform_mutex_unlock(&s->lock);
    return found;
}

// ---- following the status stream

struct watch_state {
    struct shows_remote_session *session;
    struct buf state;
};

STATUS static enum status watch_frame(void *ctx, const struct shows_control_frame *f, struct error *err) {
    (void)err;
    struct watch_state *w = ctx;
    struct shows_remote_session *s = w->session;
    if (!s->local) {
        shows_remote_token_renew_ahead();
    }
    if (f->kind == SHOWS_CONTROL_FRAME_STATUS) {
        struct shows_remote_json j;
        struct error e;
        if (shows_remote_json_parse(buf_str(&f->text), &j, &e) == status_ok) {
            struct buf now = SHOWS_REMOTE_BUF;
            shows_remote_playback_state(shows_remote_json_root(&j), &now);
            if (!str_eq(buf_str(&now), buf_str(&w->state))) {
                SHOWS_REMOTE_INFO("status", SHOWS_REMOTE_F("target", buf_str(&s->target)),
                                  SHOWS_REMOTE_F("state", buf_str(&now)));
                buf_clear(&w->state);
                buf_put(&w->state, buf_str(&now));
            }
            buf_drop(&now);
            shows_remote_json_drop(&j);
        }
    }
    frame_send(s, f->kind, f->id, f->ok, buf_str(&f->text));
    return status_ok;
}

static void watch_run(void *arg) {
    struct shows_remote_session *s = arg;
    struct watch_state w = {.session = s, .state = SHOWS_REMOTE_BUF};
    struct error err;
    if (shows_control_watch(&s->client, watch_frame, &w, &err) != status_ok && !atomic_load(&s->closing)) {
        SHOWS_REMOTE_WARN("connection-lost", SHOWS_REMOTE_F("target", buf_str(&s->target)),
                          SHOWS_REMOTE_F("message", error_text(&err)));
        frame_send(s, SHOWS_CONTROL_FRAME_DISCONNECTED, 0, false, error_text(&err));
    }
    buf_drop(&w.state);
}

// ---- the worker

static void worker_run(void *arg) {
    struct shows_remote_session *s = arg;
    struct shows_remote_replies replies;
    shows_remote_replies_init(&replies, buf_str(&s->target));
    struct request r;
    while (platform_queue_recv(s->requests, &r)) {
        if (r.stop) {
            shows_control_command_drop(&r.command);
            break;
        }
        struct buf result = SHOWS_REMOTE_BUF;
        bool ok = true;
        if (r.command.action == SHOWS_CONTROL_WATCH) {
            struct error err;
            if (s->watcher != nullptr) {
                ok = false;
                buf_put(&result, STR("already watching"));
            } else if (platform_thread_start(watch_run, s, 0, "shows-watch", &s->watcher, &err) != status_ok) {
                s->watcher = nullptr;
                ok = false;
                buf_put(&result, error_text(&err));
            } else {
                buf_put(&result, STR("{\"message\":\"subscribed to the target's live status\"}"));
            }
        } else {
            struct error err;
            if (shows_control_execute(&s->client, &r.command, &result, &err) != status_ok) {
                ok = false;
                buf_clear(&result);
                buf_put(&result, error_text(&err));
            }
        }
        struct waiting w;
        char id_text[24];
        if (waiting_take(s, r.id, &w)) {
            if (!atomic_load(&s->closing)) {
                shows_remote_replies_logged(&replies, r.id, &w.command, w.began, ok, buf_str(&result));
            }
            shows_control_command_drop(&w.command);
        } else {
            SHOWS_REMOTE_WARN("unexpected-reply", SHOWS_REMOTE_F("target", buf_str(&s->target)),
                              SHOWS_REMOTE_F("id", shows_remote_u64_text(r.id, id_text)));
        }
        frame_send(s, SHOWS_CONTROL_FRAME_REPLY, r.id, ok, buf_str(&result));
        buf_drop(&result);
        shows_control_command_drop(&r.command);
    }
    shows_remote_replies_drop(&replies);
}

// ---- connecting

STATUS static enum status opened(str host, bool local, struct shows_control_client *client, struct buf *address,
                                 struct error *err) {
    if (local) {
        if (shows_control_control_addr(address, err) != status_ok) {
            return status_failed;
        }
        return shows_control_connect(client, err);
    }
    uint16_t port;
    if (shows_control_remote_port(&port, err) != status_ok) {
        return status_failed;
    }
    buf_format(address, "%.*s:%u", (int)host.len, host.ptr, (unsigned)port);
    return shows_control_connect_remote(buf_str(address), shows_remote_token_source, nullptr, client, err);
}

enum status shows_remote_session_connect(str host, bool local, struct shows_remote_session **out, struct error *err) {
    if (!shows_remote_valid_host(host)) {
        SHOWS_REMOTE_WARN("connect-refused", SHOWS_REMOTE_F("target", host));
        error_set(err, "target must be a computer hostname");
        return status_failed;
    }
    struct shows_control_client client;
    struct buf address = SHOWS_REMOTE_BUF;
    if (opened(host, local, &client, &address, err) != status_ok) {
        SHOWS_REMOTE_WARN("connect-failed", SHOWS_REMOTE_F("target", host), SHOWS_REMOTE_F("error", error_text(err)));
        buf_drop(&address);
        return status_failed;
    }
    SHOWS_REMOTE_INFO("connect", SHOWS_REMOTE_F("target", host), SHOWS_REMOTE_F("via", local ? STR("local") : STR("network")),
                      SHOWS_REMOTE_F("address", buf_str(&address)));
    buf_drop(&address);
    struct shows_remote_session *s = ALLOC(alloc_heap(), struct shows_remote_session, 1);
    *s = (struct shows_remote_session){
        .client = client,
        .target = SHOWS_REMOTE_BUF,
        .requests = platform_queue_new(alloc_heap(), sizeof(struct request)),
        .events = platform_queue_new(alloc_heap(), sizeof(struct shows_control_frame)),
        .heard = retry_ready_new(),
        .local = local,
    };
    atomic_init(&s->closing, false);
    buf_put(&s->target, host);
    platform_mutex_init(&s->lock);
    if (platform_thread_start(worker_run, s, 0, "shows-worker", &s->worker, err) != status_ok) {
        s->worker = nullptr;
        shows_remote_session_close(s);
        return status_failed;
    }
    *out = s;
    return status_ok;
}

enum status shows_remote_session_send(struct shows_remote_session *s, const struct shows_control_command *c,
                                      uint64_t *id, struct error *err) {
    if (shows_control_command_validate(c, err) != status_ok) {
        return status_failed;
    }
    *id = ++s->next_id;
    struct buf label = SHOWS_REMOTE_BUF;
    shows_remote_command_label(c, &label);
    char id_text[24];
    str id_str = shows_remote_u64_text(*id, id_text);
    if (c->action != SHOWS_CONTROL_PREVIEW) {
        SHOWS_REMOTE_INFO("send", SHOWS_REMOTE_F("target", buf_str(&s->target)), SHOWS_REMOTE_F("id", id_str),
                          SHOWS_REMOTE_F("command", buf_str(&label)));
    }
    waiting_push(s, *id, c);
    struct request r = {.id = *id};
    shows_remote_command_copy(c, &r.command);
    enum status result = status_ok;
    if (s->worker == nullptr || !platform_queue_send(s->requests, &r)) {
        shows_control_command_drop(&r.command);
        struct waiting w;
        if (waiting_take(s, *id, &w)) {
            shows_control_command_drop(&w.command);
        }
        error_set(err, "the connection to the player has closed");
        SHOWS_REMOTE_WARN("send-failed", SHOWS_REMOTE_F("target", buf_str(&s->target)), SHOWS_REMOTE_F("id", id_str),
                          SHOWS_REMOTE_F("command", buf_str(&label)), SHOWS_REMOTE_F("error", error_text(err)));
        result = status_failed;
    }
    buf_drop(&label);
    return result;
}

bool shows_remote_session_try_recv(struct shows_remote_session *s, struct shows_control_frame *out) {
    return platform_queue_try_recv(s->events, out);
}

// What a call waits for on the session's events: its own answer, or the connection's end. Each frame
// taken meanwhile that is neither is dropped.
struct answer_wait {
    struct shows_remote_session *s;
    uint64_t id;
    struct buf *out;
    struct error *err;
    enum status result;
};

static bool answer_heard(void *context) {
    struct answer_wait *w = context;
    struct shows_control_frame f;
    while (platform_queue_try_recv(w->s->events, &f)) {
        bool done = false;
        if (f.kind == SHOWS_CONTROL_FRAME_REPLY && f.id == w->id) {
            done = true;
            if (f.ok) {
                buf_put(w->out, buf_str(&f.text));
            } else {
                error_set(w->err, "%.*s", (int)f.text.len, f.text.ptr);
                w->result = status_failed;
            }
        } else if (f.kind == SHOWS_CONTROL_FRAME_DISCONNECTED) {
            done = true;
            error_set(w->err, "%.*s", (int)f.text.len, f.text.ptr);
            w->result = status_failed;
        }
        shows_control_frame_drop(&f);
        if (done) {
            return true;
        }
    }
    return false;
}

enum status shows_remote_session_call(struct shows_remote_session *s, const struct shows_control_command *c,
                                      struct buf *out, struct error *err) {
    uint64_t id;
    if (shows_remote_session_send(s, c, &id, err) != status_ok) {
        return status_failed;
    }
    struct answer_wait w = {.s = s, .id = id, .out = out, .err = err, .result = status_ok};
    struct error late; // the time-out is said below in its own words
    if (retry_ready_wait(s->heard, STR("the player's answer"), SHOWS_REMOTE_REQUEST_TIMEOUT_MS, nullptr, answer_heard,
                         &w, &late) == status_ok) {
        return w.result;
    }
    char id_text[24];
    SHOWS_REMOTE_WARN("timeout", SHOWS_REMOTE_F("target", buf_str(&s->target)),
                      SHOWS_REMOTE_F("id", shows_remote_u64_text(id, id_text)));
    error_set(err, "Remote response timed out. The outcome may be unknown; check status before retrying.");
    return status_failed;
}

void shows_remote_session_close(struct shows_remote_session *s) {
    atomic_store(&s->closing, true);
    platform_mutex_lock(&s->lock);
    size_t unanswered = s->waiting_len;
    platform_mutex_unlock(&s->lock);
    char count[24];
    SHOWS_REMOTE_INFO("closed", SHOWS_REMOTE_F("target", buf_str(&s->target)),
                      SHOWS_REMOTE_F("unanswered", shows_remote_u64_text(unanswered, count)));
    shows_control_client_cancel(&s->client);
    if (s->worker != nullptr) {
        struct request stop = {.stop = true, .command = shows_remote_command(SHOWS_CONTROL_STATUS, 0, STR(""))};
        if (!platform_queue_send(s->requests, &stop)) {
            shows_control_command_drop(&stop.command);
        }
        platform_thread_join(s->worker);
    }
    if (s->watcher != nullptr) {
        platform_thread_join(s->watcher);
    }
    struct request r;
    while (platform_queue_try_recv(s->requests, &r)) {
        shows_control_command_drop(&r.command);
    }
    struct shows_control_frame f;
    while (platform_queue_try_recv(s->events, &f)) {
        shows_control_frame_drop(&f);
    }
    platform_queue_unref(s->requests);
    platform_queue_unref(s->events);
    retry_ready_free(s->heard);
    for (size_t i = 0; i < s->waiting_len; i++) {
        shows_control_command_drop(&s->waiting[i].command);
    }
    if (s->waiting != nullptr) {
        ALLOC_DROP(alloc_heap(), s->waiting, s->waiting_cap);
    }
    platform_mutex_finish(&s->lock);
    shows_control_client_drop(&s->client);
    buf_drop(&s->target);
    ALLOC_DROP(alloc_heap(), s, 1);
}
