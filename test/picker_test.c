// picker.rs's tests: the rows a picker shows, the request it goes in, and what a pick means. No
// world is asked: the request and the answer are built and read here.
#include "../src/internal.h"

#include <test_harness.h>

TEST(target_text_cannot_inject_picker_rows_or_actions) {
    // ESC is put as a byte: the escape-code literal is tui's alone (kb c-world-strangers-enforced).
    struct buf description = SHOWS_REMOTE_BUF;
    buf_put(&description, STR("x\ty"));
    buf_put_byte(&description, 27);
    buf_put(&description, STR("[31m"));
    struct shows_remote_choices c = {0};
    shows_remote_choices_push(&c, STR("play"), STR("a\nquit"), buf_str(&description));
    buf_drop(&description);
    struct lang_picker_open open;
    shows_remote_picker_request(STR("Shows"), &c, &open);
    CHECK_EQ(open.rows.len, 1U);
    EXPECT_STR_EQ(open.rows.items[0].name, STR("a quit"));
    EXPECT_STR_EQ(open.rows.items[0].description, STR("x y [31m"));
    EXPECT_EQ(open.rows.items[0].id, 0U);
    lang_clear(alloc_heap(), &lang_picker_open_desc, &open);
    shows_remote_choices_drop(&c);
}

TEST(a_c1_control_is_a_space_too) {
    struct buf out = SHOWS_REMOTE_BUF;
    shows_remote_picker_field(STR("a\xc2\x85" "b\x7f" "c é"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("a b c é"));
    buf_drop(&out);
}

TEST(a_pick_is_the_choice_at_its_row) {
    struct shows_remote_choices c = {0};
    shows_remote_choices_push(&c, STR("play"), STR("Play"), STR(""));
    shows_remote_choices_push(&c, STR("quit"), STR("Quit"), STR(""));
    struct buf id = SHOWS_REMOTE_BUF;
    bool picked = false;
    struct error err;
    struct lang_picker_answer answer = {0};
    lang_picker_answer_set_row(&answer, 1);
    CHECK_EQ(shows_remote_picker_picked(&answer, &c, &id, &picked, &err), status_ok);
    EXPECT(picked);
    EXPECT_STR_EQ(buf_str(&id), STR("quit"));
    lang_picker_answer_set_row(&answer, 2);
    EXPECT_EQ(shows_remote_picker_picked(&answer, &c, &id, &picked, &err), status_failed);
    EXPECT_STR_EQ(error_text(&err), STR("The picker returned an unknown selection"));
    struct lang_done done = {0};
    lang_picker_answer_set_cancelled(&answer, &done);
    buf_clear(&id);
    CHECK_EQ(shows_remote_picker_picked(&answer, &c, &id, &picked, &err), status_ok);
    EXPECT(!picked);
    EXPECT_EQ(id.len, 0U);
    buf_drop(&id);
    shows_remote_choices_drop(&c);
}

TEST(the_picker_is_over_the_callers_pane_and_returns_the_row_number) {
    struct shows_remote_choices c = {0};
    shows_remote_choices_push(&c, STR("play"), STR("Play"), STR("now"));
    struct lang_picker_open open;
    shows_remote_picker_request(STR("Shows"), &c, &open);
    EXPECT_STR_EQ(open.capability, STR("fzt-automate"));
    CHECK(open.target != nullptr);
    EXPECT(open.target->target_case == lang_target_is_caller);
    size_t accept = open.args.len;
    for (size_t i = 0; i < open.args.len; i++) {
        if (str_eq(open.args.items[i], STR("--accept-nth"))) {
            accept = i;
        }
    }
    CHECK_LT(accept + 1, open.args.len);
    EXPECT_STR_EQ(open.args.items[accept + 1], STR("4"));
    EXPECT_STR_EQ(open.rows.items[0].name, STR("Play"));
    lang_clear(alloc_heap(), &lang_picker_open_desc, &open);
    shows_remote_choices_drop(&c);
}
