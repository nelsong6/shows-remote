// The text the remote reads through ix/base's UTF-8: a log value capped at 1024 characters (never
// inside one), and a picker row's control characters (C0, DEL and C1) made spaces.
#include "../src/internal.h"

#include <test_harness.h>

TEST(a_log_value_is_capped_at_1024_characters) {
    struct buf text = SHOWS_REMOTE_BUF;
    for (size_t i = 0; i < 1024; i++) {
        buf_put(&text, STR("é"));
    }
    struct buf out = SHOWS_REMOTE_BUF;
    shows_remote_capped(buf_str(&text), &out);
    EXPECT_STR_EQ(buf_str(&out), buf_str(&text));

    buf_put(&text, STR("x"));
    buf_clear(&out);
    shows_remote_capped(buf_str(&text), &out);
    EXPECT(out.len == 2048 + STR("…").len);
    EXPECT_STR_EQ(str_slice(buf_str(&out), 2048, out.len - 2048), STR("…"));

    buf_clear(&out);
    shows_remote_capped(STR("short"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("short"));
    buf_drop(&out);
    buf_drop(&text);
}

TEST(a_picker_row_has_no_control_characters) {
    struct buf out = SHOWS_REMOTE_BUF;
    shows_remote_picker_field(STR("a\tb\x7f" "c\xc2\x85" "d\xc2\xa0" "e—f\xff"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("a b c d\xc2\xa0" "e—f\xff"));
    buf_drop(&out);
}

// Shows was closed and opened again: the show he had selected is still selected, where it is in the round now.
TEST(a_reconnect_keeps_the_show_selected) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    buf_put(&m.wanted_show, STR("s-2")); // as a save left it, with Shows not open yet
    m.visualizer = true;
    shows_remote_model_reconnecting(&m, 2);
    struct shows_control_frame f = {.kind = SHOWS_CONTROL_FRAME_STATUS, .ok = true, .text = SHOWS_REMOTE_BUF};
    buf_put(&f.text, STR("{\"round_pos\":0,\"round\":[{\"show_id\":\"s-1\"},{\"show_id\":\"s-2\"}]}"));
    shows_remote_model_receive(&m, &f);
    EXPECT_EQ(m.selected, (size_t)1);
    shows_remote_model_disconnect(&m, STR("closed"));
    shows_remote_model_reconnecting(&m, 3);
    buf_clear(&f.text);
    buf_put(&f.text, STR("{\"round_pos\":0,\"round\":[{\"show_id\":\"s-3\"},{\"show_id\":\"s-1\"},{\"show_id\":\"s-2\"}]}"));
    shows_remote_model_receive(&m, &f);
    EXPECT_EQ(m.selected, (size_t)2);
    EXPECT(m.visualizer);
    shows_remote_model_drop(&m);
    shows_control_frame_drop(&f);
}

static void status_heard(struct shows_remote_model *m, const char *json) {
    struct shows_control_frame f = {.kind = SHOWS_CONTROL_FRAME_STATUS, .text = SHOWS_REMOTE_BUF};
    buf_put(&f.text, str_from(json));
    shows_remote_model_receive(m, &f);
    shows_control_frame_drop(&f);
}

// The palette stays open while the player goes on: the round he picked from may be another when he picks.
TEST(a_show_picked_in_the_palette_is_the_one_he_read) {
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    m.has_pending = false;
    status_heard(&m, "{\"phase\":\"playing\",\"round_pos\":0,\"playback\":{\"time_pos\":1.5},"
                     "\"round\":[{\"show_id\":\"a\",\"show_name\":\"A\",\"episode_id\":\"a1\"},"
                     "{\"show_id\":\"b\",\"show_name\":\"B\",\"episode_id\":\"b1\"}]}");
    struct shows_remote_choices choices;
    shows_remote_palette_choices(&m, &choices);
    EXPECT(choices.len > 0);
    const struct shows_remote_choice *last = &choices.items[choices.len - 1];
    EXPECT_STR_EQ(buf_str(&last->name), STR("Play B"));
    status_heard(&m, "{\"phase\":\"playing\",\"round_pos\":0,\"playback\":{\"time_pos\":1.5},"
                     "\"round\":[{\"show_id\":\"b\",\"show_name\":\"B\",\"episode_id\":\"b2\"},"
                     "{\"show_id\":\"a\",\"show_name\":\"A\",\"episode_id\":\"a2\"}]}");
    struct shows_control_command c;
    EXPECT(shows_remote_palette_command(&m, buf_str(&last->id), &c));
    EXPECT_EQ((int)c.action, (int)SHOWS_CONTROL_PLAY_SHOW);
    EXPECT_STR_EQ(buf_str(&c.text), STR("b"));
    shows_control_command_drop(&c);
    shows_remote_choices_drop(&choices);
    shows_remote_model_drop(&m);
}
