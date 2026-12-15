// ui.rs's tests: the model's state, the palette, and what the remote draws, on tui's test backend.
#include "../src/internal.h"

#include <test_harness.h>

static void status_is(struct shows_remote_model *m, const char *json) {
    shows_remote_json_drop(&m->status);
    struct error err;
    CHECK_EQ(shows_remote_json_parse(str_from(json), &m->status, &err), status_ok);
}

static struct shows_control_frame frame(enum shows_control_frame_kind kind, uint64_t id, bool ok, str text) {
    struct shows_control_frame f = {.kind = kind, .id = id, .ok = ok, .text = SHOWS_REMOTE_BUF};
    buf_put(&f.text, text);
    return f;
}

static void receive(struct shows_remote_model *m, enum shows_control_frame_kind kind, uint64_t id, bool ok,
                    str text) {
    struct shows_control_frame f = frame(kind, id, ok, text);
    shows_remote_model_receive(m, &f);
    shows_control_frame_drop(&f);
}

static bool contains(str s, const char *needle) {
    return str_find(s, str_from(needle)) < s.len;
}

// The remote drawn at width by height, its screen's lines in out.
static void rendered(const struct shows_remote_model *m, uint16_t width, uint16_t height, struct buf *out) {
    struct tui_test_backend b;
    tui_test_backend_init(&b, alloc_heap(), width, height);
    struct tui_terminal term;
    struct error err;
    CHECK_EQ(tui_terminal_init(&term, alloc_heap(), &b.base, (struct tui_viewport){.kind = tui_viewport_fullscreen},
                               &err),
             status_ok);
    struct tui_frame f;
    CHECK_EQ(tui_terminal_begin(&term, &f, &err), status_ok);
    shows_remote_draw(&f, m, STR("upstairspc"));
    CHECK_EQ(tui_terminal_end(&term, &f, &err), status_ok);
    tui_buffer_lines(&b.buffer, out);
    tui_terminal_drop(&term);
    tui_test_backend_drop(&b);
}

static bool command_is(bool got, struct shows_control_command *c, enum shows_control_action action, double number,
                       str text) {
    if (!got) {
        return false;
    }
    bool same = c->action == action && c->number == number && str_eq(buf_str(&c->text), text);
    shows_control_command_drop(c);
    return same;
}

TEST(preview_replies_do_not_acknowledge_controls_and_disabling_discards_late_frames) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    m.connected = true;
    shows_remote_model_toggle_visualizer(&m);
    m.preview_pending_id = 2;
    m.has_preview_pending = true;
    receive(&m, SHOWS_CONTROL_FRAME_REPLY, 2, false, STR("window is covered"));
    EXPECT(m.has_pending);
    EXPECT_EQ(m.pending_id, 1U);
    EXPECT(m.has_preview_error);
    EXPECT_STR_EQ(buf_str(&m.preview_error), STR("window is covered"));
    m.preview_pending_id = 3;
    m.has_preview_pending = true;
    shows_remote_model_toggle_visualizer(&m);
    struct buf pixels = SHOWS_REMOTE_BUF, json = SHOWS_REMOTE_BUF;
    for (size_t i = 0; i < (size_t)160 * 90 * 4; i++) {
        buf_put_byte(&pixels, 0);
    }
    struct shows_control_preview p;
    struct error err;
    CHECK_EQ(shows_control_preview_from_rgba(buf_str(&pixels), 1.0, 0.1, alloc_heap(), &p, &err), status_ok);
    decl_json_write(&shows_control_preview_decl, &p, decl_json_compact, &json);
    decl_drop(&shows_control_preview_decl, &p);
    receive(&m, SHOWS_CONTROL_FRAME_REPLY, 3, true, buf_str(&json));
    EXPECT(!m.has_preview);
    EXPECT(!m.has_preview_pending);
    buf_drop(&pixels);
    buf_drop(&json);
    shows_remote_model_drop(&m);
}

// The world is told only once the frame is on the terminal: when drawn is called, the test
// backend already holds the frame.
struct told {
    struct tui_test_backend *backend;
    bool told;
    bool frame_on_screen;
};

static void told_now(void *ctx) {
    struct told *t = ctx;
    struct buf lines = SHOWS_REMOTE_BUF;
    tui_buffer_lines(&t->backend->buffer, &lines);
    t->told = true;
    t->frame_on_screen = contains(buf_str(&lines), "Shows Remote");
    buf_drop(&lines);
}

