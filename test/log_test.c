// log.rs's tests: each line is the house's one line with its role, safe from forged lines and
// secrets, capped, and a log it can't write is said. Every line goes to a file of the test's own.
#include "../src/internal.h"

#include <test_harness.h>

#include "platform/file.h"

// A folder of this test's own in the temp folder.
static void folder_new(struct buf *out, const char *name) {
    struct buf temp = SHOWS_REMOTE_BUF, leaf = SHOWS_REMOTE_BUF;
    platform_temp_dir(&temp);
    buf_format(&leaf, "shows-remote-log-test-%u-%s", (unsigned)platform_process_id(), name);
    platform_path_join(out, buf_str(&temp), buf_str(&leaf));
    struct error err;
    CHECK_EQ(platform_dir_create_all(buf_str(out), &err), status_ok);
    buf_drop(&temp);
    buf_drop(&leaf);
}

// The one line an event logged as role client, parsed into entry; the line itself in line.
static void logged(enum logline_level level, str event, const struct logline_field *fields, size_t count,
                   struct buf *line, struct logline_entry *entry) {
    *entry = (struct logline_entry){0};
    struct buf folder = SHOWS_REMOTE_BUF, path = SHOWS_REMOTE_BUF, text = SHOWS_REMOTE_BUF;
    folder_new(&folder, "line");
    platform_path_join(&path, buf_str(&folder), STR("shows-remote.log"));
    struct logline_logger logger;
    logline_logger_open(&logger, buf_str(&path));
    shows_remote_log_to(&logger, STR("client"), level, event, fields, count);
    logline_close(&logger);
    struct error err;
    CHECK_EQ(platform_file_read(buf_str(&path), &text, &err), status_ok);
    (void)platform_file_remove(buf_str(&path), &err);
    (void)platform_dir_remove(buf_str(&folder), &err);
    str t = buf_str(&text);
    size_t end = str_find(t, STR("\n"));
    CHECK_EQ(end + 1, t.len); // one line
    buf_put(line, str_slice(t, 0, end));
    CHECK_EQ(logline_parse(buf_str(line), entry, &err), status_ok);
    buf_drop(&folder);
    buf_drop(&path);
    buf_drop(&text);
}

static bool contains(str s, str needle) {
    return str_find(s, needle) < s.len;
}

TEST(a_line_is_the_standard_one_with_its_role_and_fields) {
    struct buf line = SHOWS_REMOTE_BUF;
    struct logline_entry entry;
    logged(logline_level_warn, STR("connection-lost"),
           SHOWS_REMOTE_FIELDS(SHOWS_REMOTE_F("target", STR("upstairspc")),
                               SHOWS_REMOTE_F("message", STR("closed:\r\nPermission denied\n"))),
           &line, &entry);
    EXPECT_EQ(entry.level, logline_level_warn);
    EXPECT_EQ(entry.pid, platform_process_id());
    EXPECT_STR_EQ(buf_str(&entry.message), STR("connection-lost"));
    CHECK_EQ(entry.count, 3U);
    static const str want[][2] = {{STR("target"), STR("upstairspc")},
                                  {STR("message"), STR("closed:\r\nPermission denied\n")},
                                  {STR("role"), STR("client")}};
    for (size_t i = 0; i < 3; i++) {
        EXPECT_STR_EQ(buf_str(&entry.fields[i].key), want[i][0]);
        EXPECT_STR_EQ(buf_str(&entry.fields[i].value), want[i][1]);
    }
    logline_entry_drop(&entry);
    buf_drop(&line);
}

TEST(terminal_escapes_and_quotes_cannot_forge_lines_or_fields) {
    // ESC is put as a byte: the escape-code literal is tui's alone (kb c-world-strangers-enforced).
    const char esc = 27;
    struct buf text = SHOWS_REMOTE_BUF;
    buf_put(&text, STR("bad\n2026-11-03T00:00:00.000Z pid=1 error \"forged\" "));
    buf_put_byte(&text, esc);
    buf_put(&text, STR("[31m"));
    str forged = buf_str(&text);
    struct buf line = SHOWS_REMOTE_BUF;
    struct logline_entry entry;
    logged(logline_level_info, STR("reply"), SHOWS_REMOTE_FIELDS(SHOWS_REMOTE_F("error", forged)), &line, &entry);
    EXPECT(!contains(buf_str(&line), (str){&esc, 1}));
    EXPECT_STR_EQ(buf_str(&entry.fields[0].key), STR("error"));
    EXPECT_STR_EQ(buf_str(&entry.fields[0].value), forged);
    logline_entry_drop(&entry);
    buf_drop(&line);
    buf_drop(&text);
}

