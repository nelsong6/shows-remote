// The app log, %LOCALAPPDATA%\shows-remote\shows-remote.log, whose lines ix keeps for good
// (at-home-tools docs/app-logs.md). Each line is the house's one log line, written by logline
// (AHT-204): the time with milliseconds and its zone, the pid, info, warn or error, the event as the
// message (connection-lost, ...), then the event's fields and role=. logline opens and closes the
// file for each line and moves it to shows-remote.log.old past 1 MiB.
//
// Nothing here reaches a terminal or a pipe: stdout and stderr belong to the full-screen UI. A log
// that can't be opened is reported by the info panel instead. The file is the default one until
// the world hands every role its log path (kb world-owns-every-log); the tests name their own with
// shows_remote_log_use (the Rust read SHOWS_REMOTE_LOG, dropped by ruling 21).
#include "internal.h"

// Long enough for a failure's whole message.
enum : size_t { LOG_MAX_VALUE = 1024, LOG_FIELDS = 8 };

// One log for the process, held open while any run has it: `shows-remote pause` typed in a shell runs beside the open
// remote, whose own threads write lines meanwhile.
static struct platform_mutex log_lock = PLATFORM_MUTEX_INIT;
static struct logline_logger log_logger;
static struct buf log_role, log_failure, log_named;
static size_t log_openers;
static bool log_has_failure, log_is_named;

// Where the log goes when nobody named a file: logline::Logger::open("shows-remote", ...).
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

void shows_remote_log_use(str path) {
    buf_drop(&log_named);
    log_named = SHOWS_REMOTE_BUF;
    buf_put(&log_named, path);
    log_is_named = true;
}

void shows_remote_log_close(void) {
    platform_mutex_lock(&log_lock);
    if (log_openers > 0 && --log_openers == 0) {
        logline_close(&log_logger);
        buf_drop(&log_role);
        buf_drop(&log_failure);
        buf_drop(&log_named);
        log_has_failure = false;
        log_is_named = false;
    }
    platform_mutex_unlock(&log_lock);
}

void shows_remote_log_open(str role) {
    platform_mutex_lock(&log_lock);
    if (log_openers++ > 0) {
        platform_mutex_unlock(&log_lock);
        return;
    }
    struct buf path = SHOWS_REMOTE_BUF;
    bool found = true;
    if (log_is_named) {
        buf_put(&path, buf_str(&log_named));
    } else {
        found = log_default_path(&path);
    }
    log_role = SHOWS_REMOTE_BUF;
    buf_put(&log_role, role);
    log_failure = SHOWS_REMOTE_BUF;
    struct error err;
    if (!found) {
        buf_put(&log_failure, STR("this PC has no LOCALAPPDATA or HOME"));
        log_has_failure = true;
    } else if (platform_file_appendable(buf_str(&path), &err) != status_ok) {
        buf_put(&log_failure, error_text(&err));
        log_has_failure = true;
    }
    logline_logger_open(&log_logger, buf_str(&path));
    buf_drop(&path);
    platform_mutex_unlock(&log_lock);
}

void shows_remote_log_status(struct buf *out) {
    platform_mutex_lock(&log_lock);
    if (log_openers == 0) {
        buf_put(out, STR("logging did not start"));
    } else {
        str path = logline_path(&log_logger);
        buf_put(out, path.len > 0 ? path : STR("no log file"));
        if (log_has_failure) {
            buf_format(out, " (not writing: %.*s)", (int)log_failure.len, log_failure.ptr);
        }
    }
    platform_mutex_unlock(&log_lock);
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
    platform_mutex_lock(&log_lock);
    if (log_openers > 0) {
        shows_remote_log_to(&log_logger, buf_str(&log_role), level, event, fields, count);
    }
    platform_mutex_unlock(&log_lock);
}
