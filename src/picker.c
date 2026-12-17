// A picker is fzt's in a popup over the remote's pane, drawn by the fzt-automate the world keeps
// running, so no program starts for it. The remote asks the world's sessions role for it in the
// world's language (a typed PickerOpen): the choices go as typed rows and the pick comes back as
// the row's number, so no shell or text format is between.
#include "internal.h"

void shows_remote_choices_push(struct shows_remote_choices *c, str id, str name, str description) {
    if (c->len == c->cap) {
        size_t cap = c->cap != 0 ? c->cap * 2 : 8;
        struct shows_remote_choice *items = ALLOC(alloc_heap(), struct shows_remote_choice, cap);
        for (size_t i = 0; i < c->len; i++) {
            items[i] = c->items[i];
        }
        if (c->items != nullptr) {
            ALLOC_DROP(alloc_heap(), c->items, c->cap);
        }
        c->items = items;
        c->cap = cap;
    }
    struct shows_remote_choice *choice = &c->items[c->len++];
    *choice = (struct shows_remote_choice){
        .id = SHOWS_REMOTE_BUF, .name = SHOWS_REMOTE_BUF, .description = SHOWS_REMOTE_BUF};
    buf_put(&choice->id, id);
    buf_put(&choice->name, name);
    buf_put(&choice->description, description);
}

void shows_remote_choices_drop(struct shows_remote_choices *c) {
    for (size_t i = 0; i < c->len; i++) {
        buf_drop(&c->items[i].id);
        buf_drop(&c->items[i].name);
        buf_drop(&c->items[i].description);
    }
    if (c->items != nullptr) {
        ALLOC_DROP(alloc_heap(), c->items, c->cap);
    }
    *c = (struct shows_remote_choices){0};
}

// A row's text with its control characters (Unicode's Cc: C0, DEL and C1) made spaces, as the
// picker draws one line a row.
void shows_remote_picker_field(str value, struct buf *out) {
    for (size_t i = 0; i < value.len; i++) {
        unsigned char c = (unsigned char)value.ptr[i];
        if (c < 0x20 || c == 0x7f) {
            buf_put_byte(out, ' ');
        } else if (c == 0xc2 && i + 1 < value.len && (unsigned char)value.ptr[i + 1] >= 0x80 &&
                   (unsigned char)value.ptr[i + 1] <= 0x9f) {
            buf_put_byte(out, ' ');
            i++;
        } else {
            buf_put_byte(out, (char)c);
        }
    }
}

static str picker_copy(str s) {
    return lang_str_copy(alloc_heap(), s);
}

// fzt reads each row as depth, name, description, hint, number and tags (the sessions role writes
// them so); it searches the name and description and prints the number.
void shows_remote_picker_request(str title, const struct shows_remote_choices *c, struct lang_picker_open *out) {
    struct allocator *a = alloc_heap();
    *out = (struct lang_picker_open){0};
    const str args[] = {STR("pick"),    STR("--border"),         STR("--title"),  title,
                        STR("--header"), STR("Action\tDetails"), STR("--tiered"), STR("--nth"),
                        STR("1,2"),     STR("--accept-nth"),     STR("4")};
    for (size_t i = 0; i < sizeof args / sizeof args[0]; i++) {
        lang_strs_push(a, &out->args, args[i]);
    }
    out->target = lang_new(a, &lang_target_desc);
    lang_target_set_caller(out->target, lang_new(a, &lang_caller_desc));
    out->border_lines = picker_copy(STR("none"));
    out->has_border_lines = true;
    out->capability = picker_copy(STR("fzt-automate"));
    struct buf text = SHOWS_REMOTE_BUF;
    for (size_t i = 0; i < c->len; i++) {
        struct lang_row *row = lang_list_push(a, &lang_row_desc, &out->rows);
        buf_clear(&text);
        shows_remote_picker_field(buf_str(&c->items[i].name), &text);
        row->name = picker_copy(buf_str(&text));
        buf_clear(&text);
        shows_remote_picker_field(buf_str(&c->items[i].description), &text);
        row->description = picker_copy(buf_str(&text));
        row->hint = picker_copy(STR(""));
        row->id = (uint32_t)i;
    }
    buf_drop(&text);
}

enum status shows_remote_picker_picked(const struct lang_picker_answer *answer, const struct shows_remote_choices *c,
                                       struct buf *id, enum shows_remote_picked *picked, struct error *err) {
    *picked = answer->withdrawn ? shows_remote_picked_withdrawn : shows_remote_picked_none;
    const uint32_t *row = lang_picker_answer_get_row(answer);
    if (row == nullptr) {
        return status_ok;
    }
    if (*row >= c->len) {
        error_set(err, "The picker returned an unknown selection");
        return status_failed;
    }
    buf_put(id, buf_str(&c->items[*row].id));
    *picked = shows_remote_picked_one;
    return status_ok;
}

// The world the pickers open in: the one this program's pane is in, found by asking the worlds,
// never named here.
enum status shows_remote_picker_world(struct lang_world *app, struct lang_mine *out, struct error *err) {
    *out = (struct lang_mine){0};
    if (app != nullptr) {
        out->world = app;
        return status_ok;
    }
    struct platform_caller_facts f;
    platform_caller_facts(alloc_heap(), &f);
    struct lang_caller_facts facts = {
        .tty = buf_str(&f.tty),
        .working_directory = buf_str(&f.working_directory),
        .parent_pids = {f.parent_pids.items, f.parent_pids.len},
        .pid = f.pid,
    };
    struct lang_world_error werr;
    enum status st = lang_world_connect_caller(alloc_heap(), buf_str(&f.ix), &facts, out, &werr);
    platform_caller_facts_drop(&f);
    if (st != status_ok) {
        str why = error_text(&werr.text);
        error_set(err, "The pickers open through the world, and it isn't reachable: %.*s", (int)why.len, why.ptr);
    }
    return st;
}

void shows_remote_picker_world_done(struct lang_world *app, struct lang_mine *mine) {
    if (app == nullptr || mine->world != app) {
        lang_mine_drop(mine);
    }
}

enum status shows_remote_picker_select(str title, const struct shows_remote_choices *c, struct buf *id,
                                       enum shows_remote_picked *picked, struct error *err) {
    *picked = shows_remote_picked_none;
    struct lang_world *app = lang_world_current();
    struct lang_mine mine;
    if (shows_remote_picker_world(app, &mine, err) != status_ok) {
        return status_failed;
    }
    struct lang_picker_open open;
    shows_remote_picker_request(title, c, &open);
    struct lang_picker_answer *answer = nullptr;
    struct lang_world_error werr;
    enum status st = lang_world_picker_open(mine.world, &open, &answer, &werr);
    lang_clear(alloc_heap(), &lang_picker_open_desc, &open);
    shows_remote_picker_world_done(app, &mine);
    if (st != status_ok) {
        str why = error_text(&werr.text);
        error_set(err, "The picker failed: %.*s", (int)why.len, why.ptr);
        return status_failed;
    }
    st = shows_remote_picker_picked(answer, c, id, picked, err);
    lang_free(alloc_heap(), &lang_picker_answer_desc, answer);
    return st;
}
