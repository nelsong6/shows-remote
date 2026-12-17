// The remote on a terminal: the target's playback, its current round or an ASCII picture of its
// video, the last result, and the keys. The palette and the instance picker are the world's
// pickers, drawn over this pane while the remote gives up the terminal.
#include "internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdckdint.h>

// A preview older than this is stale; one asked for and unanswered this long is given up on.
enum : uint64_t { UI_PREVIEW_STALE_MS = 2000 };
// The player's heartbeat comes every 30 seconds.
enum : uint64_t { UI_SILENCE_MS = 65000 };
enum : uint64_t { UI_POLL_MS = 100 };

static uint64_t ui_now(void) {
    return platform_timer_ms();
}

static void ui_set(struct buf *b, str s) {
    buf_clear(b);
    buf_put(b, s);
}

static yyjson_val *ui_status(const struct shows_remote_model *m) {
    return shows_remote_json_root(&m->status);
}

void shows_remote_model_connecting(struct shows_remote_model *m, uint64_t id) {
    *m = (struct shows_remote_model){
        .target = SHOWS_REMOTE_BUF,
        .notice = SHOWS_REMOTE_BUF,
        .preview_error = SHOWS_REMOTE_BUF,
        .info = SHOWS_REMOTE_BUF,
        .wanted_show = SHOWS_REMOTE_BUF,
        .pending_id = id,
        .pending_at = ui_now(),
        .has_pending = true,
    };
    buf_put(&m->notice, STR("Connecting to the running Shows instance…"));
}

static void ui_preview_forget(struct shows_remote_model *m) {
    if (m->has_preview) {
        decl_drop(&shows_control_preview_decl, &m->preview);
        m->preview = (struct shows_control_preview){0};
        m->has_preview = false;
    }
}

void shows_remote_model_drop(struct shows_remote_model *m) {
    ui_preview_forget(m);
    shows_remote_json_drop(&m->status);
    buf_drop(&m->target);
    buf_drop(&m->notice);
    buf_drop(&m->preview_error);
    buf_drop(&m->info);
    buf_drop(&m->wanted_show);
}

void shows_remote_model_disconnect(struct shows_remote_model *m, str message) {
    char id_text[24];
    str unanswered = m->has_pending ? shows_remote_u64_text(m->pending_id, id_text) : STR("none");
    SHOWS_REMOTE_WARN("disconnected", SHOWS_REMOTE_F("target", buf_str(&m->target)),
                      SHOWS_REMOTE_F("unanswered", unanswered), SHOWS_REMOTE_F("reason", message));
    m->connected = false;
    m->has_pending = false;
    ui_preview_forget(m);
    m->has_preview_pending = false;
    buf_clear(&m->notice);
    buf_format(&m->notice, "Disconnected: %.*s  Press r to reconnect; commands are never replayed.", (int)message.len,
               message.ptr);
}

size_t shows_remote_model_round_len(const struct shows_remote_model *m) {
    return shows_remote_len(shows_remote_get(ui_status(m), "round"));
}

static void ui_preview_error(struct shows_remote_model *m, str error) {
    ui_preview_forget(m);
    ui_set(&m->preview_error, error);
    m->has_preview_error = true;
}

// A preview reply while the video is shown: the picture, or why there is none.
static void ui_preview_reply(struct shows_remote_model *m, const struct shows_control_frame *f) {
    if (!f->ok) {
        ui_preview_error(m, buf_str(&f->text));
        return;
    }
    struct shows_control_preview p = {0};
    struct error err, read_err;
    if (decl_json_read(&shows_control_preview_decl, buf_str(&f->text), &p, alloc_heap(), &read_err) != status_ok) {
        error_set(&err, "Invalid video preview: %.*s", (int)error_text(&read_err).len, error_text(&read_err).ptr);
        ui_preview_error(m, error_text(&err));
        return;
    }
    if (shows_control_preview_validate(&p, &err) != status_ok) {
        decl_drop(&shows_control_preview_decl, &p);
        ui_preview_error(m, error_text(&err));
        return;
    }
    ui_preview_forget(m);
    m->preview = p;
    m->has_preview = true;
    m->preview_at = ui_now();
    buf_clear(&m->preview_error);
    m->has_preview_error = false;
}

