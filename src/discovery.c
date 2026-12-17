// The instance picker: every PC of the house's (ix/house's house_pcs.h) is asked for its status at
// once, and the ones running Shows are offered first. This PC is found by its host name (the Rust
// read COMPUTERNAME). The house's PCs were read from the home profile's state.json until
// config-into-ix step 2.
#include "internal.h"

#include <house_pcs.h>

void shows_remote_targets_drop(struct shows_remote_targets *t) {
    for (size_t i = 0; i < t->len; i++) {
        buf_drop(&t->items[i].host);
    }
    if (t->items != nullptr) {
        ALLOC_DROP(alloc_heap(), t->items, t->cap);
    }
    *t = (struct shows_remote_targets){0};
}

static void targets_push(struct shows_remote_targets *t, str host, bool local) {
    if (t->len == t->cap) {
        size_t cap = t->cap != 0 ? t->cap * 2 : 8;
        struct shows_remote_target *items = ALLOC(alloc_heap(), struct shows_remote_target, cap);
        for (size_t i = 0; i < t->len; i++) {
            items[i] = t->items[i];
        }
        if (t->items != nullptr) {
            ALLOC_DROP(alloc_heap(), t->items, t->cap);
        }
        t->items = items;
        t->cap = cap;
    }
    struct shows_remote_target *target = &t->items[t->len++];
    *target = (struct shows_remote_target){.host = SHOWS_REMOTE_BUF, .local = local};
    buf_put(&target->host, host);
}

static bool discovery_eq_ignore_ascii_case(str a, str b) {
    if (a.len != b.len) {
        return false;
    }
    for (size_t i = 0; i < a.len; i++) {
        char x = a.ptr[i], y = b.ptr[i];
        if (x >= 'A' && x <= 'Z') {
            x = (char)(x - 'A' + 'a');
        }
        if (y >= 'A' && y <= 'Z') {
            y = (char)(y - 'A' + 'a');
        }
        if (x != y) {
            return false;
        }
    }
    return true;
}

void shows_remote_targets_from(str computer, struct shows_remote_targets *out) {
    *out = (struct shows_remote_targets){0};
    for (size_t i = 0; i < HOUSE_PC_COUNT; i++) {
        targets_push(out, str_from(house_pcs[i].name), discovery_eq_ignore_ascii_case(str_from(house_pcs[i].computer), computer));
    }
}

static bool discovery_contains(str s, const char *needle) {
    str n = str_from(needle);
    for (size_t i = 0; i + n.len <= s.len; i++) {
        if (str_starts_with(str_slice(s, i, n.len), n)) {
            return true;
        }
    }
    return false;
}

str shows_remote_unavailable(str error) {
    if (discovery_contains(error, "Shows is not available")) {
        return STR("Open Shows on this PC");
    }
    if (discovery_contains(error, "Shows refused this remote") || discovery_contains(error, "OpenBao")) {
        return error;
    }
    if (discovery_contains(error, "compatible Shows")) {
        return STR("The player and remote must support the same control protocol");
    }
    if (discovery_contains(error, "refused")) {
        return STR("Shows isn't open on that PC, or it needs the current release");
    }
    if (discovery_contains(error, "timed out") || discovery_contains(error, "timeout") ||
        discovery_contains(error, "resolve") || discovery_contains(error, "No route") ||
        discovery_contains(error, "unreachable")) {
        return STR("PC is off or unreachable");
    }
    return error;
}

// ---- asking every PC at once

struct probe {
    struct shows_remote_target target; // borrowed from the house's targets
    struct buf result;                 // the status (JSON), or the error
    struct platform_thread *thread;
    bool ok;
};

