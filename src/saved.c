// The remote's save (ORD-701, kb c-world-app-save-in-the-language), declared in gen/save/: what the
// full-screen remote brought back after a release or a crash needs, kept by ix/save in the
// remote's mapped file and written at a stopping spot after each change (remote.c, ui.c), never on
// a timer. Entry asks whether a remote was open (shows_remote_saved_open) and starts one with
// --restore, which reads it back here.
//
// Nothing in it names this PC (house world §0.2): this PC's Shows is `local`, another PC is named
// as the person chose it, and a show by its ID. A restore never fails on it: a target that isn't a
// computer's name is the instance picker (and one that can't be reached opens the picker too,
// remote.c), and a show gone from the round leaves the selection where the player is (ui.c).
#include "internal.h"

#include "save/save.h"
#include "save/save.inc"

void shows_remote_save_fill(struct shows_remote_save *s, const struct shows_remote_now *now) {
    *s = (struct shows_remote_save){.open = now->open,
                                    .target = now->local ? STR("") : now->target,
                                    .local = now->local,
                                    .video = now->video,
                                    .show = now->show};
}

void shows_remote_save_restore(const struct shows_remote_save *s, struct shows_remote_now *now) {
    *now = (struct shows_remote_now){
        .open = s->open, .target = s->target, .local = s->local, .video = s->video, .show = s->show};
    if (now->local) {
        now->target = STR("local");
    } else if (!shows_remote_valid_host(now->target)) {
        // Not a computer's name (or none): the instance picker.
        now->target = STR("");
    }
}

STATUS static enum status saved_file_open(str path, struct save_file *f, struct error *err) {
    bool held = false;
    return path.len == 0 ? save_open(STR(SHOWS_REMOTE_SAVE_APP), shows_remote_save_declaration, f, &held, err)
                         : save_open_at(path, shows_remote_save_declaration, f, &held, err);
}

enum status shows_remote_saving_open(str path, bool restore, struct shows_remote_saving *out,
                                     struct shows_remote_now *now, bool *restored, struct error *err) {
    *out = (struct shows_remote_saving){0};
    *restored = false;
    if (saved_file_open(path, &out->file, err) != status_ok) {
        return status_failed;
    }
    out->open = true;
    buf_init(&out->last, alloc_heap());
    if (!restore) {
        return status_ok;
    }
    struct shows_remote_save *saved = lang_new(alloc_heap(), &shows_remote_save_desc);
    enum save_got got = save_got_none;
    struct error read_err;
    if (save_read(&out->file, alloc_heap(), &shows_remote_save_desc, saved, &got, &read_err) != status_ok) {
        // Saves, none whole: the remote opens as launched, and the log says why.
        SHOWS_REMOTE_WARN("restore-failed", SHOWS_REMOTE_F("error", error_text(&read_err)));
        got = save_got_none;
    }
    if (got == save_got_older) {
        SHOWS_REMOTE_WARN("restore-older", SHOWS_REMOTE_F("reason", STR("the newest save was torn")));
    }
    if (got == save_got_none) {
        lang_free(alloc_heap(), &shows_remote_save_desc, saved);
        return status_ok;
    }
    out->restored = saved;
    shows_remote_save_restore(saved, now);
    *restored = true;
    return status_ok;
}

void shows_remote_saving_write(struct shows_remote_saving *s, const struct shows_remote_now *now) {
    if (s == nullptr || !s->open) {
        return;
    }
    struct shows_remote_save save;
    shows_remote_save_fill(&save, now);
    struct buf bytes = SHOWS_REMOTE_BUF;
    lang_encode(&shows_remote_save_desc, &save, &bytes);
    if (s->written && str_eq(buf_str(&bytes), buf_str(&s->last))) {
        buf_drop(&bytes);
        return;
    }
    struct error err;
    if (save_write(&s->file, &shows_remote_save_desc, &save, &err) != status_ok) {
        if (!s->failed) {
            s->failed = true;
            SHOWS_REMOTE_WARN("save-failed", SHOWS_REMOTE_F("error", error_text(&err)));
        }
        buf_drop(&bytes);
        return;
    }
    buf_drop(&s->last);
    s->last = bytes;
    s->written = true;
}

void shows_remote_saving_close(struct shows_remote_saving *s) {
    if (!s->open) {
        return;
    }
    struct error err;
    // A clean end: the pages reach the disk now.
    if (save_flush(&s->file, &err) != status_ok) {
        SHOWS_REMOTE_WARN("save-not-flushed", SHOWS_REMOTE_F("error", error_text(&err)));
    }
    save_close(&s->file);
    buf_drop(&s->last);
    lang_free(alloc_heap(), &shows_remote_save_desc, s->restored);
    *s = (struct shows_remote_saving){0};
}

enum status shows_remote_saved_open(str path, bool *open, struct error *err) {
    *open = false;
    struct save_file f;
    if (saved_file_open(path, &f, err) != status_ok) {
        return status_failed;
    }
    struct shows_remote_save saved = {0};
    enum save_got got = save_got_none;
    enum status s = save_read(&f, alloc_heap(), &shows_remote_save_desc, &saved, &got, err);
    *open = s == status_ok && got != save_got_none && saved.open;
    lang_clear(alloc_heap(), &shows_remote_save_desc, &saved);
    save_close(&f);
    return s;
}