void shows_remote_model_receive(struct shows_remote_model *m, const struct shows_control_frame *f) {
    switch (f->kind) {
    case SHOWS_CONTROL_FRAME_STATUS: {
        struct shows_remote_json status;
        struct error err;
        if (shows_remote_json_parse(buf_str(&f->text), &status, &err) != status_ok) {
            return;
        }
        if (ui_status(m) == nullptr) {
            yyjson_val *root = shows_remote_json_root(&status);
            m->selected = (size_t)shows_remote_u64_or(shows_remote_get(root, "round_pos"), 0);
            // A restore's show, where it is in the round now; gone from it, where the player is.
            yyjson_val *round = shows_remote_get(root, "round");
            for (size_t i = 0; i < shows_remote_len(round) && m->wanted_show.len > 0; i++) {
                str id;
                if (shows_remote_str(shows_remote_get(shows_remote_at(round, i), "show_id"), &id) &&
                    str_eq(id, buf_str(&m->wanted_show))) {
                    m->selected = i;
                    break;
                }
            }
            buf_clear(&m->wanted_show);
            ui_set(&m->notice, STR("Connected. Controls affect only the target PC."));
        }
        m->connected = true;
        shows_remote_json_drop(&m->status);
        m->status = status;
        size_t len = shows_remote_model_round_len(m);
        size_t last = len > 0 ? len - 1 : 0;
        if (m->selected > last) {
            m->selected = last;
        }
        return;
    }
    case SHOWS_CONTROL_FRAME_REPLY:
        if (m->has_preview_pending && m->preview_pending_id == f->id) {
            m->has_preview_pending = false;
            if (m->visualizer) {
                ui_preview_reply(m, f);
            }
        } else if (m->has_pending && m->pending_id == f->id) {
            m->has_pending = false;
            buf_clear(&m->notice);
            if (!f->ok) {
                buf_format(&m->notice, "Request failed: %.*s", (int)f->text.len, f->text.ptr);
                return;
            }
            struct shows_remote_json result;
            struct error err;
            str message = STR("Target accepted the request");
            bool parsed = shows_remote_json_parse(buf_str(&f->text), &result, &err) == status_ok;
            str said;
            if (parsed && shows_remote_str(shows_remote_get(shows_remote_json_root(&result), "message"), &said)) {
                message = said;
            }
            buf_put(&m->notice, message);
            if (parsed) {
                shows_remote_json_drop(&result);
            }
        }
        return;
    case SHOWS_CONTROL_FRAME_DISCONNECTED:
        shows_remote_model_disconnect(m, buf_str(&f->text));
        return;
    case SHOWS_CONTROL_FRAME_HEARTBEAT:
        return;
    }
}

void shows_remote_model_toggle_visualizer(struct shows_remote_model *m) {
    m->visualizer = !m->visualizer;
    ui_preview_forget(m);
    buf_clear(&m->preview_error);
    m->has_preview_error = false;
    m->has_preview_attempt = false;
}

bool shows_remote_model_may_request_preview(const struct shows_remote_model *m) {
    return m->visualizer && m->connected && !m->has_info && !m->has_pending && !m->has_preview_pending;
}

static void ui_request_preview(struct shows_remote_model *m, struct shows_remote_session *session) {
    uint64_t now = ui_now();
    if (m->has_preview_pending && now - m->preview_pending_at > UI_PREVIEW_STALE_MS) {
        // Keep the outstanding id until its reply arrives; never queue another read behind it.
        ui_preview_error(m, STR("Video preview timed out; playback controls remain available"));
    }
    uint64_t interval = m->has_preview_error ? UI_PREVIEW_STALE_MS : SHOWS_CONTROL_PREVIEW_INTERVAL_MS;
    if (shows_remote_model_may_request_preview(m) &&
        (!m->has_preview_attempt || now - m->preview_attempt >= interval)) {
        m->preview_attempt = now;
        m->has_preview_attempt = true;
        struct shows_control_command preview = shows_remote_command(SHOWS_CONTROL_PREVIEW, 0, STR(""));
        uint64_t id;
        struct error err;
        if (shows_remote_session_send(session, &preview, &id, &err) == status_ok) {
            m->preview_pending_id = id;
            m->preview_pending_at = ui_now();
            m->has_preview_pending = true;
        } else {
            shows_remote_model_disconnect(m, error_text(&err));
        }
        shows_control_command_drop(&preview);
    }
}

str shows_remote_model_selected_show(const struct shows_remote_model *m) {
    if (ui_status(m) == nullptr) {
        return buf_str(&m->wanted_show);
    }
    str id;
    yyjson_val *entry = shows_remote_at(shows_remote_get(ui_status(m), "round"), m->selected);
    return shows_remote_str(shows_remote_get(entry, "show_id"), &id) ? id : STR("");
}

bool shows_remote_model_ready(const struct shows_remote_model *m) {
    return m->connected && !m->has_pending &&
           shows_control_playback_ready(ui_status(m) != nullptr ? buf_str(&m->status.text) : STR("null"));
}

static bool ui_is_char(struct tui_key_code key, uint32_t ch) {
    return key.key == tui_key_char && key.ch == ch;
}

bool shows_remote_model_control(const struct shows_remote_model *m, struct tui_key_code key,
                                struct shows_control_command *out) {
    yyjson_val *playback = shows_remote_get(ui_status(m), "playback");
    double volume = 0;
    bool has_volume = shows_remote_f64(shows_remote_get(playback, "volume"), &volume);
    enum shows_control_action action;
    double number = 0;
    str text = STR("");
    if (ui_is_char(key, ' ')) {
        action = shows_remote_is_true(shows_remote_get(playback, "paused")) ? SHOWS_CONTROL_PLAY : SHOWS_CONTROL_PAUSE;
    } else if (ui_is_char(key, 's')) {
        action = SHOWS_CONTROL_PLAY;
    } else if (ui_is_char(key, 'p')) {
        action = SHOWS_CONTROL_PAUSE;
    } else if (ui_is_char(key, 'f')) {
        action = SHOWS_CONTROL_FULLSCREEN;
    } else if (ui_is_char(key, 'n')) {
        action = SHOWS_CONTROL_SKIP;
    } else if (ui_is_char(key, 'b')) {
        action = SHOWS_CONTROL_PREVIOUS;
    } else if (ui_is_char(key, 'd')) {
        action = SHOWS_CONTROL_DEFER;
    } else if (key.key == tui_key_left) {
        action = SHOWS_CONTROL_SEEK;
        number = -10.0;
    } else if (key.key == tui_key_right) {
        action = SHOWS_CONTROL_SEEK;
        number = 10.0;
    } else if (ui_is_char(key, '+') || ui_is_char(key, '=') || ui_is_char(key, '-')) {
        if (!has_volume) {
            return false;
        }
        action = SHOWS_CONTROL_VOLUME;
        number = fmin(fmax(volume + (ui_is_char(key, '-') ? -5.0 : 5.0), 0.0), 130.0);
    } else if (key.key == tui_key_enter) {
        yyjson_val *entry = shows_remote_at(shows_remote_get(ui_status(m), "round"), m->selected);
        if (!shows_remote_str(shows_remote_get(entry, "show_id"), &text)) {
            return false;
        }
        action = SHOWS_CONTROL_PLAY_SHOW;
    } else {
        return false;
    }
    *out = shows_remote_command(action, number, text);
    return true;
}

