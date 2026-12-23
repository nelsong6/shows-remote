// The remote as its command line asks: shows-remote's main, and the shows-remote role of the
// world. A command (status, play, ...) runs once against this PC's Shows and prints what came back;
// no command opens the full-screen remote. Another PC's player is not reached (SES-1020).
#include "internal.h"

#include <one_copy.h>
#include <stdio.h>

#define SHOWS_REMOTE_AFTER_HELP                                                                                      \
    "Examples:\n  shows-remote\n  shows-remote play\n  shows-remote play \"The Simpsons\"\n  "                        \
    "shows-remote status --json\n\nNo arguments opens the remote. Shows must already be open on this PC. Another "    \
    "PC's player can't be driven from here: run shows-remote on that PC."

struct remote_values {
    str show;
    str name;
    double seconds;
    double level;
    bool json;
    bool restore;
};

enum remote_action : uint8_t {
    remote_interactive,
    remote_preview,
    remote_status,
    remote_queue,
    remote_play,
    remote_pause,
    remote_fullscreen,
    remote_playlist,
    remote_skip,
    remote_previous,
    remote_defer,
    remote_seek,
    remote_volume,
};

static const struct decl_arg remote_play_args[] = {
    {.kind = decl_arg_str, .value_name = "SHOW", .flags = DECL_OPTIONAL, .offset = offsetof(struct remote_values, show)},
};
static const struct decl_arg remote_playlist_args[] = {
    {.kind = decl_arg_str, .value_name = "NAME", .offset = offsetof(struct remote_values, name)},
};
static const struct decl_arg remote_seek_args[] = {
    {.kind = decl_arg_f64, .value_name = "SECONDS", .flags = DECL_HYPHEN_VALUES,
     .offset = offsetof(struct remote_values, seconds)},
};
static const struct decl_arg remote_volume_args[] = {
    {.kind = decl_arg_f64, .value_name = "LEVEL", .offset = offsetof(struct remote_values, level)},
};

static const struct decl_command remote_actions[] = {
    {.name = "preview", .about = "Capture one ASCII video frame without changing playback", .id = remote_preview},
    {.name = "status", .about = "Show the current playback state", .id = remote_status},
    {.name = "queue", .about = "List the current round and show IDs", .id = remote_queue},
    {.name = "play",
     .about = "Resume playback, or navigate to a show in the current round",
     .args = remote_play_args,
     .arg_count = 1,
     .id = remote_play},
    {.name = "pause", .about = "Pause playback (safe to repeat)", .id = remote_pause},
    {.name = "fullscreen", .about = "Toggle fullscreen on the controlled TV, leaving playback unchanged",
     .id = remote_fullscreen},
    {.name = "playlist",
     .about = "Play another playlist, from where it was left",
     .args = remote_playlist_args,
     .arg_count = 1,
     .id = remote_playlist},
    {.name = "skip", .about = "Mark the current episode watched and move forward", .id = remote_skip},
    {.name = "previous", .about = "Navigate back without marking watched", .id = remote_previous},
    {.name = "defer", .about = "Move this episode to the back of its show's queue without marking watched",
     .id = remote_defer},
    {.name = "seek", .about = "Seek by a relative number of seconds", .args = remote_seek_args, .arg_count = 1,
     .id = remote_seek},
    {.name = "volume", .about = "Set volume from 0 to 130", .args = remote_volume_args, .arg_count = 1,
     .id = remote_volume},
};

static const struct decl_arg remote_args[] = {
    {.kind = decl_arg_switch, .long_name = "json", .help = "Print the result as JSON (requires a command)",
     .flags = DECL_GLOBAL, .offset = offsetof(struct remote_values, json)},
    {.kind = decl_arg_switch, .long_name = "restore",
     .help = "Open the remote as its save left it, after a release or a crash",
     .offset = offsetof(struct remote_values, restore)},
};

// ---- where a run writes

STATUS static enum status remote_write(const struct shows_remote_io *io, bool to_err, str text, struct error *err) {
    struct buf *b = to_err ? io->errout : io->out;
    if (b != nullptr) {
        buf_put(b, text);
        return status_ok;
    }
    return to_err ? platform_stderr_write(text, err) : platform_stdout_write(text, err);
}

// ---- printing a result