TEST(an_empty_value_still_reads_as_a_field) {
    struct buf line = SHOWS_REMOTE_BUF;
    struct logline_entry entry;
    logged(logline_level_info, STR("e"), SHOWS_REMOTE_FIELDS(SHOWS_REMOTE_F("reason", STR(""))), &line, &entry);
    str l = buf_str(&line);
    str tail = STR(" e reason=\"\" role=client");
    CHECK_GE(l.len, tail.len);
    EXPECT_STR_EQ(str_slice(l, l.len - tail.len, tail.len), tail);
    logline_entry_drop(&entry);
    buf_drop(&line);
}

TEST(secrets_never_reach_a_line) {
    static const str leaks[] = {STR("token=hunter2 next"), STR("Authorization: Bearer hunter2"),
                                STR("https://user:hunter2@nas.example/share"),
                                STR("GET https://blob.example/a.mkv?sv=1&sig=hunter2")};
    for (size_t i = 0; i < sizeof leaks / sizeof leaks[0]; i++) {
        struct buf line = SHOWS_REMOTE_BUF;
        struct logline_entry entry;
        logged(logline_level_error, STR("failed"), SHOWS_REMOTE_FIELDS(SHOWS_REMOTE_F("error", leaks[i])), &line,
               &entry);
        EXPECT(!contains(buf_str(&line), STR("hunter2")));
        logline_entry_drop(&entry);
        buf_drop(&line);
    }
}

TEST(what_a_failure_needs_survives_masking) {
    static const str plain[] = {
        STR("Permission denied (publickey,password,keyboard-interactive)."),
        STR("C:\\Program Files\\at-home\\shows-remote\\current\\shows-remote.exe"),
        STR("Could not resolve hostname upstairspc: No such host is known."),
        STR("show_id: 3fa85f64-5717-4562-b3fc-2c963f66afa6"),
        STR("http://127.0.0.1:45831/status"),
    };
    for (size_t i = 0; i < sizeof plain / sizeof plain[0]; i++) {
        struct buf line = SHOWS_REMOTE_BUF;
        struct logline_entry entry;
        logged(logline_level_error, STR("failed"), SHOWS_REMOTE_FIELDS(SHOWS_REMOTE_F("error", plain[i])), &line,
               &entry);
        EXPECT_STR_EQ(buf_str(&entry.fields[0].value), plain[i]);
        logline_entry_drop(&entry);
        buf_drop(&line);
    }
}

TEST(a_value_is_capped_on_a_character_boundary) {
    struct buf text = SHOWS_REMOTE_BUF, out = SHOWS_REMOTE_BUF;
    for (size_t i = 0; i < 1024; i++) {
        buf_put(&text, STR("é "));
    }
    shows_remote_capped(buf_str(&text), &out);
    str o = buf_str(&out);
    str ellipsis = STR("…");
    CHECK_GE(o.len, ellipsis.len);
    EXPECT_STR_EQ(str_slice(o, o.len - ellipsis.len, ellipsis.len), ellipsis);
    size_t chars = 0;
    for (size_t i = 0; i < o.len; i++) {
        if (((unsigned char)o.ptr[i] & 0xC0) != 0x80) {
            chars++;
        }
    }
    EXPECT_EQ(chars, 1024U + 1);
    buf_drop(&text);
    buf_drop(&out);
}

TEST(a_log_it_cant_open_is_said) {
    struct buf folder = SHOWS_REMOTE_BUF, blocker = SHOWS_REMOTE_BUF, under = SHOWS_REMOTE_BUF,
               logs = SHOWS_REMOTE_BUF, fine = SHOWS_REMOTE_BUF;
    folder_new(&folder, "open");
    platform_path_join(&blocker, buf_str(&folder), STR("file"));
    struct error err;
    struct platform_file f;
    CHECK_EQ(platform_file_open(buf_str(&blocker), platform_open_create, &f, &err), status_ok);
    platform_file_close(&f);
    platform_path_join(&under, buf_str(&blocker), STR("shows-remote.log"));
    EXPECT_EQ(shows_remote_log_writable(buf_str(&under), &err), status_failed);
    platform_path_join(&logs, buf_str(&folder), STR("logs"));
    platform_path_join(&fine, buf_str(&logs), STR("shows-remote.log"));
    EXPECT_EQ(shows_remote_log_writable(buf_str(&fine), &err), status_ok);
    (void)platform_file_remove(buf_str(&fine), &err);
    (void)platform_dir_remove(buf_str(&logs), &err);
    (void)platform_file_remove(buf_str(&blocker), &err);
    (void)platform_dir_remove(buf_str(&folder), &err);
    buf_drop(&folder);
    buf_drop(&blocker);
    buf_drop(&under);
    buf_drop(&logs);
    buf_drop(&fine);
}