static void probe_run(void *arg) {
    struct probe *p = arg;
    struct shows_remote_session *s;
    struct error err;
    struct shows_control_command status = shows_remote_command(SHOWS_CONTROL_STATUS, 0, STR(""));
    p->ok = shows_remote_session_connect(buf_str(&p->target.host), p->target.local, &s, &err) == status_ok;
    if (p->ok) {
        p->ok = shows_remote_session_call(s, &status, &p->result, &err) == status_ok;
        shows_remote_session_close(s);
    }
    if (!p->ok) {
        buf_clear(&p->result);
        buf_put(&p->result, error_text(&err));
    }
    shows_control_command_drop(&status);
}

// Unavailable after available, then by host.
static bool probe_before(const struct probe *a, const struct probe *b) {
    if (a->ok != b->ok) {
        return a->ok;
    }
    str x = buf_str(&a->target.host), y = buf_str(&b->target.host);
    size_t n = x.len < y.len ? x.len : y.len;
    for (size_t i = 0; i < n; i++) {
        if (x.ptr[i] != y.ptr[i]) {
            return (unsigned char)x.ptr[i] < (unsigned char)y.ptr[i];
        }
    }
    return x.len < y.len;
}

static void probes_sort(struct probe *p, size_t len) {
    for (size_t i = 1; i < len; i++) {
        struct probe item = p[i];
        size_t k = i;
        while (k > 0 && probe_before(&item, &p[k - 1])) {
            p[k] = p[k - 1];
            k--;
        }
        p[k] = item;
    }
}

static void probes_drop(struct probe *p, size_t len) {
    for (size_t i = 0; i < len; i++) {
        buf_drop(&p[i].result);
    }
    if (p != nullptr) {
        ALLOC_DROP(alloc_heap(), p, len);
    }
}

// Every target asked for its status, each on a thread of its own, all joined.
static struct probe *probes_run(const struct shows_remote_targets *t) {
    if (t->len == 0) {
        return nullptr;
    }
    struct probe *p = ALLOC(alloc_heap(), struct probe, t->len);
    for (size_t i = 0; i < t->len; i++) {
        p[i] = (struct probe){.target = t->items[i], .result = SHOWS_REMOTE_BUF};
        struct error err;
        if (platform_thread_start(probe_run, &p[i], 0, "shows-probe", &p[i].thread, &err) != status_ok) {
            p[i].thread = nullptr;
            buf_put(&p[i].result, error_text(&err));
        }
    }
    for (size_t i = 0; i < t->len; i++) {
        if (p[i].thread != nullptr) {
            platform_thread_join(p[i].thread);
            p[i].thread = nullptr;
        }
    }
    probes_sort(p, t->len);
    return p;
}

static void probe_description(const struct probe *p, struct buf *out) {
    if (!p->ok) {
        str why = shows_remote_unavailable(buf_str(&p->result));
        buf_format(out, "Unavailable: %.*s", (int)why.len, why.ptr);
        return;
    }
    struct shows_remote_json j;
    struct error err;
    yyjson_val *status = nullptr;
    if (shows_remote_json_parse(buf_str(&p->result), &j, &err) == status_ok) {
        status = shows_remote_json_root(&j);
    } else {
        j = (struct shows_remote_json){0};
    }
    str show = shows_remote_text(shows_remote_get(shows_remote_current(status), "show_name"));
    str state = shows_remote_is_true(shows_remote_get(shows_remote_get(status, "playback"), "paused"))
                    ? STR("paused")
                    : shows_remote_text(shows_remote_get(status, "phase"));
    str where = p->target.local ? STR("this PC") : STR("available");
    buf_format(out, "%.*s · %.*s · %.*s", (int)where.len, where.ptr, (int)show.len, show.ptr, (int)state.len,
               state.ptr);
    shows_remote_json_drop(&j);
}

// What came of one search: the choice picked (an index into probes, refresh or quit).
enum discovery_pick : uint8_t { discovery_quit, discovery_refresh, discovery_chosen, discovery_withdrawn };