// ---- drawing

// Text formatted into the frame's arena, which lasts until the frame is drawn.
[[gnu::format(printf, 2, 3)]] static str ui_text(struct allocator *a, const char *format, ...);

static str ui_text(struct allocator *a, const char *format, ...) {
    struct buf b = {.a = a};
    va_list args;
    va_start(args, format);
    buf_vformat(&b, format, args);
    va_end(args);
    return buf_str(&b);
}

static void ui_paragraph(struct tui_frame *f, struct tui_rect area, str s, const struct tui_block *block, bool trim,
                         struct tui_style style) {
    struct tui_text text;
    tui_text_raw(&text, tui_frame_alloc(f), s);
    struct tui_paragraph p = tui_paragraph(&text);
    p.block = block;
    p.has_wrap = true;
    p.trim = trim;
    p.style = style;
    tui_paragraph_render(&p, area, f->buffer);
}

static struct tui_title ui_title(struct tui_span *span, str s) {
    *span = tui_span(s);
    return (struct tui_title){.line = tui_line_of(span, 1)};
}

static void ui_visualizer(struct tui_frame *f, const struct shows_remote_model *m, struct tui_rect outer) {
    struct allocator *a = tui_frame_alloc(f);
    struct tui_span span;
    struct tui_title title = ui_title(&span, STR(" ASCII video · v playlist "));
    struct tui_block block = tui_block_bordered();
    block.titles = &title;
    block.title_count = 1;
    struct tui_rect area = tui_block_inner(&block, outer);
    tui_block_render(&block, outer, f->buffer);
    struct buf lines = {.a = a};
    size_t count = 1;
    if (!m->connected) {
        buf_put(&lines, STR("Disconnected — press r to reconnect"));
    } else if (m->has_preview_error) {
        buf_format(&lines, "Video preview unavailable: %.*s", (int)m->preview_error.len, m->preview_error.ptr);
    } else if (m->has_preview) {
        if (ui_now() - m->preview_at > UI_PREVIEW_STALE_MS) {
            buf_put(&lines, STR("Waiting for a fresh video frame…"));
        } else {
            struct shows_control_rows rows;
            shows_control_preview_fit(&m->preview, area.width, area.height, a, &rows);
            for (size_t i = 0; i < rows.len; i++) {
                if (i > 0) {
                    buf_put_byte(&lines, '\n');
                }
                buf_put(&lines, buf_str(&rows.items[i]));
            }
            count = rows.len;
            shows_control_rows_drop(&rows);
        }
    } else {
        buf_put(&lines, STR("Loading video preview…"));
    }
    uint16_t n = (uint16_t)count;
    area.y = (uint16_t)(area.y + (area.height > n ? area.height - n : 0) / 2);
    area.height = area.height < n ? area.height : n;
    struct tui_text text;
    tui_text_raw(&text, a, buf_str(&lines));
    struct tui_paragraph p = tui_paragraph(&text);
    p.alignment = tui_align_center;
    p.style = tui_style_bg(tui_style_fg(tui_style(), TUI_COLOR(white)), TUI_COLOR(black));
    tui_paragraph_render(&p, area, f->buffer);
}

static void ui_round(struct tui_frame *f, const struct shows_remote_model *m, struct tui_rect area) {
    struct allocator *a = tui_frame_alloc(f);
    yyjson_val *round = shows_remote_get(ui_status(m), "round");
    size_t pos = (size_t)shows_remote_u64_or(shows_remote_get(ui_status(m), "round_pos"), 0);
    size_t count = shows_remote_len(round);
    struct tui_list_item *items = count > 0 ? ALLOC(a, struct tui_list_item, count) : nullptr;
    for (size_t i = 0; i < count; i++) {
        str name = shows_remote_text(shows_remote_get(shows_remote_at(round, i), "show_name"));
        str line = ui_text(a, "%s %2zu. %.*s", i == pos ? ">" : " ", i + 1, (int)name.len, name.ptr);
        items[i] = (struct tui_list_item){.style = tui_style()};
        tui_text_raw(&items[i].content, a, line);
    }
    struct tui_span span;
    struct tui_title title = ui_title(&span, STR(" Target's current round · ↑↓ select · Enter play "));
    struct tui_block block = tui_block_bordered();
    block.titles = &title;
    block.title_count = 1;
    struct tui_list list = tui_list(items, count);
    list.block = &block;
    list.highlight_style = tui_style_add(tui_style(), TUI_REVERSED);
    struct tui_list_state state = {0};
    tui_list_state_select(&state, shows_remote_model_round_len(m) > 0, m->selected);
    tui_list_render(&list, area, f->buffer, &state);
}

