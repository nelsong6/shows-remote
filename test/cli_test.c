// tests/cli.rs, run in-process: shows_remote_run_with writes to buffers instead of the process's
// pipes, against a fake player on loopback (server.h, the Rust's tiny_http) that the local
// connection finds through SHOWS_CONTROL_PORT. Every run logs to a file of the test's own, never the
// real log.
#include "../src/internal.h"

#include <test_harness.h>
#include <one_copy.h>
#include <string.h>

#include "platform/file.h"
#include "server.h"

static const char identity[] = "{\"application\":\"shows-desktop\",\"protocol\":1}";

struct reply {
    const char *path;
    const char *body;
};

// The fake player: each request in turn gets the next reply; one out of order is a 500 and a
// failure.
struct script {
    const struct reply *replies;
    size_t count;
    bool wrong;
};

static void script_answer(void *ctx, size_t hit, const struct seen *req, struct conn *c) {
    struct script *s = ctx;
    if (hit > s->count || !str_eq(buf_str(&req->target), str_from(s->replies[hit - 1].path))) {
        s->wrong = true;
        server_answer(c, "500 Internal Server Error", STR(""));
        return;
    }
    server_answer(c, "200 OK", str_from(s->replies[hit - 1].body));
}

// What a run left: its exit code, stdout, stderr and log.
struct ran {
    int code;
    struct buf out, errout, log;
};

static void ran_drop(struct ran *r) {
    buf_drop(&r->out);
    buf_drop(&r->errout);
    buf_drop(&r->log);
}

static bool has(const struct buf *b, const char *needle) {
    return str_find(buf_str(b), str_from(needle)) < b->len;
}

static size_t at(const struct buf *b, const char *needle) {
    return str_find(buf_str(b), str_from(needle));
}

// A folder of this test's own in the temp folder.
static void folder_new(struct buf *out, const char *name) {
    struct buf temp = SHOWS_REMOTE_BUF, leaf = SHOWS_REMOTE_BUF;
    platform_temp_dir(&temp);
    buf_format(&leaf, "shows-remote-cli-test-%u-%s", (unsigned)platform_process_id(), name);
    platform_path_join(out, buf_str(&temp), buf_str(&leaf));
    struct error err;
    CHECK_EQ(platform_dir_create_all(buf_str(out), &err), status_ok);
    buf_drop(&temp);
    buf_drop(&leaf);
}

// Runs shows-remote with args, logging to log (a file it reads back, then removes, unless it is
// the folder itself).
static struct ran remote_at(const char *const *args, size_t count, str log) {
    str words[16];
    if (count > sizeof words / sizeof words[0]) {
        fault("cli_test: %zu words", count);
    }
    for (size_t i = 0; i < count; i++) {
        words[i] = str_from(args[i]);
    }
    struct ran r = {.out = SHOWS_REMOTE_BUF, .errout = SHOWS_REMOTE_BUF, .log = SHOWS_REMOTE_BUF};
    shows_remote_log_use(log);
    struct shows_remote_io io = {.out = &r.out, .errout = &r.errout, .terminal = false};
    r.code = shows_remote_run_with(words, count, &io);
    shows_remote_log_close();
    struct error err;
    if (!platform_is_dir(log)) {
        (void)platform_file_read(log, &r.log, &err);
        (void)platform_file_remove(log, &err);
    }
    return r;
}

static struct ran remote(const char *name, const char *const *args, size_t count) {
    struct buf folder = SHOWS_REMOTE_BUF, log = SHOWS_REMOTE_BUF;
    folder_new(&folder, name);
    platform_path_join(&log, buf_str(&folder), STR("shows-remote.log"));
    struct ran r = remote_at(args, count, buf_str(&log));
    struct error err;
    (void)platform_dir_remove(buf_str(&folder), &err);
    buf_drop(&folder);
    buf_drop(&log);
    return r;
}

// The server's port, for SHOWS_CONTROL_PORT.
static str port_of(const struct server *srv) {
    str addr = str_from(srv->addr);
    size_t colon = str_find(addr, STR(":"));
    return str_slice(addr, colon + 1, SIZE_MAX);
}

