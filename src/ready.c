// Telling the world this copy of the remote is up: a move counts a new copy moved only once it is
// up (kb ordos-move-moved-means-running), and up is the moment the remote's interface is first on
// the terminal: its first frame, connected or not. Never earlier, never on a timer. The telling's
// thread is joined at the run's end; the Rust let it go.
#include "internal.h"

static atomic_bool ready_told;
static struct platform_thread *ready_thread;
// Where the telling goes: the run's line and its run, read on its run thread, before the thread starts.
static struct shows_remote_place ready_place;

// A copy a person typed in a pane is no start of the world's, which the world says; that is
// logged, never shown. The thread is joined before the run returns, so the line outlives it.
static void ready_tell(void *arg) {
    (void)arg;
    struct sessions_call_error werr;
    if (sessions_call_app_up(ready_place.line, ready_place.instance, &werr) != status_ok) {
        SHOWS_REMOTE_INFO("ready-untold", SHOWS_REMOTE_F("why", error_text(&werr.error)));
    }
}

void shows_remote_ready_drawn(void *ctx) {
    (void)ctx;
    if (atomic_exchange(&ready_told, true)) {
        return;
    }
    struct error err;
    if (shows_remote_picker_world(lang_world_current(), &ready_place, &err) != status_ok) {
        SHOWS_REMOTE_INFO("ready-untold", SHOWS_REMOTE_F("why", error_text(&err)));
        return;
    }
    if (platform_thread_start(ready_tell, nullptr, 0, "shows-ready", &ready_thread, &err) != status_ok) {
        ready_thread = nullptr;
        SHOWS_REMOTE_INFO("ready-untold", SHOWS_REMOTE_F("why", error_text(&err)));
    }
}

void shows_remote_ready_finish(void) {
    if (ready_thread != nullptr) {
        platform_thread_join(ready_thread);
        ready_thread = nullptr;
    }
    atomic_store(&ready_told, false); // the next opening in this process tells of its own
}
