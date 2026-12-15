// ready.rs's test: the world is told a line is up only once it is on the terminal. The screen here
// counts what reached it; the writer has no buffer to flush, so a write is on the terminal.
#include "../src/internal.h"

#include <test_harness.h>

struct screen {
    size_t shown;
    size_t at_tell;
    bool told;
};

STATUS static enum status screen_write(void *ctx, str bytes, struct error *err) {
    (void)err;
    struct screen *s = ctx;
    s->shown += bytes.len;
    return status_ok;
}

static void screen_told(void *ctx) {
    struct screen *s = ctx;
    s->told = true;
    s->at_tell = s->shown;
}

STATUS static enum status screen_broken(void *ctx, str bytes, struct error *err) {
    (void)ctx;
    (void)bytes;
    error_set(err, "the terminal is gone");
    return status_failed;
}

TEST(a_line_is_told_only_once_it_is_on_the_terminal) {
    struct screen s = {0};
    struct shows_remote_writer out = {.write = screen_write, .ctx = &s};
    struct error err;
    CHECK_EQ(shows_remote_ready_say(&out, STR("Looking for running Shows instances…"), screen_told, &s, &err),
             status_ok);
    EXPECT(s.told);
    EXPECT_GT(s.at_tell, 0U);
}

TEST(a_line_that_never_reached_the_terminal_is_never_told) {
    struct screen s = {0};
    struct shows_remote_writer out = {.write = screen_broken, .ctx = &s};
    struct error err;
    EXPECT_EQ(shows_remote_ready_say(&out, STR("Looking for running Shows instances…"), screen_told, &s, &err),
              status_failed);
    EXPECT(!s.told);
}
