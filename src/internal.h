// shows-remote's own parts, shared by its files and its tests: JSON values, the app log, the
// connection to a player, the sign-in, the pickers, readiness, discovery, the info panel and the
// terminal UI.
#ifndef SHOWS_REMOTE_INTERNAL_H
#define SHOWS_REMOTE_INTERNAL_H

#include <stdatomic.h>
#include <sessions/calls_picker.h>
#include <sessions/door.h>
#include <stddef.h>
#include <stdint.h>

#include <authclient.h>
#include <base.h>
#include <base/utf8.h>
#include <buildinfo.h>
#include <decl.h>
#include <language.h>
#include <logline.h>
#include <platform.h>
#include <save.h>
#include <shows_control.h>
#include <tui.h>
#include <tui_event.h>
#include <tui_native.h>
#include <tui_term.h>
#include <tui_widgets.h>
#include <yyjson.h>

#include "shows_remote.h"

// A buf from the heap, empty.
#define SHOWS_REMOTE_BUF ((struct buf){.a = alloc_heap()})

// ---- JSON values (json.c): the Rust's serde_json::Value, looked into with yyjson

// A JSON value read from text: the text, as decl read it (for serde_json's words when it is
// broken), and yyjson's tree over it.
struct shows_remote_json {
    struct buf text;
    yyjson_doc *doc;
    yyjson_alc alc;
};

STATUS enum status shows_remote_json_parse(str text, struct shows_remote_json *out, struct error *err);
void shows_remote_json_drop(struct shows_remote_json *j);
// The root, or nullptr for a value never read (the Rust's Value::Null).
yyjson_val *shows_remote_json_root(const struct shows_remote_json *j);
// value[key] and value[i], nullptr when there is none (serde_json's index of a missing field).
yyjson_val *shows_remote_get(yyjson_val *v, const char *key);
yyjson_val *shows_remote_at(yyjson_val *v, size_t i);
// A string's text; "—" for anything else (lib.rs's text).
str shows_remote_text(yyjson_val *v);
// A string's text, or false.
bool shows_remote_str(yyjson_val *v, str *out);
// Whether the value is true (value == true).
bool shows_remote_is_true(yyjson_val *v);
// as_u64().unwrap_or(or).
uint64_t shows_remote_u64_or(yyjson_val *v, uint64_t or);
// as_f64(): any number.
bool shows_remote_f64(yyjson_val *v, double *out);
// An array's length, 0 for anything else.
size_t shows_remote_len(yyjson_val *v);
// The status's current entry: round[round_pos].
yyjson_val *shows_remote_current(yyjson_val *status);
// m:ss of a number of seconds, 0:00 for anything else (lib.rs's clock), appended to out.
void shows_remote_clock(yyjson_val *v, struct buf *out);
// The value as serde_json's Display writes it (compact JSON; null for a missing one), appended.
void shows_remote_display(yyjson_val *v, struct buf *out);
// The value written by w (pretty or compact), in its own key order.
void shows_remote_json_write(yyjson_val *v, struct decl_json_writer *w);
// A number in decimal, into out (at least 24 bytes); its text.
str shows_remote_u64_text(uint64_t n, char *out);

// ---- the app log (log.c)
//
// %LOCALAPPDATA%\shows-remote\shows-remote.log, which log-ship sends to the pile. Each line is the
// house's one line (logline): the event as the message, its fields, then role=. Every value goes
// through logline's redact and is capped. Nothing here reaches a terminal or a pipe.

// Starts logging for this run as role. Until it is called, as in unit tests, events go nowhere.
void shows_remote_log_open(str role);
// Logs to path from the next open on: the tests' own file (the Rust read SHOWS_REMOTE_LOG, which
// the port dropped: ruling 21).
void shows_remote_log_use(str path);
// Stops logging and forgets a named path.
void shows_remote_log_close(void);
// The info panel's line: where the log is, or why nothing is reaching it, appended to out.
void shows_remote_log_status(struct buf *out);
void shows_remote_log(enum logline_level level, str event, const struct logline_field *fields, size_t count);
// One line to logger, whatever was opened: the fields redacted and capped, then role.
void shows_remote_log_to(struct logline_logger *logger, str role, enum logline_level level, str event,
                         const struct logline_field *fields, size_t count);
// A value cut to 1024 characters, with … after a cut, appended to out.
void shows_remote_capped(str text, struct buf *out);
// Whether the log at path can be added to; err says why not.
STATUS enum status shows_remote_log_writable(str path, struct error *err);

#define SHOWS_REMOTE_FIELDS(...)                                                                                      \
    (const struct logline_field[]){__VA_ARGS__},                                                                       \
        sizeof((const struct logline_field[]){__VA_ARGS__}) / sizeof(struct logline_field)
