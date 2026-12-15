// transport.rs's tests: what a session logs about its replies.
#include "../src/internal.h"

#include <test_harness.h>

// A JSON value's summary or playback line, for comparing.
static void summary_of(const char *json, bool playback, struct buf *out) {
    struct shows_remote_json j;
    struct error err;
    CHECK_EQ(shows_remote_json_parse(str_from(json), &j, &err), status_ok);
    if (playback) {
        shows_remote_playback_state(shows_remote_json_root(&j), out);
    } else {
        shows_remote_reply_summary(shows_remote_json_root(&j), out);
    }
    shows_remote_json_drop(&j);
}

TEST(repeated_preview_outcomes_are_one_change_each) {
    struct shows_remote_replies r;
    shows_remote_replies_init(&r, STR("player"));
    EXPECT(shows_remote_preview_changed(&r, true, STR("")));
    EXPECT(!shows_remote_preview_changed(&r, true, STR("")));
    EXPECT(shows_remote_preview_changed(&r, false, STR("window is covered")));
    EXPECT(!shows_remote_preview_changed(&r, false, STR("window is covered")));
    EXPECT(shows_remote_preview_changed(&r, true, STR("")));
    shows_remote_replies_drop(&r);
}

TEST(the_clock_moving_is_not_a_state_change) {
    struct buf one = SHOWS_REMOTE_BUF, two = SHOWS_REMOTE_BUF, paused = SHOWS_REMOTE_BUF;
    summary_of("{\"phase\":\"playing\",\"round_pos\":0,\"round\":[{\"show_name\":\"A\",\"episode_id\":\"e\"}],"
               "\"playback\":{\"paused\":false,\"time_pos\":1.0},\"alerts\":[]}",
               true, &one);
    summary_of("{\"phase\":\"playing\",\"round_pos\":0,\"round\":[{\"show_name\":\"A\",\"episode_id\":\"e\"}],"
               "\"playback\":{\"paused\":false,\"time_pos\":2.0},\"alerts\":[]}",
               true, &two);
    summary_of("{\"phase\":\"playing\",\"round_pos\":0,\"round\":[{\"show_name\":\"A\",\"episode_id\":\"e\"}],"
               "\"playback\":{\"paused\":true,\"time_pos\":2.0},\"alerts\":[]}",
               true, &paused);
    EXPECT_STR_EQ(buf_str(&one), buf_str(&two));
    EXPECT(!str_eq(buf_str(&two), buf_str(&paused)));
    buf_drop(&one);
    buf_drop(&two);
    buf_drop(&paused);
}

TEST(a_reply_summary_never_carries_its_body) {
    struct buf out = SHOWS_REMOTE_BUF;
    summary_of("{\"phase\":\"playing\",\"round\":[{\"show_name\":\"A\"},{\"show_name\":\"Hidden\"}],\"round_pos\":0}",
               false, &out);
    EXPECT(str_find(buf_str(&out), STR("Hidden")) == out.len);
    buf_clear(&out);
    summary_of("[{\"show_name\":\"Hidden\"}]", false, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("1 entries"));
    buf_clear(&out);
    summary_of("{\"frame\":\"Hidden\"}", false, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("accepted"));
    buf_clear(&out);
    summary_of("{\"message\":\"Paused\"}", false, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("Paused"));
    buf_drop(&out);
}
