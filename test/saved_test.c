// The remote's save (saved.c, ORD-701): ix/save's kit (every field, save → restore → save the same
// bytes, every kept save restored), restores that never fail (a target that isn't a computer's
// name, a show gone from the round), and the checkpoint: written only after a change, read back by
// --restore, and saying to entry whether a remote was open. Nothing here logs: the log isn't
// opened in a unit test.
#include "../src/internal.h"

#include <test_harness.h>
#include <stdio.h>

#include <save/kit.h>

#include "save/save.h"

TEST(the_kit_on_the_remotes_save) {
    // Together they set every field away from its default.
    struct shows_remote_save one = {.open = true, .target = STR("upstairspc"), .video = true, .show = STR("s-42")};
    struct shows_remote_save two = {.local = true};
    const void *samples[] = {&one, &two};
    struct save_kit kit = {&shows_remote_save_desc, shows_remote_save_declaration, samples, 2, nullptr, nullptr};
    struct error err;
    if (save_kit_check(&kit, &err) != status_ok) {
        FAIL("the kit: %s", err.text);
    }
}

TEST(a_restore_takes_everything_and_never_fails) {
    struct shows_remote_save s = {.open = true, .target = STR("upstairspc"), .video = true, .show = STR("s-42")};
    struct shows_remote_now now;
    shows_remote_save_restore(&s, &now);
    EXPECT(now.open && !now.local && now.video);
    EXPECT_STR_EQ(now.target, STR("upstairspc"));
    EXPECT_STR_EQ(now.show, STR("s-42"));
    struct shows_remote_save again;
    shows_remote_save_fill(&again, &now);
    EXPECT(lang_equal(&shows_remote_save_desc, &s, &again));

    // This PC's Shows is saved as local, never by a name, and comes back as local.
    now = (struct shows_remote_now){.open = true, .target = STR("local"), .local = true};
    shows_remote_save_fill(&again, &now);
    EXPECT(again.local);
    EXPECT_EQ(again.target.len, 0U);
    shows_remote_save_restore(&again, &now);
    EXPECT(now.local);
    EXPECT_STR_EQ(now.target, STR("local"));

    // A target that isn't a computer's name, or none: the instance picker.
    s = (struct shows_remote_save){.open = true, .target = STR("not a host!")};
    shows_remote_save_restore(&s, &now);
    EXPECT(now.open);
    EXPECT_EQ(now.target.len, 0U);
    s = (struct shows_remote_save){0};
    shows_remote_save_restore(&s, &now);
    EXPECT(!now.open && !now.local && !now.video);
    EXPECT_EQ(now.target.len, 0U);
    EXPECT_EQ(now.show.len, 0U);
}

static void status_frame(struct shows_remote_model *m, const char *json) {
    struct shows_control_frame f = {.kind = SHOWS_CONTROL_FRAME_STATUS, .text = SHOWS_REMOTE_BUF};
    buf_put(&f.text, str_from(json));
    shows_remote_model_receive(m, &f);
    shows_control_frame_drop(&f);
}

static const char round_json[] = "{\"round_pos\":1,\"round\":[{\"show_id\":\"a\",\"show_name\":\"A\"},"
                                 "{\"show_id\":\"b\",\"show_name\":\"B\"},{\"show_id\":\"c\",\"show_name\":\"C\"}]}";

TEST(a_restored_show_is_selected_at_the_first_status_or_where_the_player_is) {
    // The show a restore asked for, where it is in the round now.
    struct shows_remote_model m;
    shows_remote_model_connecting(&m, 1);
    buf_put(&m.wanted_show, STR("c"));
    EXPECT_STR_EQ(shows_remote_model_selected_show(&m), STR("c")); // saved as asked until a status comes
    status_frame(&m, round_json);
    EXPECT_EQ(m.selected, 2U);
    EXPECT_STR_EQ(shows_remote_model_selected_show(&m), STR("c"));
    // Later statuses keep the person's selection.
    m.selected = 0;
    status_frame(&m, round_json);
    EXPECT_STR_EQ(shows_remote_model_selected_show(&m), STR("a"));
    shows_remote_model_drop(&m);

    // A show gone from the round: where the player is.
    shows_remote_model_connecting(&m, 1);
    buf_put(&m.wanted_show, STR("gone"));
    status_frame(&m, round_json);
    EXPECT_EQ(m.selected, 1U);
    EXPECT_STR_EQ(shows_remote_model_selected_show(&m), STR("b"));
    shows_remote_model_drop(&m);

    // An empty round selects nothing.
    shows_remote_model_connecting(&m, 1);
    buf_put(&m.wanted_show, STR("a"));
    status_frame(&m, "{\"round_pos\":0,\"round\":[]}");
    EXPECT_EQ(shows_remote_model_selected_show(&m).len, 0U);
    shows_remote_model_drop(&m);
}