static void remote_status_text(yyjson_val *status, struct buf *out) {
    yyjson_val *playback = shows_remote_get(status, "playback");
    str phase = shows_remote_text(shows_remote_get(status, "phase"));
    str message = shows_remote_text(shows_remote_get(status, "message"));
    buf_format(out, "%.*s — %.*s\n", (int)phase.len, phase.ptr, (int)message.len, message.ptr);
    str show = shows_remote_text(shows_remote_get(shows_remote_current(status), "show_name"));
    buf_format(out, "%.*s | ", (int)show.len, show.ptr);
    shows_remote_clock(shows_remote_get(playback, "time_pos"), out);
    buf_put(out, STR(" / "));
    shows_remote_clock(shows_remote_get(playback, "duration"), out);
    buf_put(out, shows_remote_is_true(shows_remote_get(playback, "paused")) ? STR(" | paused | volume ")
                                                                           : STR(" | playing | volume "));
    shows_remote_display(shows_remote_get(playback, "volume"), out);
    buf_put_byte(out, '\n');
    yyjson_val *alerts = shows_remote_get(status, "alerts");
    for (size_t i = 0; i < shows_remote_len(alerts); i++) {
        str alert = shows_remote_text(shows_remote_get(shows_remote_at(alerts, i), "message"));
        buf_format(out, "%.*s\n", (int)alert.len, alert.ptr);
    }
}

STATUS static enum status remote_preview_text(str result, struct buf *out, struct error *err) {
    struct shows_control_preview p = {0};
    if (decl_json_read(&shows_control_preview_decl, result, &p, alloc_heap(), err) != status_ok) {
        return status_failed;
    }
    enum status st = shows_control_preview_validate(&p, err);
    if (st == status_ok) {
        struct shows_control_rows rows;
        shows_control_preview_fit(&p, 100, 40, alloc_heap(), &rows);
        for (size_t i = 0; i < rows.len; i++) {
            buf_put(out, buf_str(&rows.items[i]));
            buf_put_byte(out, '\n');
        }
        shows_control_rows_drop(&rows);
    }
    decl_drop(&shows_control_preview_decl, &p);
    return st;
}

STATUS static enum status remote_print(const struct shows_remote_io *io, bool json, enum shows_control_action action,
                                       str result, struct error *err) {
    struct shows_remote_json j;
    if (shows_remote_json_parse(result, &j, err) != status_ok) {
        return status_failed;
    }
    yyjson_val *value = shows_remote_json_root(&j);
    struct buf out = SHOWS_REMOTE_BUF;
    enum status st = status_ok;
    if (json) {
        struct decl_json_writer w;
        decl_json_writer_init(&w, &out, decl_json_pretty);
        shows_remote_json_write(value, &w);
        buf_put_byte(&out, '\n');
    } else {
        buf_put(&out, STR("Local Shows"));
        buf_put_byte(&out, '\n');
        if (action == SHOWS_CONTROL_STATUS) {
            remote_status_text(value, &out);
        } else if (action == SHOWS_CONTROL_PREVIEW) {
            st = remote_preview_text(result, &out, err);
        } else if (action == SHOWS_CONTROL_QUEUE) {
            for (size_t i = 0; i < shows_remote_len(value); i++) {
                yyjson_val *entry = shows_remote_at(value, i);
                str name = shows_remote_text(shows_remote_get(entry, "show_name"));
                str id = shows_remote_text(shows_remote_get(entry, "show_id"));
                buf_format(&out, "%2zu. %.*s  [%.*s]\n", i + 1, (int)name.len, name.ptr, (int)id.len, id.ptr);
            }
        } else {
            buf_put(&out, shows_remote_text(shows_remote_get(value, "message")));
            buf_put_byte(&out, '\n');
        }
    }
    if (st == status_ok) {
        st = remote_write(io, false, buf_str(&out), err);
    }
    buf_drop(&out);
    shows_remote_json_drop(&j);
    return st;
}

// ---- the two ways to run

STATUS static enum status remote_interactive_open(struct shows_remote_saving *saving,
                                                  const struct shows_remote_now *restored, struct error *err) {
    // The view and the show a restore brings back.
    struct shows_remote_resume resume = {.saving = saving};
    if (restored != nullptr) {
        resume.video = restored->video;
        resume.show = restored->show;
    }
    return shows_remote_ui_run(&resume, err);
}

STATUS static enum status remote_interactive_held(const struct remote_values *v, struct error *err);

