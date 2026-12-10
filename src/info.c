// The palette's info panel: buildinfo's lines (its repo, link, release, build time in Pacific
// time, where it runs from and its checkout) and where the log is. A value that is missing or
// unreadable says so on screen.
#include "internal.h"

#include <time.h>

void shows_remote_info_panel(const struct buildinfo_line *lines, size_t count, str log, struct buf *out) {
    buf_put(out, STR("Shows remote info\n\n"));
    for (size_t i = 0; i <= count; i++) {
        str label = i < count ? lines[i].label : STR("Log");
        str value = i < count ? lines[i].value : log;
        buf_put(out, label);
        for (size_t pad = label.len; pad < 11; pad++) {
            buf_put_byte(out, ' ');
        }
        buf_put(out, value);
        buf_put_byte(out, '\n');
    }
    buf_put(out, STR("\nAny key closes this panel."));
}

// Built once when the panel opens: unchanging text never redraws over a selection.
void shows_remote_info_text(struct buf *out) {
    // The wall clock, through ix/platform (kb c-world-platforms).
    int64_t now_ns = platform_unix_ns();
    struct timespec now = {.tv_sec = now_ns / 1000000000, .tv_nsec = (long)(now_ns % 1000000000)};
    struct buildinfo_lines lines;
    buildinfo_read(now, alloc_heap(), &lines);
    struct buf log = SHOWS_REMOTE_BUF;
    shows_remote_log_status(&log);
    shows_remote_info_panel(lines.line, BUILDINFO_LINES, buf_str(&log), out);
    buf_drop(&log);
    buildinfo_lines_drop(&lines);
}