#define SHOWS_REMOTE_INFO(event, ...) shows_remote_log(logline_level_info, STR(event), SHOWS_REMOTE_FIELDS(__VA_ARGS__))
#define SHOWS_REMOTE_WARN(event, ...) shows_remote_log(logline_level_warn, STR(event), SHOWS_REMOTE_FIELDS(__VA_ARGS__))
#define SHOWS_REMOTE_ERROR(event, ...)                                                                                 \
    shows_remote_log(logline_level_error, STR(event), SHOWS_REMOTE_FIELDS(__VA_ARGS__))
#define SHOWS_REMOTE_F(key, value) ((struct logline_field){STR(key), (value)})

// ---- the connection to a player (transport.c)

// How long a command waits for its answer.
enum : uint64_t { SHOWS_REMOTE_REQUEST_TIMEOUT_MS = 12000 };

bool shows_remote_valid_host(str host);
// The playback fields worth a line when they change, appended to out: never the clock.
void shows_remote_playback_state(yyjson_val *status, struct buf *out);
// What a reply came back as, never its body, appended to out.
void shows_remote_reply_summary(yyjson_val *value, struct buf *out);
// A command as the Rust's Debug wrote it (Pause, Seek { seconds: -10.0 }), appended to out.
void shows_remote_command_label(const struct shows_control_command *c, struct buf *out);
// A copy of a command, and a frame, that the copy owns.
void shows_remote_command_copy(const struct shows_control_command *from, struct shows_control_command *to);
struct shows_control_command shows_remote_command(enum shows_control_action action, double number, str text);

// Logs what came back for each request; a preview only when its outcome changes.
struct shows_remote_replies {
    struct buf target;
    struct buf preview_error;
    bool has_preview;
    bool preview_ok;
};

void shows_remote_replies_init(struct shows_remote_replies *r, str target);
void shows_remote_replies_drop(struct shows_remote_replies *r);
// Whether a preview's outcome (ok, or the error's text) differs from the last one.
bool shows_remote_preview_changed(struct shows_remote_replies *r, bool ok, str error);
// Logs a reply (ok: text is its JSON) or a rejection (text is the error).
void shows_remote_replies_logged(struct shows_remote_replies *r, uint64_t id, const struct shows_control_command *c,
                                 uint64_t began_ms, bool ok, str text);

// One connection to a player: a worker runs commands in order, and a second thread follows the
// player's status stream once something asks to watch. Its frames reach events.
struct shows_remote_session;

STATUS enum status shows_remote_session_connect(str host, bool local, struct shows_remote_session **out,
                                                struct error *err);
// Sends a command; its id in *id.
STATUS enum status shows_remote_session_send(struct shows_remote_session *s, const struct shows_control_command *c,
                                             uint64_t *id, struct error *err);
// The next frame, if one came: the caller drops it.
bool shows_remote_session_try_recv(struct shows_remote_session *s, struct shows_control_frame *out);
// Sends a command and waits for its answer (JSON) or failure.
STATUS enum status shows_remote_session_call(struct shows_remote_session *s, const struct shows_control_command *c,
                                             struct buf *out, struct error *err);
// Ends the session: its requests are cancelled, its threads joined, and nothing more is logged
// but "closed".
void shows_remote_session_close(struct shows_remote_session *s);

// ---- the sign-in (token.c)

// A token and when it runs out (Unix seconds), held for a process's requests.
struct shows_remote_held {
    struct platform_mutex lock;
    struct buf token;
    uint64_t expires;
    bool has;
    atomic_bool renewing;
    struct platform_thread *renewal;
};

typedef enum status shows_remote_sign_in_fn(void *ctx, struct buf *token, uint64_t *expires, struct error *err);

void shows_remote_held_init(struct shows_remote_held *h);
// Joins a renewal under way and gives everything back.
void shows_remote_held_drop(struct shows_remote_held *h);
void shows_remote_held_set(struct shows_remote_held *h, str token, uint64_t expires);
// The held token while it has time left, else a new one from sign_in, appended to out.
STATUS enum status shows_remote_token_current(struct shows_remote_held *h, shows_remote_sign_in_fn *sign_in,
                                              void *ctx, struct buf *out, struct error *err);
// Starts fetching the next token on a thread of its own when the held one is near its end and
// none is being fetched; true when it started one.
bool shows_remote_token_renewed_ahead(struct shows_remote_held *h, shows_remote_sign_in_fn *sign_in, void *ctx);
// Waits for a renewal under way.
void shows_remote_token_join(struct shows_remote_held *h);
// A home token's answer (ix/auth-client's st, c and e) as the token and its expiry, or the failure
// said for the remote.
STATUS enum status shows_remote_token_signed(enum status st, const struct authclient_credentials *c,
                                             const struct authclient_error *e, struct buf *token, uint64_t *expires,
                                             struct error *err);