void shows_remote_draw(struct tui_frame *f, const struct shows_remote_model *m, str target) {
    struct allocator *a = tui_frame_alloc(f);
    if (m->has_info) {
        // Borderless, so a drag across a line copies only its text.
        ui_paragraph(f, f->area, buf_str(&m->info), nullptr, false, tui_style());
        return;
    }
    struct tui_rect areas[5];
    TUI_SPLIT(a, f->area, tui_vertical, areas, TUI_LENGTH(4), TUI_LENGTH(3), TUI_MIN(3), TUI_LENGTH(4), TUI_LENGTH(3));
    yyjson_val *status = ui_status(m);
    yyjson_val *playback = shows_remote_get(status, "playback");
    str state = !m->connected                                              ? STR("DISCONNECTED")
                : shows_remote_is_true(shows_remote_get(playback, "paused")) ? STR("PAUSED")
                                                                           : shows_remote_text(shows_remote_get(status, "phase"));
    struct tui_color color = m->connected ? TUI_COLOR(cyan) : TUI_COLOR(yellow);

    // The headline.
    struct buf t = {.a = a}, d = {.a = a};
    shows_remote_clock(shows_remote_get(playback, "time_pos"), &t);
    shows_remote_clock(shows_remote_get(playback, "duration"), &d);
    double volume;
    str volume_text = shows_remote_f64(shows_remote_get(playback, "volume"), &volume) ? ui_text(a, "%.0f", volume)
                                                                                       : STR("—");
    str show = shows_remote_text(shows_remote_get(shows_remote_current(status), "show_name"));
    str message = shows_remote_text(shows_remote_get(status, "message"));
    str headline = ui_text(a, "%.*s  |  %.*s / %.*s  |  volume %.*s\n%.*s", (int)show.len, show.ptr, (int)t.len, t.ptr,
                           (int)d.len, d.ptr, (int)volume_text.len, volume_text.ptr, (int)message.len, message.ptr);
    str playlist;
    str playlist_part = shows_remote_str(shows_remote_get(status, "playlist"), &playlist) && playlist.len > 0
                            ? ui_text(a, "  ·  %.*s", (int)playlist.len, playlist.ptr)
                            : STR("");
    str fullscreen = shows_remote_is_true(shows_remote_get(status, "window_fullscreen")) ? STR(" · fullscreen") : STR("");
    struct tui_span head_span;
    struct tui_title head_title =
        ui_title(&head_span, ui_text(a, " Shows Remote → %.*s%.*s  ·  %.*s%.*s ", (int)target.len, target.ptr,
                                     (int)playlist_part.len, playlist_part.ptr, (int)state.len, state.ptr,
                                     (int)fullscreen.len, fullscreen.ptr));
    struct tui_block head = tui_block_bordered();
    head.titles = &head_title;
    head.title_count = 1;
    head.border_style = tui_style_fg(tui_style(), color);
    ui_paragraph(f, areas[0], headline, &head, true, tui_style());

    // Where playback is.
    double percent = 0;
    if (!shows_remote_f64(shows_remote_get(playback, "percent_pos"), &percent) || !isfinite(percent)) {
        percent = 0;
    }
    percent = fmin(fmax(percent, 0.0), 100.0);
    struct tui_span gauge_span;
    struct tui_title gauge_title = ui_title(&gauge_span, STR(" Playback "));
    struct tui_block gauge_block = tui_block_bordered();
    gauge_block.titles = &gauge_title;
    gauge_block.title_count = 1;
    struct tui_gauge gauge = tui_gauge();
    gauge.block = &gauge_block;
    gauge.ratio = percent / 100.0;
    gauge.gauge_style = tui_style_fg(tui_style(), color);
    tui_gauge_render(&gauge, areas[1], f->buffer);

    if (m->visualizer) {
        ui_visualizer(f, m, areas[2]);
    } else {
        ui_round(f, m, areas[2]);
    }

    // The last result, and the player's alerts.
    struct buf notice = {.a = a};
    if (m->has_pending) {
        buf_put(&notice, STR("Waiting for target… "));
    }
    buf_put(&notice, buf_str(&m->notice));
    yyjson_val *alerts = shows_remote_get(status, "alerts");
    bool first = true;
    for (size_t i = 0; i < shows_remote_len(alerts); i++) {
        str alert;
        if (shows_remote_str(shows_remote_get(shows_remote_at(alerts, i), "message"), &alert)) {
            buf_put(&notice, first ? STR("\n") : STR(" | "));
            buf_put(&notice, alert);
            first = false;
        }
    }
    struct tui_span notice_span;
    struct tui_title notice_title = ui_title(&notice_span, STR(" Connection / result "));
    struct tui_block notice_block = tui_block_bordered();
    notice_block.titles = &notice_title;
    notice_block.title_count = 1;
    ui_paragraph(f, areas[3], buf_str(&notice), &notice_block, true, tui_style_fg(tui_style(), color));

    ui_paragraph(f, areas[4],
                 STR("/ commands · v video/playlist · f fullscreen · Space play/pause\nn skip (marks watched) · b "
                     "previous · d defer · ←→ seek · +/- volume · r reconnect · q quit"),
                 nullptr, true, tui_style());
}

