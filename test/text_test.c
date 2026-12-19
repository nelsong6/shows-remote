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