// The OpenBao token for audience shows, as this machine (authclient_home_token).
STATUS enum status shows_remote_token_requested(void *ctx, struct buf *token, uint64_t *expires, struct error *err);
// The sign-in the process's token takes: shows_remote_token_requested, or a test's own.
extern shows_remote_sign_in_fn *shows_remote_sign_in;
// The process's one token, for every connection to another PC (shows-control's token source).
STATUS enum status shows_remote_token_source(void *ctx, struct buf *token, struct error *err);
// Called on each status frame, so an open remote always has a token ready.
void shows_remote_token_renew_ahead(void);
// Waits for a renewal under way and forgets the token: the run's end.
void shows_remote_token_finish(void);

// ---- the pickers (picker.c)

struct shows_remote_choice {
    struct buf id;
    struct buf name;
    struct buf description;
};

struct shows_remote_choices {
    struct shows_remote_choice *items;
    size_t len;
    size_t cap;
};

void shows_remote_choices_push(struct shows_remote_choices *c, str id, str name, str description);
void shows_remote_choices_drop(struct shows_remote_choices *c);
// A row's text with its control characters made spaces, appended to out.
void shows_remote_picker_field(str value, struct buf *out);
// The picker's rows, from the heap, given back with shows_remote_picker_rows_drop.
struct lang_row *shows_remote_picker_rows(const struct shows_remote_choices *c);
void shows_remote_picker_rows_drop(struct lang_row *rows, size_t count);
// How a picker ended: with a choice, with none, or closed by ix itself, which moves to a new build.
enum shows_remote_picked : uint8_t { shows_remote_picked_none, shows_remote_picked_one, shows_remote_picked_withdrawn };

// What was picked; a choice's id is in id.
STATUS enum status shows_remote_picker_picked(const struct sessions_call_picked *answer,
                                              const struct shows_remote_choices *c, struct buf *id,
                                              enum shows_remote_picked *picked, struct error *err);
// Where the pickers open: the run's line to the core, and the pane and run of the app (app, its World on its run
// thread, lang_world_current). Outside ix there is none, which fails.
struct shows_remote_place {
    struct sessions_door_line *line;
    bool has_pane;
    uint32_t pane;
    uint64_t instance;
};
STATUS enum status shows_remote_picker_world(struct lang_world *app, struct shows_remote_place *out, struct error *err);
STATUS enum status shows_remote_picker_select(str title, const struct shows_remote_choices *c, struct buf *id,
                                              enum shows_remote_picked *picked, struct error *err);

// ---- readiness (ready.c)

// The remote's interface is on the terminal: the world is told, once per process, on a thread of
// its own.
void shows_remote_ready_drawn(void *ctx);
// Waits for the telling: the run's end.
void shows_remote_ready_finish(void);

// ---- discovery (discovery.c)

struct shows_remote_target {
    struct buf host;
    bool local;
};

struct shows_remote_targets {
    struct shows_remote_target *items;
    size_t len;
    size_t cap;
};

void shows_remote_targets_drop(struct shows_remote_targets *t);
// The house's PCs (house_pcs.h), by name, each marked local when its Windows name is computer.
void shows_remote_targets_from(str computer, struct shows_remote_targets *out);
// Why a PC can't be controlled, in a person's words.
str shows_remote_unavailable(str error);
// The instance picker: *chosen false when he quit; the target in out (its host the caller's).
STATUS enum status shows_remote_choose(struct shows_remote_target *out, bool *chosen, struct error *err);

// ---- the info panel (info.c)

// The panel's text: buildinfo's lines and the log's.
void shows_remote_info_panel(const struct buildinfo_line *lines, size_t count, str log, struct buf *out);
void shows_remote_info_text(struct buf *out);

// ---- the terminal UI (ui.c)

// One line on the remote's screen, left there while a picker comes over it; this copy is then up (ready.c).
STATUS enum status shows_remote_say(str line, struct error *err);
// The remote while no picker may be up, since ix moves to a new build: one line, waiting for a key, which is the
// remote's stopping spot. The new build starts it again. If ix stays, *again says he chooses on, or quits.
STATUS enum status shows_remote_rest(bool *again, struct error *err);

// What the remote shows and knows.
struct shows_remote_model {
    struct buf target;
    struct buf notice;
    struct buf preview_error;
    struct buf info;
    struct shows_remote_json status; // no root: none yet
    struct buf wanted_show;          // a restore's selected show, taken at the first status
    struct shows_control_preview preview;
    size_t selected;
    uint64_t pending_id, pending_at;
    uint64_t preview_at;
    uint64_t preview_pending_id, preview_pending_at;
    uint64_t preview_attempt;
    bool connected;
    bool has_pending;
    bool visualizer;
    bool has_preview;
    bool has_preview_pending;
    bool has_preview_attempt;
    bool has_preview_error;
    bool has_info;
};

