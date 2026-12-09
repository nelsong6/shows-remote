// shows-remote as its own program, for this repo's builds; in the world it is the shows-remote role
// (shows_remote_run).
#include "internal.h"

int main(int argc, char **argv) {
    size_t count = argc > 1 ? (size_t)argc - 1 : 0;
    str *args = ALLOC(alloc_heap(), str, count > 0 ? count : 1);
    for (size_t i = 0; i < count; i++) {
        args[i] = str_from(argv[i + 1]);
    }
    int code = shows_remote_run(args, count);
    shows_remote_log_close();
    tui_event_close();
    ALLOC_DROP(alloc_heap(), args, count > 0 ? count : 1);
    return code;
}