// ---- the palette

void shows_remote_palette_choices(const struct shows_remote_model *m, struct shows_remote_choices *out) {
    *out = (struct shows_remote_choices){0};
    shows_remote_choices_push(out, STR("visualizer"), m->visualizer ? STR("Show playlist") : STR("Show ASCII video"),
                              STR("Switch the remote's view; leave TV playback unchanged"));
    shows_remote_choices_push(out, STR("switch"), STR("Change instance"), STR("Choose another running Shows player"));
    shows_remote_choices_push(out, STR("reconnect"), STR("Reconnect"), STR("Connect again without replaying commands"));
    shows_remote_choices_push(out, STR("info"), STR("info"),
                              STR("Show this app's repo, build, install path and checkout"));
    shows_remote_choices_push(out, STR("quit"), STR("Quit remote"), STR("Leave TV playback running"));
    yyjson_val *status = ui_status(m);
    struct buf id = SHOWS_REMOTE_BUF, name = SHOWS_REMOTE_BUF;
    if (m->connected && !m->has_pending) {
        shows_remote_choices_push(out, STR("fullscreen"), STR("Toggle fullscreen"),
                                  STR("Change the controlled TV window; leave playback unchanged"));
        str playing;
        if (!shows_remote_str(shows_remote_get(status, "playlist"), &playing)) {
            playing = STR("");
        }
        yyjson_val *playlists = shows_remote_get(status, "playlists");
        for (size_t i = 0; i < shows_remote_len(playlists); i++) {
            yyjson_val *playlist = shows_remote_at(playlists, i);
            str value;
            if (shows_remote_str(playlist, &value) && str_eq(value, playing)) {
                continue;
            }
            buf_clear(&id);
            buf_format(&id, "playlist:%zu", i);
            str text = shows_remote_text(playlist);
            buf_clear(&name);
            buf_format(&name, "Play the %.*s playlist", (int)text.len, text.ptr);
            shows_remote_choices_push(out, buf_str(&id), buf_str(&name),
                                      STR("Switch this instance; it resumes where that playlist was left"));
        }
    }
    if (shows_remote_model_ready(m)) {
        static const char *const controls[][2] = {
            {"play", "Play"},
            {"pause", "Pause"},
            {"skip", "Next (mark watched)"},
            {"previous", "Previous"},
            {"defer", "Defer (unwatched)"},
            {"back", "Seek back 10 seconds"},
            {"forward", "Seek forward 10 seconds"},
            {"quieter", "Volume down 5"},
            {"louder", "Volume up 5"},
        };
        for (size_t i = 0; i < sizeof controls / sizeof controls[0]; i++) {
            shows_remote_choices_push(out, str_from(controls[i][0]), str_from(controls[i][1]),
                                      STR("Control the selected instance"));
        }
        yyjson_val *round = shows_remote_get(status, "round");
        for (size_t i = 0; i < shows_remote_len(round); i++) {
            buf_clear(&id);
            buf_format(&id, "show:%zu", i);
            str show = shows_remote_text(shows_remote_get(shows_remote_at(round, i), "show_name"));
            buf_clear(&name);
            buf_format(&name, "Play %.*s", (int)show.len, show.ptr);
            shows_remote_choices_push(out, buf_str(&id), buf_str(&name),
                                      STR("Choose from this instance's current round"));
        }
    }
    buf_drop(&id);
    buf_drop(&name);
}

// The number after prefix in action, as the Rust's parse::<usize>.
static bool ui_index(str action, str prefix, size_t *out) {
    if (action.len <= prefix.len || !str_starts_with(action, prefix)) {
        return false;
    }
    str digits = str_slice(action, prefix.len, action.len - prefix.len);
    size_t start = digits.ptr[0] == '+' ? 1 : 0;
    if (start == digits.len) {
        return false;
    }
    size_t n = 0;
    for (size_t i = start; i < digits.len; i++) {
        char c = digits.ptr[i];
        if (c < '0' || c > '9' || ckd_mul(&n, n, (size_t)10) || ckd_add(&n, n, (size_t)(c - '0'))) {
            return false;
        }
    }
    *out = n;
    return true;
}

bool shows_remote_palette_command(const struct shows_remote_model *m, str action, struct shows_control_command *out) {
    static const struct {
        const char *action;
        enum tui_key key;
        uint32_t ch;
    } keys[] = {
        {"play", tui_key_char, 's'},    {"pause", tui_key_char, 'p'},   {"fullscreen", tui_key_char, 'f'},
        {"skip", tui_key_char, 'n'},    {"previous", tui_key_char, 'b'}, {"defer", tui_key_char, 'd'},
        {"back", tui_key_left, 0},      {"forward", tui_key_right, 0},  {"quieter", tui_key_char, '-'},
        {"louder", tui_key_char, '+'},
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (str_eq(action, str_from(keys[i].action))) {
            struct tui_key_code key = keys[i].key == tui_key_char ? tui_char(keys[i].ch) : tui_key_code(keys[i].key);
            return shows_remote_model_control(m, key, out);
        }
    }
    yyjson_val *status = ui_status(m);
    size_t index;
    str value;
    if (str_starts_with(action, STR("playlist:"))) {
        if (!ui_index(action, STR("playlist:"), &index) ||
            !shows_remote_str(shows_remote_at(shows_remote_get(status, "playlists"), index), &value)) {
            return false;
        }
        *out = shows_remote_command(SHOWS_CONTROL_SELECT_PLAYLIST, 0, value);
        return true;
    }
    if (!ui_index(action, STR("show:"), &index) ||
        !shows_remote_str(shows_remote_get(shows_remote_at(shows_remote_get(status, "round"), index), "show_id"),
                          &value)) {
        return false;
    }
    *out = shows_remote_command(SHOWS_CONTROL_PLAY_SHOW, 0, value);
    return true;
}