TEST(the_world_is_told_once_the_first_frame_is_on_the_terminal) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    struct tui_test_backend b;
    tui_test_backend_init(&b, alloc_heap(), 60, 12);
    struct tui_terminal term;
    struct error err;
    CHECK_EQ(tui_terminal_init(&term, alloc_heap(), &b.base, (struct tui_viewport){.kind = tui_viewport_fullscreen},
                               &err),
             status_ok);
    struct told t = {.backend = &b};
    CHECK_EQ(shows_remote_show(&term, &m, STR("upstairspc"), told_now, &t, &err), status_ok);
    EXPECT(t.told);
    EXPECT(t.frame_on_screen);
    tui_terminal_drop(&term);
    tui_test_backend_drop(&b);
    shows_remote_model_drop(&m);
}

TEST(visualizer_replaces_round_and_shows_errors_at_small_sizes) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    m.connected = true;
    status_is(&m, "{\"round_pos\":0,\"round\":[{\"show_name\":\"Current show\"},{\"show_name\":\"Hidden round "
                  "entry\"}]}");
    shows_remote_model_toggle_visualizer(&m);
    buf_put(&m.preview_error, STR("window is covered"));
    m.has_preview_error = true;
    static const uint16_t sizes[][2] = {{100, 30}, {20, 8}, {1, 1}};
    for (size_t i = 0; i < 3; i++) {
        struct buf out = SHOWS_REMOTE_BUF;
        rendered(&m, sizes[i][0], sizes[i][1], &out);
        if (sizes[i][0] == 100) {
            EXPECT(contains(buf_str(&out), "window is covered"));
            EXPECT(!contains(buf_str(&out), "Hidden round entry"));
            EXPECT(contains(buf_str(&out), "video/playlist"));
        }
        buf_drop(&out);
    }
    shows_remote_model_drop(&m);
}

TEST(palette_actions_use_target_show_ids_and_existing_explicit_commands) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    status_is(&m, "{\"round\":[{\"show_id\":\"stable-show-id\"}],\"playback\":{\"volume\":80}}");
    struct shows_control_command c;
    EXPECT(command_is(shows_remote_palette_command(&m, STR("show:0"), &c), &c, SHOWS_CONTROL_PLAY_SHOW, 0,
                      STR("stable-show-id")));
    EXPECT(command_is(shows_remote_palette_command(&m, STR("pause"), &c), &c, SHOWS_CONTROL_PAUSE, 0, STR("")));
    EXPECT(command_is(shows_remote_palette_command(&m, STR("fullscreen"), &c), &c, SHOWS_CONTROL_FULLSCREEN, 0,
                      STR("")));
    EXPECT(command_is(shows_remote_palette_command(&m, STR("back"), &c), &c, SHOWS_CONTROL_SEEK, -10.0, STR("")));
    EXPECT(!shows_remote_palette_command(&m, STR("switch"), &c));
    EXPECT(!shows_remote_palette_command(&m, STR("quit"), &c));
    EXPECT(!shows_remote_palette_command(&m, STR("show:100"), &c));
    shows_remote_model_drop(&m);
}

TEST(other_playlists_are_offered_without_a_loaded_episode) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    m.connected = true;
    m.has_pending = false;
    status_is(&m, "{\"phase\":\"drained\",\"playlist\":\"background\",\"playlists\":[\"background\","
                  "\"interesting\"],\"round\":[]}");
    struct shows_remote_choices choices;
    shows_remote_palette_choices(&m, &choices);
    size_t offered = 0;
    for (size_t i = 0; i < choices.len; i++) {
        str id = buf_str(&choices.items[i].id);
        if (str_starts_with(id, STR("playlist:"))) {
            offered++;
            EXPECT_STR_EQ(id, STR("playlist:1"));
        }
    }
    EXPECT_EQ(offered, 1U);
    shows_remote_choices_drop(&choices);
    struct shows_control_command c;
    EXPECT(command_is(shows_remote_palette_command(&m, STR("playlist:1"), &c), &c, SHOWS_CONTROL_SELECT_PLAYLIST, 0,
                      STR("interesting")));
    EXPECT(!shows_remote_palette_command(&m, STR("playlist:7"), &c));
    shows_remote_model_drop(&m);
}