// The test's own save file in the temporary folder, gone if an earlier run left it.
static struct buf save_path(void) {
    struct buf temp = SHOWS_REMOTE_BUF, path = SHOWS_REMOTE_BUF;
    platform_temp_dir(&temp);
    char leaf[96];
    int len = snprintf(leaf, sizeof leaf, "shows-remote-%u.save", (unsigned)platform_process_id());
    platform_path_join(&path, buf_str(&temp), (str){leaf, (size_t)len});
    buf_drop(&temp);
    struct error err;
    if (platform_file_exists(buf_str(&path))) {
        (void)platform_file_remove(buf_str(&path), &err);
    }
    return path;
}

TEST(the_checkpoint) {
    struct buf path = save_path();
    struct error err;

    // None yet: no remote was open, and --restore opens as launched.
    bool open = true;
    CHECK(shows_remote_saved_open(buf_str(&path), &open, &err) == status_ok);
    EXPECT(!open);
    struct shows_remote_saving saving;
    struct shows_remote_now now;
    bool restored = true;
    CHECK(shows_remote_saving_open(buf_str(&path), true, &saving, &now, &restored, &err) == status_ok);
    EXPECT(saving.open && !restored);

    // A second remote gets none: the first holds it.
    struct shows_remote_saving second;
    EXPECT(shows_remote_saving_open(buf_str(&path), true, &second, &now, &restored, &err) == status_failed);
    shows_remote_saving_close(&second);

    // A remote on another PC's video, with a show selected.
    struct shows_remote_now shown = {.open = true, .target = STR("upstairspc"), .video = true, .show = STR("s-42")};
    shows_remote_saving_write(&saving, &shown);
    EXPECT(saving.written);
    // Nothing changed: nothing is written.
    struct buf before = SHOWS_REMOTE_BUF;
    buf_put(&before, buf_str(&saving.last));
    shows_remote_saving_write(&saving, &shown);
    EXPECT_STR_EQ(buf_str(&saving.last), buf_str(&before));
    buf_drop(&before);
    shows_remote_saving_write(nullptr, &shown); // none this run: nothing
    shows_remote_saving_close(&saving);
    shows_remote_saving_close(&saving); // closing a closed one does nothing

    // A release or a crash: entry starts it again, and --restore brings back where it was.
    CHECK(shows_remote_saved_open(buf_str(&path), &open, &err) == status_ok);
    EXPECT(open);
    CHECK(shows_remote_saving_open(buf_str(&path), true, &saving, &now, &restored, &err) == status_ok);
    EXPECT(restored && now.open && now.video && !now.local);
    EXPECT_STR_EQ(now.target, STR("upstairspc"));
    EXPECT_STR_EQ(now.show, STR("s-42"));

    // Quit by the person: not started again.
    shown.open = false;
    shows_remote_saving_write(&saving, &shown);
    shows_remote_saving_close(&saving);
    CHECK(shows_remote_saved_open(buf_str(&path), &open, &err) == status_ok);
    EXPECT(!open);

    // Without --restore, the launch stands.
    CHECK(shows_remote_saving_open(buf_str(&path), false, &saving, &now, &restored, &err) == status_ok);
    EXPECT(!restored && saving.restored == nullptr);
    shows_remote_saving_close(&saving);

    (void)platform_file_remove(buf_str(&path), &err);
    buf_drop(&path);
}