// shows-remote --local thispc <args> against a fake player answering replies in order.
static struct ran session(const char *name, const char *const *args, size_t count, const struct reply *replies,
                          size_t reply_count) {
    struct script s = {.replies = replies, .count = reply_count};
    struct server *srv = server_start(script_answer, &s);
    platform_env_set(platform_env_shows_control_port, port_of(srv));
    const char *words[16] = {"--local", "thispc"};
    if (count + 2 > sizeof words / sizeof words[0]) {
        fault("cli_test: %zu words", count);
    }
    for (size_t i = 0; i < count; i++) {
        words[i + 2] = args[i];
    }
    struct ran r = remote(name, words, count + 2);
    EXPECT_EQ(server_hits(srv), reply_count);
    EXPECT(!s.wrong);
    server_stop(srv);
    platform_env_remove(platform_env_shows_control_port);
    return r;
}

#define CLI_COUNT(a) (sizeof(a) / sizeof((a)[0]))

// A JSON object's string field from text.
static bool field_is(const struct buf *text, const char *key, const char *want) {
    struct shows_remote_json j;
    struct error err;
    if (shows_remote_json_parse(buf_str(text), &j, &err) != status_ok) {
        return false;
    }
    str got;
    bool same = shows_remote_str(shows_remote_get(shows_remote_json_root(&j), key), &got) &&
                str_eq(got, str_from(want));
    shows_remote_json_drop(&j);
    return same;
}

