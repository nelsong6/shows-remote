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
struct lang_row *shows_remote_picker_rows(const struct shows_remote_choices *c) {
    struct lang_row *rows = ALLOC_ZEROED(alloc_heap(), struct lang_row, c->len == 0 ? 1 : c->len);
    struct buf text = SHOWS_REMOTE_BUF;
    for (size_t i = 0; i < c->len; i++) {
        struct lang_row *row = &rows[i];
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
    return rows;
}

void shows_remote_picker_rows_drop(struct lang_row *rows, size_t count) {
    for (size_t i = 0; i < count; i++) lang_clear(alloc_heap(), &lang_row_desc, &rows[i]);
    ALLOC_DROP(alloc_heap(), rows, count == 0 ? 1 : count);
}

enum status shows_remote_picker_picked(const struct sessions_call_picked *answer, const struct shows_remote_choices *c,
                                       struct buf *id, enum shows_remote_picked *picked, struct error *err) {
    *picked = answer->withdrawn ? shows_remote_picked_withdrawn : shows_remote_picked_none;
    if (!answer->picked) {
        return status_ok;
    }
    if (answer->row >= c->len) {
        error_set(err, "The picker returned an unknown selection");
        return status_failed;
    }
    buf_put(id, buf_str(&c->items[answer->row].id));
    *picked = shows_remote_picked_one;
    return status_ok;
}

enum status shows_remote_picker_world(struct lang_world *app, struct shows_remote_place *out, struct error *err) {
    *out = (struct shows_remote_place){0};
    const struct lang_app_caller *caller = app != nullptr ? lang_world_app_caller(app) : nullptr;
    out->line = sessions_core_line_current();
    if (caller == nullptr || out->line == nullptr) {
        error_set(err, "The pickers open through the world, and this runs in none: only an app of ix has one");
        return status_failed;
    }
    out->has_pane = caller->has_pane;
    out->pane = caller->pane;
    out->instance = caller->instance;
    return status_ok;
}

enum status shows_remote_picker_select(str title, const struct shows_remote_choices *c, struct buf *id,
                                       enum shows_remote_picked *picked, struct error *err) {
    *picked = shows_remote_picked_none;
    struct shows_remote_place here;
    if (shows_remote_picker_world(lang_world_current(), &here, err) != status_ok) {
        return status_failed;
    }
    if (!here.has_pane) {
        error_set(err, "The picker opens over this program's pane, and it runs in none");
        return status_failed;
    }
    const str args[] = {STR("pick"),    STR("--border"),         STR("--title"),  title,
                        STR("--header"), STR("Action\tDetails"), STR("--tiered"), STR("--nth"),
                        STR("1,2"),     STR("--accept-nth"),     STR("4")};
    struct lang_row *rows = shows_remote_picker_rows(c);
    // Over the program's pane, by a call on the core; the pick is waited for here.
    struct sessions_call_picker how = {.pane = here.pane,
                                       .capability = STR("fzt-automate"),
                                       .args = args,
                                       .nargs = sizeof args / sizeof args[0],
                                       .rows = rows,
                                       .nrows = c->len,
                                       .borderless = true};
    struct sessions_call_picked answer;
    struct sessions_call_error werr;
    enum status st = sessions_call_picker(here.line, &how, &answer, &werr);
    shows_remote_picker_rows_drop(rows, c->len);
    if (st != status_ok) {
        buf_drop(&answer.text);
        str why = error_text(&werr.error);
        error_set(err, "The picker failed: %.*s", (int)why.len, why.ptr);
        return status_failed;
    }
    st = shows_remote_picker_picked(&answer, c, id, picked, err);
    buf_drop(&answer.text);
    return st;
}