void shows_remote_model_connecting(struct shows_remote_model *m, uint64_t id);
void shows_remote_model_drop(struct shows_remote_model *m);
void shows_remote_model_disconnect(struct shows_remote_model *m, str message);
// Takes in a frame from the session.
void shows_remote_model_receive(struct shows_remote_model *m, const struct shows_control_frame *f);
void shows_remote_model_toggle_visualizer(struct shows_remote_model *m);
bool shows_remote_model_may_request_preview(const struct shows_remote_model *m);
bool shows_remote_model_ready(const struct shows_remote_model *m);
// The ID of the show selected in the round; before the first status, the one a restore asked for.
str shows_remote_model_selected_show(const struct shows_remote_model *m);
size_t shows_remote_model_round_len(const struct shows_remote_model *m);
// The command a key sends, or false.
bool shows_remote_model_control(const struct shows_remote_model *m, struct tui_key_code key,
                                struct shows_control_command *out);
// Draws the remote into the frame.
void shows_remote_draw(struct tui_frame *f, const struct shows_remote_model *m, str target);
// The palette's choices, and the command a palette action sends (or false).
void shows_remote_palette_choices(const struct shows_remote_model *m, struct shows_remote_choices *out);
bool shows_remote_palette_command(const struct shows_remote_model *m, str action, struct shows_control_command *out);
// Draws one frame on the terminal, then says so through drawn.
STATUS enum status shows_remote_show(struct tui_terminal *t, const struct shows_remote_model *m, str target,
                                     void (*drawn)(void *ctx), void *ctx, struct error *err);
// What the remote comes back to after a release or a crash (saved.c), and where it saves.
struct shows_remote_saving;
struct shows_remote_resume {
    struct shows_remote_saving *saving; // nullptr: none this run
    bool video;                         // the ASCII video, not the round
    str show;                           // the show to select at the first status; "" where the player is
};
// The remote on a session it takes; *again true to return to instance selection. It saves after
// each turn that changed what the save holds, and as it ends.
STATUS enum status shows_remote_ui_run(struct shows_remote_session *session, str target, bool local,
                                       const struct shows_remote_resume *resume, bool *again, struct error *err);

// ---- the save (saved.c, ORD-701, kb c-world-app-save-in-the-language)
//
// Declared in gen/save/ and kept by ix/save: written at a stopping spot after a change, and only when
// it differs from the last, never on a timer; read by --restore after a release or a crash. Nothing
// in it names this PC, and a restore never fails on it (house world §0.2).

// Its name in the world's saves folder.
#define SHOWS_REMOTE_SAVE_APP "shows-remote"

// The generated save (out/gen/save/save/save.h).
struct shows_remote_save;

// The remote as its save holds it.
struct shows_remote_now {
    bool open;  // not quit by the person: a release or a crash brings it back
    str target; // the PC controlled ("local" for this PC's); "" the instance picker
    bool local;
    bool video;
    str show; // the show selected in the round; "" where the player is
};

// The remote's save, open while it runs.
struct shows_remote_saving {
    struct save_file file;
    struct shows_remote_save *restored; // what --restore read, which a now points into; nullptr: none
    struct buf last;                    // the bytes last written: a remote that hasn't changed writes nothing
    bool written;
    bool open;
    bool failed; // said once in the log
};

// s from now, its strings borrowed. This PC's Shows is saved as local, never by its name.
void shows_remote_save_fill(struct shows_remote_save *s, const struct shows_remote_now *now);
// Takes into now what s holds, borrowing its strings: local is the target "local", and a target
// that isn't a computer's name is the instance picker ("").
void shows_remote_save_restore(const struct shows_remote_save *s, struct shows_remote_now *now);
// Opens the save (in the saves folder, or at path when it isn't empty) and, with restore, takes it
// into *now and sets *restored; a save that can't be read is logged and the remote opens as
// launched. Fails only when the file can't be opened (another world holds it): the remote then
// keeps none.
STATUS enum status shows_remote_saving_open(str path, bool restore, struct shows_remote_saving *out,
                                            struct shows_remote_now *now, bool *restored, struct error *err);
// Writes now when it differs from the last written; a failure is logged once. nullptr or a save
// never opened does nothing.
void shows_remote_saving_write(struct shows_remote_saving *s, const struct shows_remote_now *now);
// A clean end: flushed and closed. Closing one never opened does nothing.
void shows_remote_saving_close(struct shows_remote_saving *s);

// ---- the command line (remote.c)

// Where a run writes: buffers for the tests, or stdout and stderr (nullptr); terminal says whether
// stdin and stdout are a terminal.
struct shows_remote_io {
    struct buf *out;
    struct buf *errout;
    bool terminal;
};

int shows_remote_run_with(const str *args, size_t count, const struct shows_remote_io *io);

#endif