// ---- the terminal

enum status shows_remote_show(struct tui_terminal *t, const struct shows_remote_model *m, str target,
                              void (*drawn)(void *ctx), void *ctx, struct error *err) {
    struct tui_frame frame;
    if (tui_terminal_begin(t, &frame, err) != status_ok) {
        return status_failed;
    }
    shows_remote_draw(&frame, m, target);
    if (tui_terminal_end(t, &frame, err) != status_ok) {
        return status_failed;
    }
    drawn(ctx);
    return status_ok;
}

// The terminal the remote draws on, while it has one.
struct ui_screen {
    struct tui_terminal terminal;
    struct tui_escape_backend backend;
    bool open;
};

STATUS static enum status ui_screen_open(struct ui_screen *s, struct error *err) {
    if (tui_init_native(&s->terminal, &s->backend, alloc_heap(), err) != status_ok) {
        return status_failed;
    }
    s->open = true;
    struct error untitled; // the tab then keeps the app's name
    (void)tui_terminal_title(&s->terminal, STR("Shows remote"), &untitled);
    return status_ok;
}

static void ui_screen_close(struct ui_screen *s) {
    tui_restore();
    if (s->open) {
        tui_terminal_drop(&s->terminal);
        tui_escape_backend_drop(&s->backend);
        s->open = false;
    }
}

// What the run keeps besides the model: the connection, while there is one.
struct ui_run_state {
    struct shows_remote_model model;
    struct shows_remote_session *session;
    str target;
    uint64_t started;
    uint64_t last_activity;
    bool local;
    struct shows_remote_saving *saving; // nullptr: no save this run
};

// The remote's save after a turn: written only when it changed. Quit by the person, it is not
// brought back.
static void ui_save(const struct ui_run_state *r, bool open) {
    struct shows_remote_now now = {.open = open,
                                   .target = r->target,
                                   .local = r->local,
                                   .video = r->model.visualizer,
                                   .show = shows_remote_model_selected_show(&r->model)};
    shows_remote_saving_write(r->saving, &now);
}

static void ui_drop_connection(struct ui_run_state *r) {
    if (r->session != nullptr) {
        shows_remote_session_close(r->session);
        r->session = nullptr;
    }
}

// Takes in what the player sent; a player may disconnect or change while fzt owns the terminal.
static void ui_drain(struct ui_run_state *r) {
    bool lost = false;
    if (r->session != nullptr) {
        struct shows_control_frame f;
        while (shows_remote_session_try_recv(r->session, &f)) {
            r->last_activity = ui_now();
            lost = lost || f.kind == SHOWS_CONTROL_FRAME_DISCONNECTED;
            shows_remote_model_receive(&r->model, &f);
            shows_control_frame_drop(&f);
        }
    }
    if (lost) {
        ui_drop_connection(r);
    }
    if (r->model.connected && ui_now() - r->last_activity > UI_SILENCE_MS) {
        shows_remote_model_disconnect(&r->model, STR("No status or heartbeat from Shows for 65 seconds"));
        ui_drop_connection(r);
    }
}

static void ui_model_for(struct ui_run_state *r, uint64_t id, bool visualizer) {
    shows_remote_model_connecting(&r->model, id);
    buf_put(&r->model.target, r->target);
    r->model.visualizer = visualizer;
}

// r while disconnected: a new connection and a new model, keeping the view.
static void ui_reconnect(struct ui_run_state *r) {
    SHOWS_REMOTE_INFO("reconnect", SHOWS_REMOTE_F("target", r->target));
    ui_drop_connection(r);
    struct shows_remote_session *session;
    struct error err;
    uint64_t id;
    struct shows_control_command watch = shows_remote_command(SHOWS_CONTROL_WATCH, 0, STR(""));
    enum status st = shows_remote_session_connect(r->target, r->local, &session, &err);
    if (st == status_ok && shows_remote_session_send(session, &watch, &id, &err) != status_ok) {
        shows_remote_session_close(session);
        st = status_failed;
    }
    shows_control_command_drop(&watch);
    if (st != status_ok) {
        shows_remote_model_disconnect(&r->model, error_text(&err));
        return;
    }
    r->session = session;
    bool visualizer = r->model.visualizer;
    shows_remote_model_drop(&r->model);
    ui_model_for(r, id, visualizer);
    r->started = ui_now();
    r->last_activity = ui_now();
}

