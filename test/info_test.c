// info.rs's panel: buildinfo's lines, then the log's, each label padded to one column. The lines'
// own values (the stamp, Pacific time, the age, the checkout) are buildinfo's, tested there.
#include "../src/internal.h"

#include <test_harness.h>

// The value after label on its line, or an empty str.
static str line(str text, str label) {
    while (text.len > 0) {
        size_t end = str_find(text, STR("\n"));
        str l = str_slice(text, 0, end);
        if (str_starts_with(l, label)) {
            str value = str_slice(l, label.len, l.len - label.len);
            while (value.len > 0 && value.ptr[0] == ' ') {
                value = str_slice(value, 1, value.len - 1);
            }
            return value;
        }
        text = end < text.len ? str_slice(text, end + 1, SIZE_MAX) : STR("");
    }
    return STR("");
}

TEST(the_panel_lists_each_line_and_the_log) {
    static const char log[] = "C:\\apps\\shows-remote.log (not writing: disk full)";
    const struct buildinfo_line lines[] = {
        {STR("Repo"), STR("ix/shows-remote")},
        {STR("Link"), STR("https://forgejo.romaine.life/ix/shows-remote")},
        {STR("Version"), STR("v0.1.4")},
    };
    struct buf text = SHOWS_REMOTE_BUF;
    shows_remote_info_panel(lines, 3, str_from(log), &text);
    str t = buf_str(&text);
    EXPECT(str_starts_with(t, STR("Shows remote info\n\n")));
    EXPECT_STR_EQ(line(t, STR("Repo")), STR("ix/shows-remote"));
    EXPECT_STR_EQ(line(t, STR("Link")), STR("https://forgejo.romaine.life/ix/shows-remote"));
    EXPECT_STR_EQ(line(t, STR("Version")), STR("v0.1.4"));
    EXPECT_STR_EQ(line(t, STR("Log")), str_from(log));
    EXPECT(str_find(t, STR("Repo       ix/shows-remote\n")) < t.len);
    EXPECT(str_find(t, STR("\nAny key closes this panel.")) == t.len - sizeof "\nAny key closes this panel." + 1);
    buf_drop(&text);
}

TEST(the_panel_of_this_build_has_every_line) {
    struct buf text = SHOWS_REMOTE_BUF;
    shows_remote_info_text(&text);
    str t = buf_str(&text);
    static const char *const labels[] = {"Repo", "Link", "Version", "Built", "Installed", "Checkout"};
    for (size_t i = 0; i < sizeof labels / sizeof labels[0]; i++) {
        EXPECT(line(t, str_from(labels[i])).len > 0);
    }
    EXPECT_STR_EQ(line(t, STR("Log")), STR("logging did not start"));
    buf_drop(&text);
}