TEST(local_round_trip_prints_json_without_starting_a_player) {
    static const char *const args[] = {"status", "--json"};
    static const struct reply replies[] = {{"/remote/info", identity},
                                           {"/status", "{\"phase\":\"playing\",\"message\":\"Télévision\"}"}};
    struct ran r = session("round-trip", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_EQ(r.code, 0);
    EXPECT_STR_EQ(buf_str(&r.errout), STR(""));
    EXPECT(field_is(&r.out, "message", "Télévision"));
    ran_drop(&r);
}

TEST(rejected_control_exits_nonzero_and_surfaces_the_target_error) {
    static const char *const args[] = {"play"};
    static const struct reply replies[] = {{"/remote/info", identity},
                                           {"/remote/control", "{\"ok\":false,\"message\":\"player unavailable\"}"}};
    struct ran r = session("rejected", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_NE(r.code, 0);
    EXPECT(has(&r.errout, "player unavailable"));
    ran_drop(&r);
}

TEST(playlist_selects_by_name_through_the_native_control_route) {
    static const char *const args[] = {"playlist", "background"};
    static const struct reply replies[] = {{"/remote/info", identity},
                                           {"/remote/control", "{\"ok\":true,\"message\":\"playing background\"}"}};
    struct ran r = session("playlist", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_EQ(r.code, 0);
    EXPECT_STR_EQ(buf_str(&r.errout), STR(""));
    EXPECT(has(&r.out, "playing background"));
    ran_drop(&r);
}

TEST(fullscreen_uses_the_native_control_route) {
    static const char *const args[] = {"fullscreen"};
    static const struct reply replies[] = {
        {"/remote/info", identity}, {"/remote/control", "{\"ok\":true,\"message\":\"fullscreen toggle requested\"}"}};
    struct ran r = session("fullscreen", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_EQ(r.code, 0);
    EXPECT_STR_EQ(buf_str(&r.errout), STR(""));
    EXPECT(has(&r.out, "fullscreen toggle requested"));
    ran_drop(&r);
}

TEST(ambiguous_show_selection_sends_no_play_request) {
    static const char *const args[] = {"play", "the"};
    static const struct reply replies[] = {
        {"/remote/info", identity},
        {"/status", "{\"round\":[{\"show_id\":\"a\",\"show_name\":\"The Simpsons\"}, "
                    "{\"show_id\":\"b\",\"show_name\":\"The Daily Show\"}]}"}};
    struct ran r = session("ambiguous", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_NE(r.code, 0);
    EXPECT(has(&r.errout, "several"));
    ran_drop(&r);
}

TEST(scripts_get_a_clear_error_instead_of_entering_raw_terminal_mode) {
    struct ran r = remote("no-terminal", nullptr, 0);
    EXPECT_NE(r.code, 0);
    EXPECT(has(&r.errout, "needs a terminal"));
    ran_drop(&r);
}

// The open remote's lock, held here under a scope of this run's own so a remote open on this PC
// is left alone (the Rust handed the scope in through ONE_COPY_SCOPE, which the port dropped): a
// command never claims it.
TEST(commands_run_while_the_remote_is_open) {
    struct buf folder = SHOWS_REMOTE_BUF;
    folder_new(&folder, "one-copy");
    struct buf scope = SHOWS_REMOTE_BUF;
    buf_format(&scope, "test%u", (unsigned)platform_process_id());
    struct one_copy_lock lock;
    enum one_copy_why why;
    struct error err;
    CHECK_EQ(one_copy_claim(STR("shows-remote"),
                            (struct one_copy_place){.scope = buf_str(&scope), .folder = buf_str(&folder)}, &lock,
                            &why, &err),
             status_ok);
    static const char *const args[] = {"status", "--json"};
    static const struct reply replies[] = {{"/remote/info", identity}, {"/status", "{\"phase\":\"paused\"}"}};
    struct ran r = session("while-open", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_EQ(r.code, 0);
    EXPECT_STR_EQ(buf_str(&r.errout), STR(""));
    EXPECT(field_is(&r.out, "phase", "paused"));
    ran_drop(&r);
    one_copy_drop(&lock);
    (void)platform_dir_remove(buf_str(&folder), &err);
    buf_drop(&scope);
    buf_drop(&folder);
}

TEST(one_shot_commands_never_pick_an_implicit_machine) {
    static const char *const args[] = {"status", "--json"};
    struct ran r = remote("no-target", args, CLI_COUNT(args));
    EXPECT_NE(r.code, 0);
    EXPECT(has(&r.errout, "Commands require a target"));
    ran_drop(&r);
}

TEST(a_session_logs_the_target_what_was_sent_and_what_came_back) {
    static const char *const args[] = {"pause"};
    static const struct reply replies[] = {
        {"/remote/info", identity},
        {"/remote/control", "{\"ok\":true,\"message\":\"Paused\",\"round\":[\"Hidden body\"]}"}};
    struct ran r = session("logs", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_EQ(r.code, 0);
    str rest = buf_str(&r.log);
    while (rest.len > 0) {
        size_t end = str_find(rest, STR("\n"));
        struct logline_entry entry;
        struct error err;
        EXPECT_EQ(logline_parse(str_slice(rest, 0, end), &entry, &err), status_ok);
        bool client = false;
        for (size_t i = 0; i < entry.count; i++) {
            client = client || (str_eq(buf_str(&entry.fields[i].key), STR("role")) &&
                                str_eq(buf_str(&entry.fields[i].value), STR("client")));
        }
        EXPECT(client);
        logline_entry_drop(&entry);
        rest = end < rest.len ? str_slice(rest, end + 1, SIZE_MAX) : STR("");
    }
    static const char *const wanted[] = {" start ", "connect target=thispc via=local",
                                         "send target=thispc id=1 command=Pause",
                                         "reply target=thispc id=1 command=Pause"};
    for (size_t i = 0; i < CLI_COUNT(wanted); i++) {
        EXPECT(has(&r.log, wanted[i]));
    }
    EXPECT_LT(at(&r.log, wanted[1]), at(&r.log, wanted[2]));
    EXPECT(has(&r.log, "result=Paused"));
    EXPECT(has(&r.log, "version=\"development build"));
    EXPECT(has(&r.log, "address=127.0.0.1:"));
    EXPECT(!has(&r.log, "connection-lost"));
    EXPECT(!has(&r.log, "Hidden body"));
    ran_drop(&r);
}

TEST(a_status_reply_is_logged_without_its_round) {
    static const char *const args[] = {"status", "--json"};
    static const struct reply replies[] = {
        {"/remote/info", identity},
        {"/status", "{\"phase\":\"playing\",\"round_pos\":0,\"round\":[{\"show_name\":\"Current\",\"episode_id\":"
                    "\"e1\"},{\"show_name\":\"Hidden entry\"}],\"playback\":{\"paused\":false}}"}};
    struct ran r = session("status-log", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_EQ(r.code, 0);
    EXPECT(has(&r.log, "show=Current"));
    EXPECT(!has(&r.log, "Hidden entry"));
    ran_drop(&r);
}

TEST(a_rejected_command_keeps_its_reason_and_loses_its_secrets) {
    static const char *const args[] = {"play"};
    static const struct reply replies[] = {
        {"/remote/info", identity},
        {"/remote/control", "{\"ok\":false,\"message\":\"player unavailable token=hunter2\"}"}};
    struct ran r = session("secrets", args, CLI_COUNT(args), replies, CLI_COUNT(replies));
    EXPECT_NE(r.code, 0);
    EXPECT(has(&r.log, "rejected target=thispc id=1"));
    EXPECT(has(&r.log, "player unavailable"));
    EXPECT(!has(&r.log, "hunter2"));
    EXPECT(has(&r.log, " error exit "));
    ran_drop(&r);
}

static void no_answer(void *ctx, size_t hit, const struct seen *req, struct conn *c) {
    (void)ctx;
    (void)hit;
    (void)req;
    server_drop(c);
}

TEST(no_player_says_which_instance_was_tried_and_what_came_back) {
    // A port nothing listens on any more.
    struct server *closed = server_start(no_answer, nullptr);
    char port[16];
    str p = port_of(closed);
    (void)snprintf(port, sizeof port, "%.*s", (int)p.len, p.ptr);
    server_stop(closed);
    platform_env_set(platform_env_shows_control_port, str_from(port));
    static const char *const args[] = {"--local", "thispc", "status"};
    struct ran r = remote("no-player", args, CLI_COUNT(args));
    platform_env_remove(platform_env_shows_control_port);
    EXPECT_NE(r.code, 0);
    EXPECT(has(&r.log, "connect-failed target=thispc"));
    ran_drop(&r);
}

TEST(a_target_that_is_not_a_hostname_is_logged_and_never_started) {
    static const char *const args[] = {"not a host", "status"};
    struct ran r = remote("not-a-host", args, CLI_COUNT(args));
    EXPECT_NE(r.code, 0);
    EXPECT(has(&r.log, "connect-refused"));
    EXPECT(!has(&r.log, " connect target"));
    ran_drop(&r);
}

TEST(a_log_that_cannot_be_written_leaves_the_session_and_its_pipes_alone) {
    struct buf folder = SHOWS_REMOTE_BUF;
    folder_new(&folder, "unwritable");
    static const struct reply replies[] = {{"/remote/info", identity}, {"/status", "{\"phase\":\"playing\"}"}};
    struct script s = {.replies = replies, .count = CLI_COUNT(replies)};
    struct server *srv = server_start(script_answer, &s);
    platform_env_set(platform_env_shows_control_port, port_of(srv));
    static const char *const args[] = {"--local", "thispc", "status", "--json"};
    // The log is the folder itself, which no file can be opened as.
    struct ran r = remote_at(args, CLI_COUNT(args), buf_str(&folder));
    server_stop(srv);
    platform_env_remove(platform_env_shows_control_port);
    EXPECT_EQ(r.code, 0);
    EXPECT_STR_EQ(buf_str(&r.errout), STR(""));
    EXPECT(!s.wrong);
    struct error err;
    (void)platform_dir_remove(buf_str(&folder), &err);
    ran_drop(&r);
    buf_drop(&folder);
}

// The test's own sign-in, which fails as one on a machine that isn't enrolled does: the test never
// signs in as the machine it runs on.
static int sign_ins;
STATUS static enum status sign_in_refused(void *ctx, struct buf *token, uint64_t *expires, struct error *err) {
    (void)ctx;
    (void)token;
    (void)expires;
    sign_ins++;
    error_set(err, "could not sign in to OpenBao: this machine is not enrolled");
    return status_failed;
}

// Nothing is sent to the other PC without its token.
TEST(a_target_on_another_pc_needs_a_sign_in_before_anything_is_sent) {
    shows_remote_sign_in_fn *was = shows_remote_sign_in;
    shows_remote_sign_in = sign_in_refused;
    sign_ins = 0;
    platform_env_set(platform_env_shows_remote_port, STR("1"));
    static const char *const args[] = {"127.0.0.1", "status"};
    struct ran r = remote("sign-in", args, CLI_COUNT(args));
    platform_env_remove(platform_env_shows_remote_port);
    shows_remote_sign_in = was;
    EXPECT_NE(r.code, 0);
    EXPECT(sign_ins > 0);
    EXPECT(has(&r.errout, "could not sign in to OpenBao"));
    EXPECT(has(&r.log, "connect-failed target=127.0.0.1"));
    ran_drop(&r);
}