STATUS static enum status remote_interactive_run(const struct remote_values *v, struct error *err) {
    // One remote at a time: the at menu brings its one window back, and a picker opened some
    // other way fails saying so before it touches the terminal. Commands (status --json, play,
    // ...) never take the lock: scripts and Claude sessions run them while the remote is open.
    // A refused copy never ends the process, which in the world is every app's (kb
    // c-world-is-one-process), and the lock is let go when the remote closes, so the world's next
    // run opens.
    struct buf folder = SHOWS_REMOTE_BUF;
    // The environment one-copy chooses its folder from, which one-copy doesn't read itself.
    struct buf runtime = SHOWS_REMOTE_BUF, cache = SHOWS_REMOTE_BUF, home = SHOWS_REMOTE_BUF;
    (void)platform_env(platform_env_xdg_runtime, &runtime);
    (void)platform_env(platform_env_xdg_cache, &cache);
    (void)platform_env(platform_env_home, &home);
    one_copy_folder(&folder, buf_str(&runtime), buf_str(&cache), buf_str(&home));
    buf_drop(&home);
    buf_drop(&cache);
    buf_drop(&runtime);
    struct one_copy_lock lock;
    enum one_copy_why why = one_copy_os;
    struct error e;
    enum status got = one_copy_claim(STR(SHOWS_REMOTE_ROLE), (struct one_copy_place){.scope = STR(""), .folder = buf_str(&folder)},
                                     &lock, &why, &e);
    buf_drop(&folder);
    if (got != status_ok && why == one_copy_already_open) {
        error_set(err, "another copy is already open");
        return status_failed;
    }
    if (got != status_ok) {
        // A lock that can't be checked never keeps him out of his app: logged, and the remote opens.
        SHOWS_REMOTE_WARN("one-copy-unchecked", SHOWS_REMOTE_F("error", error_text(&e)));
    }
    enum status st = remote_interactive_held(v, err);
    shows_remote_ready_finish();
    one_copy_drop(&lock);
    return st;
}

STATUS static enum status remote_interactive_held(const struct remote_values *v, struct error *err) {
    enum status st;
    // The save, opened once this copy holds the lock, so a second copy never takes it: with
    // --restore, or when he never quit the last one (a release, a crash), it brings back the remote as it was.
    struct shows_remote_saving saving;
    struct shows_remote_now restored;
    bool has_restored = false;
    struct error save_err;
    bool saving_open = shows_remote_saving_open(STR(""), true, &saving, &restored, &has_restored, &save_err) ==
                       status_ok;
    has_restored = has_restored && (v->restore || restored.open);
    if (!saving_open) {
        SHOWS_REMOTE_WARN("no-save-this-run", SHOWS_REMOTE_F("error", error_text(&save_err)));
    }
    st = remote_interactive_open(saving_open ? &saving : nullptr, has_restored ? &restored : nullptr, err);
    shows_remote_saving_close(&saving);
    return st;
}

// The command the action names, its show resolved through the player's status.
STATUS static enum status remote_command(struct shows_remote_session *session, int id, const struct remote_values *v,
                                         struct shows_control_command *out, struct error *err) {
    static const enum shows_control_action plain[] = {
        [remote_preview] = SHOWS_CONTROL_PREVIEW,       [remote_status] = SHOWS_CONTROL_STATUS,
        [remote_queue] = SHOWS_CONTROL_QUEUE,           [remote_play] = SHOWS_CONTROL_PLAY,
        [remote_pause] = SHOWS_CONTROL_PAUSE,           [remote_fullscreen] = SHOWS_CONTROL_FULLSCREEN,
        [remote_playlist] = SHOWS_CONTROL_SELECT_PLAYLIST, [remote_skip] = SHOWS_CONTROL_SKIP,
        [remote_previous] = SHOWS_CONTROL_PREVIOUS,     [remote_defer] = SHOWS_CONTROL_DEFER,
        [remote_seek] = SHOWS_CONTROL_SEEK,             [remote_volume] = SHOWS_CONTROL_VOLUME,
    };
    if (id == remote_play && v->show.ptr != nullptr) {
        struct shows_control_command status = shows_remote_command(SHOWS_CONTROL_STATUS, 0, STR(""));
        struct buf result = SHOWS_REMOTE_BUF, show = SHOWS_REMOTE_BUF;
        enum status st = shows_remote_session_call(session, &status, &result, err);
        shows_control_command_drop(&status);
        if (st == status_ok) {
            st = shows_control_resolve_show(buf_str(&result), v->show, &show, err);
        }
        if (st == status_ok) {
            *out = shows_remote_command(SHOWS_CONTROL_PLAY_SHOW, 0, buf_str(&show));
        }
        buf_drop(&result);
        buf_drop(&show);
        return st;
    }
    double number = id == remote_seek ? v->seconds : id == remote_volume ? v->level : 0;
    *out = shows_remote_command(plain[id], number, id == remote_playlist ? v->name : STR(""));
    return status_ok;
}