STATUS static enum status discovery_once(struct shows_remote_target *out, enum discovery_pick *pick,
                                         struct error *err) {
    // The first line the remote shows, with which this copy is up (ready.c).
    if (shows_remote_say(STR("Looking for running Shows instances…"), err) != status_ok) {
        return status_failed;
    }
    struct shows_remote_targets targets;
    struct buf computer = SHOWS_REMOTE_BUF;
    platform_hostname(&computer);
    shows_remote_targets_from(buf_str(&computer), &targets);
    buf_drop(&computer);
    struct probe *probes = probes_run(&targets);
    struct shows_remote_choices choices = {0};
    struct buf id = SHOWS_REMOTE_BUF, description = SHOWS_REMOTE_BUF;
    bool any = false;
    for (size_t i = 0; i < targets.len; i++) {
        const struct probe *p = &probes[i];
        buf_clear(&id);
        buf_format(&id, "%zu", i);
        buf_clear(&description);
        probe_description(p, &description);
        if (p->ok) {
            any = true;
            SHOWS_REMOTE_INFO("instance-available", SHOWS_REMOTE_F("target", buf_str(&p->target.host)));
        } else {
            SHOWS_REMOTE_WARN("instance-unavailable", SHOWS_REMOTE_F("target", buf_str(&p->target.host)),
                              SHOWS_REMOTE_F("error", buf_str(&p->result)));
        }
        shows_remote_choices_push(&choices, buf_str(&id), buf_str(&p->target.host), buf_str(&description));
    }
    shows_remote_choices_push(&choices, STR("refresh"), STR("Refresh instances"),
                              STR("Check again after opening Shows or bringing a PC online"));
    shows_remote_choices_push(&choices, STR("quit"), STR("Quit"), STR("Leave all players running"));
    str title = any ? STR("Shows remote — choose an instance")
                    : STR("No running Shows instances — open Shows, then refresh");
    enum status st = status_ok;
    for (;;) {
        enum shows_remote_picked picked;
        buf_clear(&id);
        if (shows_remote_picker_select(title, &choices, &id, &picked, err) != status_ok) {
            st = status_failed;
            break;
        }
        if (picked == shows_remote_picked_withdrawn) {
            *pick = discovery_withdrawn;
            break;
        }
        if (picked == shows_remote_picked_none || str_eq(buf_str(&id), STR("quit"))) {
            *pick = discovery_quit;
            break;
        }
        if (str_eq(buf_str(&id), STR("refresh"))) {
            *pick = discovery_refresh;
            break;
        }
        size_t index = 0;
        for (size_t i = 0; i < id.len; i++) {
            index = index * 10 + (size_t)(id.ptr[i] - '0');
        }
        if (index < targets.len && probes[index].ok) {
            SHOWS_REMOTE_INFO("instance-chosen", SHOWS_REMOTE_F("target", buf_str(&probes[index].target.host)));
            *out = (struct shows_remote_target){.host = SHOWS_REMOTE_BUF, .local = probes[index].target.local};
            buf_put(&out->host, buf_str(&probes[index].target.host));
            *pick = discovery_chosen;
            break;
        }
        // Keep unavailable PCs visible, without trying to control them.
    }
    buf_drop(&id);
    buf_drop(&description);
    shows_remote_choices_drop(&choices);
    probes_drop(probes, targets.len);
    shows_remote_targets_drop(&targets);
    return st;
}

enum status shows_remote_choose(struct shows_remote_target *out, bool *chosen, struct error *err) {
    *chosen = false;
    // Fail before looking for instances when the pickers have no world to open in.
    struct lang_world *app = lang_world_current();
    struct lang_mine mine;
    if (shows_remote_picker_world(app, &mine, err) != status_ok) {
        return status_failed;
    }
    shows_remote_picker_world_done(app, &mine);
    for (;;) {
        enum discovery_pick pick = discovery_quit;
        if (discovery_once(out, &pick, err) != status_ok) {
            return status_failed;
        }
        bool again = pick == discovery_refresh;
        if (pick == discovery_withdrawn && shows_remote_rest(&again, err) != status_ok) {
            return status_failed;
        }
        if (!again) {
            *chosen = pick == discovery_chosen;
            return status_ok;
        }
    }
}