static bool ui_is_quit(const struct tui_key_event *key) {
    return ui_is_char(key->code, 'q') || key->code.key == tui_key_esc ||
           (ui_is_char(key->code, 'c') && (key->modifiers & TUI_KEY_CONTROL) != 0);
}

// One line, alone on the screen.
STATUS static enum status ui_line(struct ui_screen *screen, str line, struct error *err) {
    struct tui_frame frame;
    if (tui_terminal_begin(&screen->terminal, &frame, err) != status_ok) {
        return status_failed;
    }
    ui_paragraph(&frame, frame.area, line, nullptr, true, tui_style());
    return tui_terminal_end(&screen->terminal, &frame, err);
}

enum status shows_remote_say(str line, struct error *err) {
    struct ui_screen screen = {0};
    if (ui_screen_open(&screen, err) != status_ok) {
        return status_failed;
    }
    enum status st = ui_line(&screen, line, err);
    if (st == status_ok) {
        shows_remote_ready_drawn(nullptr);
    }
    ui_screen_close(&screen);
    return st;
}

enum status shows_remote_rest(bool *again, struct error *err) {
    *again = false;
    struct ui_screen screen = {0};
    if (ui_screen_open(&screen, err) != status_ok) {
        return status_failed;
    }
    enum status st = status_ok;
    for (bool done = false; st == status_ok && !done;) {
        st = ui_line(&screen, STR("ix is moving to a new build. Enter chooses an instance, q quits."), err);
        struct tui_event event;
        if (st != status_ok || (st = tui_event_read(&event, err)) != status_ok) {
            break;
        }
        bool pressed = event.kind == tui_event_key && event.key.kind == tui_key_press;
        *again = pressed && event.key.code.key == tui_key_enter;
        done = *again || (pressed && ui_is_quit(&event.key));
        tui_event_drop(&event);
    }
    ui_screen_close(&screen);
    return st;
}

// What the palette asked for.
enum ui_palette : uint8_t { ui_palette_go_on, ui_palette_next, ui_palette_switch, ui_palette_quit };

// The palette, with the terminal given up while it is open; *code and *selected what to do next.
STATUS static enum status ui_palette(struct ui_run_state *r, struct ui_screen *screen, struct tui_key_code *code,
                                     struct shows_control_command *selected, bool *has_selected,
                                     enum ui_palette *next, struct error *err) {
    *next = ui_palette_go_on;
    ui_screen_close(screen);
    struct shows_remote_choices choices;
    shows_remote_palette_choices(&r->model, &choices);
    struct buf action = SHOWS_REMOTE_BUF;
    enum shows_remote_picked picked = shows_remote_picked_none;
    struct error pick_err;
    enum status picked_status =
        shows_remote_picker_select(STR("Shows remote — commands"), &choices, &action, &picked, &pick_err);
    shows_remote_choices_drop(&choices);
    if (ui_screen_open(screen, err) != status_ok || tui_terminal_clear(&screen->terminal, err) != status_ok) {
        buf_drop(&action);
        return status_failed;
    }
    ui_drain(r);
    str a = buf_str(&action);
    if (picked_status != status_ok) {
        ui_set(&r->model.notice, error_text(&pick_err));
        *next = ui_palette_next;
    } else if (picked != shows_remote_picked_one) {
        *next = ui_palette_next;
    } else if (str_eq(a, STR("switch"))) {
        *next = ui_palette_switch;
    } else if (str_eq(a, STR("quit"))) {
        *next = ui_palette_quit;
    } else if (str_eq(a, STR("visualizer"))) {
        shows_remote_model_toggle_visualizer(&r->model);
        *next = ui_palette_next;
    } else if (str_eq(a, STR("info"))) {
        buf_clear(&r->model.info);
        shows_remote_info_text(&r->model.info);
        r->model.has_info = true;
        *next = ui_palette_next;
    } else if (str_eq(a, STR("reconnect"))) {
        shows_remote_model_disconnect(&r->model, STR("Reconnecting"));
        *code = tui_char('r');
    } else {
        *has_selected = shows_remote_palette_command(&r->model, a, selected);
    }
    buf_drop(&action);
    return status_ok;
}

