// The app log, %LOCALAPPDATA%\shows-remote\shows-remote.log, whose lines ix keeps for good
// (at-home-tools docs/app-logs.md). Each line is the house's one log line, written by logline
// (AHT-204): the time with milliseconds and its zone, the pid, info, warn or error, the event as the
// message (connection-lost, ...), then the event's fields and role=. logline opens and closes the
// file for each line and moves it to shows-remote.log.old past 1 MiB.
//
// Nothing here reaches a terminal or a pipe: stdout and stderr belong to the full-screen UI. A log
// that can't be opened is reported by the info panel instead.
#include "internal.h"

// Long enough for a failure's whole message.
enum : size_t { LOG_MAX_VALUE = 1024, LOG_FIELDS = 8 };

static struct logline_logger log_logger;

// Where the log goes; false when this PC has no place for it.
static bool log_default_path(struct buf *out) {
    struct buf dir = SHOWS_REMOTE_BUF;
#ifdef _WIN32
    bool found = platform_env(platform_env_localappdata, &dir) && dir.len > 0;
#else
    bool found = platform_env(platform_env_xdg_cache, &dir) && dir.len > 0;
    if (!found) {
        struct buf home = SHOWS_REMOTE_BUF;
        found = platform_env(platform_env_home, &home) && home.len > 0;
        if (found) {
            buf_clear(&dir);
            platform_path_join(&dir, buf_str(&home), STR(".cache"));
        }
        buf_drop(&home);
    }
#endif
    if (found) {
        struct buf folder = SHOWS_REMOTE_BUF;
        platform_path_join(&folder, buf_str(&dir), STR("shows-remote"));
        platform_path_join(out, buf_str(&folder), STR("shows-remote.log"));
        buf_drop(&folder);
    }
    buf_drop(&dir);
    return found;
}

void shows_remote_log_open(void) {
    struct buf path = SHOWS_REMOTE_BUF;
    (void)log_default_path(&path);
    logline_open_kept(&log_logger, buf_str(&path));
    buf_drop(&path);
}

void shows_remote_log_status(struct buf *out) {
    str path = logline_path(&log_logger);
    if (path.len == 0) {
        buf_put(out, STR("no log file"));
        return;
    }
    buf_put(out, path);
    struct error err;
    if (platform_file_appendable(path, &err) != status_ok) {
        buf_format(out, " (not writing: %s)", err.text);
    }
}

void shows_remote_capped(str text, struct buf *out) {
    size_t at = 0;
    for (size_t chars = 0; at < text.len && chars < LOG_MAX_VALUE; chars++) {
        (void)utf8_next(text, &at);
    }
    buf_put(out, str_slice(text, 0, at));
    if (at < text.len) {
        buf_put(out, STR("…"));
    }
}

void shows_remote_log_to(struct logline_logger *logger, str role, enum logline_level level, str event,
                         const struct logline_field *fields, size_t count) {
    if (count + 1 > LOG_FIELDS) {
        fault("shows-remote: an event logged with %zu fields", count);
    }
    struct buf values[LOG_FIELDS];
    struct logline_field line[LOG_FIELDS];
    for (size_t i = 0; i < count; i++) {
        struct buf redacted = SHOWS_REMOTE_BUF;
        logline_redact(fields[i].value, &redacted);
        values[i] = SHOWS_REMOTE_BUF;
        shows_remote_capped(buf_str(&redacted), &values[i]);
        buf_drop(&redacted);
        line[i] = (struct logline_field){fields[i].key, buf_str(&values[i])};
    }
    line[count] = (struct logline_field){STR("role"), role};
    logline_log(logger, level, event, line, count + 1);
    for (size_t i = 0; i < count; i++) {
        buf_drop(&values[i]);
    }
}

void shows_remote_log(enum logline_level level, str event, const struct logline_field *fields, size_t count) {
    if (logline_path(&log_logger).len > 0) {
        shows_remote_log_to(&log_logger, STR("client"), level, event, fields, count);
    }
}