STATUS static enum status remote_command_run(const struct shows_remote_io *io, int id, const struct remote_values *v,
                                             struct error *err) {
    struct shows_remote_session *session;
    if (shows_remote_session_connect(&session, err) != status_ok) {
        return status_failed;
    }
    struct shows_control_command command;
    enum status st = remote_command(session, id, v, &command, err);
    if (st == status_ok) {
        struct buf result = SHOWS_REMOTE_BUF;
        st = shows_control_command_validate(&command, err);
        if (st == status_ok) {
            st = shows_remote_session_call(session, &command, &result, err);
        }
        if (st == status_ok) {
            st = remote_print(io, v->json, command.action, buf_str(&result), err);
        }
        buf_drop(&result);
        shows_control_command_drop(&command);
    }
    shows_remote_session_close(session);
    return st;
}

STATUS static enum status remote_run(const struct shows_remote_io *io, int id, const struct remote_values *v,
                                     struct error *err) {
    shows_remote_log_open(STR("client"));
    bool interactive = id == remote_interactive;
    SHOWS_REMOTE_INFO("start", SHOWS_REMOTE_F("version", buildinfo_version()),
                      SHOWS_REMOTE_F("mode", interactive ? STR("interactive") : STR("command")));
    if (interactive && (v->json || !io->terminal)) {
        error_set(err,
                  "The interactive remote needs a terminal. Use a command such as status --json for scripts.");
        return status_failed;
    }
    return interactive ? remote_interactive_run(v, err) : remote_command_run(io, id, v, err);
}

int shows_remote_run_with(const str *args, size_t count, const struct shows_remote_io *io) {
    char version[128];
    str release = buildinfo_version();
    (void)snprintf(version, sizeof version, "%.*s", (int)release.len, release.ptr);
    const struct decl_command command = {
        .name = "shows-remote",
        .about = "Control the running Shows desktop on this PC.",
        .version = version,
        .style = decl_style_gnu,
        .args = remote_args,
        .arg_count = sizeof remote_args / sizeof remote_args[0],
        .subcommands = remote_actions,
        .subcommand_count = sizeof remote_actions / sizeof remote_actions[0],
        .id = remote_interactive,
    };
    struct remote_values v = {0};
    struct decl_parsed parsed;
    struct error err;
    if (decl_args_parse(&command, count, args, &v, alloc_heap(), &parsed, &err) != status_ok) {
        fault("shows-remote: its command line table is wrong: %.*s", (int)error_text(&err).len, error_text(&err).ptr);
    }
    if (parsed.exit) {
        // clap's after_help, which decl has no field for, ends the top command's help.
        if (parsed.code == 0 && parsed.command == &command && str_find(buf_str(&parsed.text), STR("Usage:")) <
                                                                   parsed.text.len) {
            buf_put(&parsed.text, STR("\n" SHOWS_REMOTE_AFTER_HELP "\n"));
        }
        (void)remote_write(io, parsed.stream == decl_stderr, buf_str(&parsed.text), &err);
        int code = parsed.code;
        decl_parsed_drop(&parsed);
        return code;
    }
    int id = parsed.command->id;
    decl_parsed_drop(&parsed);
    enum status st = remote_run(io, id, &v, &err);
    if (st == status_ok) {
        shows_remote_log(logline_level_info, STR("exit"), nullptr, 0);
        shows_remote_log_close();
        return 0;
    }
    SHOWS_REMOTE_ERROR("exit", SHOWS_REMOTE_F("error", error_text(&err)));
    shows_remote_log_close();
    struct buf message = SHOWS_REMOTE_BUF;
    buf_format(&message, "shows-remote: %.*s\n", (int)error_text(&err).len, error_text(&err).ptr);
    (void)remote_write(io, true, buf_str(&message), &err);
    buf_drop(&message);
    return 1;
}

int shows_remote_run(const str *args, size_t count) {
    // The remote draws in its pane and is given its keys there, whatever this process's own streams are: after a move
    // they are no terminal. Only an output its starter handed it (a file, a pipe) says otherwise.
    struct lang_world *world = lang_world_current();
    const struct lang_app_caller *caller = world != nullptr ? lang_world_app_caller(world) : nullptr;
    bool pane = caller != nullptr && caller->has_pane;
    bool out = platform_tty_stdout_is_terminal() || (pane && platform_stdio_handed(platform_std_out) == nullptr);
    struct shows_remote_io io = {.terminal = out && (pane || platform_tty_is_terminal())};
    return shows_remote_run_with(args, count, &io);
}