// A key, or the palette's command, acted on.
static void ui_act(struct ui_run_state *r, struct tui_key_code code, struct shows_control_command *selected,
                   bool has_selected) {
    struct shows_remote_model *m = &r->model;
    if (ui_is_char(code, 'v')) {
        shows_remote_model_toggle_visualizer(m);
        return;
    }
    if (code.key == tui_key_enter && m->visualizer && !has_selected) {
        return;
    }
    if (code.key == tui_key_down && !m->visualizer) {
        size_t len = shows_remote_model_round_len(m);
        size_t last = len > 0 ? len - 1 : 0;
        m->selected = m->selected + 1 < last ? m->selected + 1 : last;
        return;
    }
    if (code.key == tui_key_up && !m->visualizer) {
        m->selected = m->selected > 0 ? m->selected - 1 : 0;
        return;
    }
    if (ui_is_char(code, 'r') && !m->connected) {
        ui_reconnect(r);
        return;
    }
    bool chosen_allowed = has_selected && (selected->action == SHOWS_CONTROL_FULLSCREEN ||
                                           selected->action == SHOWS_CONTROL_SELECT_PLAYLIST);
    bool allowed = shows_remote_model_ready(m) ||
                   (m->connected && !m->has_pending && (ui_is_char(code, 'f') || chosen_allowed));
    struct shows_control_command command;
    bool has_command = has_selected;
    if (has_selected) {
        shows_remote_command_copy(selected, &command);
    } else {
        has_command = shows_remote_model_control(m, code, &command);
    }
    if (!has_command) {
        return;
    }
    if (allowed) {
        uint64_t id;
        struct error err;
        if (r->session == nullptr) {
            shows_remote_model_disconnect(m, STR("connection unavailable"));
        } else if (shows_remote_session_send(r->session, &command, &id, &err) != status_ok) {
            shows_remote_model_disconnect(m, STR("could not send control; reconnect"));
        } else {
            m->pending_id = id;
            m->pending_at = ui_now();
            m->has_pending = true;
        }
    } else {
        struct buf label = SHOWS_REMOTE_BUF;
        shows_remote_command_label(&command, &label);
        SHOWS_REMOTE_INFO("not-sent", SHOWS_REMOTE_F("target", r->target), SHOWS_REMOTE_F("command", buf_str(&label)),
                          SHOWS_REMOTE_F("connected", m->connected ? STR("true") : STR("false")),
                          SHOWS_REMOTE_F("waiting", m->has_pending ? STR("true") : STR("false")),
                          SHOWS_REMOTE_F("phase", shows_remote_text(shows_remote_get(ui_status(m), "phase"))));
        buf_drop(&label);
    }
    shows_control_command_drop(&command);
}

// One turn of the loop; *done true when the remote ends, *again true to choose another instance.
STATUS static enum status ui_turn(struct ui_run_state *r, struct ui_screen *screen, bool *done, bool *again,
                                  struct error *err) {
    ui_drain(r);
    struct shows_remote_model *m = &r->model;
    uint64_t now = ui_now();
    if ((m->has_pending && now - m->pending_at > SHOWS_REMOTE_REQUEST_TIMEOUT_MS) ||
        (!m->connected && r->session != nullptr && now - r->started > SHOWS_REMOTE_REQUEST_TIMEOUT_MS)) {
        shows_remote_model_disconnect(m, STR("Response timed out. A sent command's outcome may be unknown; inspect "
                                             "status before retrying."));
        ui_drop_connection(r);
    }
    if (r->session != nullptr) {
        ui_request_preview(m, r->session);
    }
    if (shows_remote_show(&screen->terminal, m, r->local ? STR("this PC") : r->target, shows_remote_ready_drawn,
                          nullptr, err) != status_ok) {
        return status_failed;
    }
    bool ready = false;
    if (tui_event_poll(UI_POLL_MS, &ready, err) != status_ok) {
        return status_failed;
    }
    if (!ready) {
        return status_ok;
    }
    struct tui_event event;
    if (tui_event_read(&event, err) != status_ok) {
        return status_failed;
    }
    struct tui_key_event key = event.key;
    bool is_key = event.kind == tui_event_key;
    tui_event_drop(&event);
    if (!is_key || key.kind != tui_key_press) {
        return status_ok;
    }
    if (m->has_info) {
        m->has_info = false;
        buf_clear(&m->info);
        return status_ok;
    }
    if (ui_is_quit(&key)) {
        *done = true;
        return status_ok;
    }
    struct tui_key_code code = key.code;
    struct shows_control_command selected = {0};
    bool has_selected = false;
    if (ui_is_char(code, '/')) {
        enum ui_palette next;
        if (ui_palette(r, screen, &code, &selected, &has_selected, &next, err) != status_ok) {
            return status_failed;
        }
        if (next == ui_palette_switch || next == ui_palette_quit) {
            *done = true;
            *again = next == ui_palette_switch;
            return status_ok;
        }
        if (next == ui_palette_next) {
            return status_ok;
        }
    }
    ui_act(r, code, &selected, has_selected);
    if (has_selected) {
        shows_control_command_drop(&selected);
    }
    return status_ok;
}

enum status shows_remote_ui_run(struct shows_remote_session *session, str target, bool local,
                                const struct shows_remote_resume *resume, bool *again, struct error *err) {
    *again = false;
    struct ui_run_state r = {.session = session, .target = target, .local = local, .saving = resume->saving};
    struct shows_control_command watch = shows_remote_command(SHOWS_CONTROL_WATCH, 0, STR(""));
    uint64_t id;
    enum status st = shows_remote_session_send(session, &watch, &id, err);
    shows_control_command_drop(&watch);
    if (st != status_ok) {
        ui_drop_connection(&r);
        return status_failed;
    }
    ui_model_for(&r, id, resume->video);
    buf_put(&r.model.wanted_show, resume->show);
    r.started = ui_now();
    r.last_activity = ui_now();
    struct ui_screen screen = {0};
    st = ui_screen_open(&screen, err);
    bool done = false;
    while (st == status_ok && !done) {
        st = ui_turn(&r, &screen, &done, again, err);
        // A stopping spot: what the turn changed is saved (nothing is written when nothing did).
        ui_save(&r, true);
    }
    // Quit by the person: the save doesn't bring the remote back. Switching instances, it stays
    // open in the picker (remote.c); a failure keeps it for a restart.
    ui_save(&r, !(st == status_ok && done && !*again));
    ui_screen_close(&screen);
    ui_drop_connection(&r);
    shows_remote_model_drop(&r.model);
    return st;
}
