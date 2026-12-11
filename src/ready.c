// Telling the world this copy of the remote is up: a move counts a new copy moved only once it is
// up (kb ordos-move-moved-means-running), and up is the moment the remote's interface is first on
// the terminal: the instance search's first line, or the remote's first frame when a target was
// given. Never earlier, never on a timer. The telling's thread is joined at the run's end; the
// Rust let it go.
#include "internal.h"

static atomic_bool ready_told;
static struct platform_thread *ready_thread;

// A copy a person typed in a pane is no start of the world's, which the world says; that is
// logged, never shown.
// arg is the app's own World in the world's process, read on its run thread; the thread is joined
// before the run returns, so the World outlives it.
static void ready_tell(void *arg) {
    struct lang_world *app = arg;
    struct lang_mine mine;
    struct error err;
    if (shows_remote_picker_world(app, &mine, &err) != status_ok) {
        SHOWS_REMOTE_INFO("ready-untold", SHOWS_REMOTE_F("why", error_text(&err)));
        return;
    }
    struct lang_world_error werr;
    if (lang_world_role_ready(mine.world, &(struct lang_role_ready){0}, &werr) != status_ok) {
        SHOWS_REMOTE_INFO("ready-untold", SHOWS_REMOTE_F("why", error_text(&werr.text)));
    }
    shows_remote_picker_world_done(app, &mine);
}

void shows_remote_ready_drawn(void *ctx) {
    (void)ctx;
    if (atomic_exchange(&ready_told, true)) {
        return;
    }
    struct error err;
    if (platform_thread_start(ready_tell, lang_world_current(), 0, "shows-ready", &ready_thread, &err) != status_ok) {
        ready_thread = nullptr;
        SHOWS_REMOTE_INFO("ready-untold", SHOWS_REMOTE_F("why", error_text(&err)));
    }
}

void shows_remote_ready_finish(void) {
    if (ready_thread != nullptr) {
        platform_thread_join(ready_thread);
        ready_thread = nullptr;
    }
}

enum status shows_remote_ready_say(const struct shows_remote_writer *out, str line, void (*drawn)(void *ctx),
                                   void *ctx, struct error *err) {
    struct buf text = SHOWS_REMOTE_BUF;
    buf_put(&text, line);
    buf_put_byte(&text, '\n');
    enum status st = out->write(out->ctx, buf_str(&text), err);
    buf_drop(&text);
    if (st != status_ok) {
        return status_failed;
    }
    drawn(ctx);
    return status_ok;
}

STATUS static enum status ready_stdout_write(void *ctx, str bytes, struct error *err) {
    (void)ctx;
    return platform_stdout_write(bytes, err);
}

struct shows_remote_writer shows_remote_stdout(void) {
    return (struct shows_remote_writer){.write = ready_stdout_write};
}