TEST(info_stays_in_the_palette_whatever_the_connection_state) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    shows_remote_model_disconnect(&m, STR("connection refused"));
    struct shows_remote_choices choices;
    shows_remote_palette_choices(&m, &choices);
    bool found = false;
    for (size_t i = 0; i < choices.len; i++) {
        if (str_eq(buf_str(&choices.items[i].id), STR("info"))) {
            found = true;
            EXPECT_STR_EQ(buf_str(&choices.items[i].name), STR("info"));
            EXPECT_STR_EQ(buf_str(&choices.items[i].description),
                          STR("Show this app's repo, build, install path and checkout"));
        }
    }
    EXPECT(found);
    shows_remote_choices_drop(&choices);
    struct shows_control_command c;
    EXPECT(!shows_remote_palette_command(&m, STR("info"), &c));
    shows_remote_model_drop(&m);
}

TEST(info_panel_replaces_the_screen_with_plain_lines_at_any_size) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    status_is(&m, "{\"round_pos\":0,\"round\":[{\"show_name\":\"Hidden round entry\"}]}");
    buf_put(&m.info, STR("Shows remote info\n\nRepo       owner/name\n\nAny key closes this panel."));
    m.has_info = true;
    static const uint16_t sizes[][2] = {{100, 30}, {20, 8}, {1, 1}};
    for (size_t i = 0; i < 3; i++) {
        struct buf out = SHOWS_REMOTE_BUF;
        rendered(&m, sizes[i][0], sizes[i][1], &out);
        if (sizes[i][0] == 100) {
            EXPECT(contains(buf_str(&out), "Repo       owner/name"));
            EXPECT(contains(buf_str(&out), "Any key closes this panel."));
            EXPECT(!contains(buf_str(&out), "Hidden round entry"));
            EXPECT(!contains(buf_str(&out), "Connection / result"));
        }
        buf_drop(&out);
    }
    shows_remote_model_drop(&m);
}

TEST(an_open_info_panel_stops_preview_reads_like_the_palette) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    m.connected = true;
    m.has_pending = false;
    shows_remote_model_toggle_visualizer(&m);
    EXPECT(shows_remote_model_may_request_preview(&m));
    m.has_info = true;
    EXPECT(!shows_remote_model_may_request_preview(&m));
    shows_remote_model_drop(&m);
}

TEST(disconnected_and_waiting_states_disable_controls_without_optimistic_playback) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    EXPECT(!shows_remote_model_ready(&m));
    receive(&m, SHOWS_CONTROL_FRAME_REPLY, 1, true, STR("{}"));
    receive(&m, SHOWS_CONTROL_FRAME_STATUS, 0, true,
            STR("{\"phase\":\"playing\", \"round_pos\":0, \"round\":[{\"episode_id\":\"e1\"}], "
                "\"playback\":{\"paused\":true,\"time_pos\":0,\"core_idle\":true}}"));
    EXPECT(shows_remote_model_ready(&m));
    struct shows_control_command c;
    EXPECT(command_is(shows_remote_model_control(&m, tui_char(' '), &c), &c, SHOWS_CONTROL_PLAY, 0, STR("")));
    m.pending_id = 2;
    m.has_pending = true;
    EXPECT(!shows_remote_model_ready(&m));
    yyjson_val *playback = shows_remote_get(shows_remote_json_root(&m.status), "playback");
    EXPECT(shows_remote_is_true(shows_remote_get(playback, "paused")));
    shows_remote_model_disconnect(&m, STR("network lost"));
    EXPECT(!shows_remote_model_ready(&m));
    shows_remote_model_drop(&m);
}

TEST(terminal_renders_target_failures_and_survives_small_resizes) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    shows_remote_model_disconnect(&m, STR("connection refused"));
    static const uint16_t sizes[][2] = {{100, 24}, {60, 15}, {20, 5}};
    for (size_t i = 0; i < 3; i++) {
        struct buf out = SHOWS_REMOTE_BUF;
        rendered(&m, sizes[i][0], sizes[i][1], &out);
        if (sizes[i][0] == 100) {
            EXPECT(contains(buf_str(&out), "upstairspc"));
            EXPECT(contains(buf_str(&out), "connection refused"));
        }
        buf_drop(&out);
    }
    shows_remote_model_drop(&m);
}
