// JSON values to look into (the Rust's serde_json::Value): read once by decl, for serde_json's
// words when they are broken, then with yyjson. The Rust's serde_json kept an object's keys in
// their order (its preserve_order, which a dependency turned on), as yyjson does.
#include "internal.h"

#include <math.h>
#include <stdio.h>

static void *json_malloc(void *ctx, size_t size) {
    return alloc_c_malloc(ctx, size, ALLOC_SITE);
}

static void *json_realloc(void *ctx, void *ptr, size_t old_size, size_t size) {
    (void)old_size;
    return alloc_c_realloc(ctx, ptr, size, ALLOC_SITE);
}

static void json_free(void *ctx, void *ptr) {
    alloc_c_free(ctx, ptr, ALLOC_SITE);
}

enum status shows_remote_json_parse(str text, struct shows_remote_json *out, struct error *err) {
    *out = (struct shows_remote_json){
        .alc = {.malloc = json_malloc, .realloc = json_realloc, .free = json_free, .ctx = alloc_heap()},
    };
    if (decl_json_read(&decl_raw, text, &out->text, alloc_heap(), err) != status_ok) {
        return status_failed;
    }
    yyjson_read_err e;
    out->doc = yyjson_read_opts(out->text.ptr, out->text.len, YYJSON_READ_NOFLAG, &out->alc, &e);
    if (out->doc == nullptr) {
        fault("shows-remote: yyjson refused what decl read: %s", e.msg);
    }
    return status_ok;
}

void shows_remote_json_drop(struct shows_remote_json *j) {
    if (j->doc != nullptr) {
        yyjson_doc_free(j->doc);
    }
    buf_drop(&j->text);
    j->doc = nullptr;
}

yyjson_val *shows_remote_json_root(const struct shows_remote_json *j) {
    return j->doc != nullptr ? yyjson_doc_get_root(j->doc) : nullptr;
}

yyjson_val *shows_remote_get(yyjson_val *v, const char *key) {
    return v != nullptr && yyjson_is_obj(v) ? yyjson_obj_get(v, key) : nullptr;
}

yyjson_val *shows_remote_at(yyjson_val *v, size_t i) {
    return v != nullptr && yyjson_is_arr(v) ? yyjson_arr_get(v, i) : nullptr;
}

bool shows_remote_str(yyjson_val *v, str *out) {
    if (v == nullptr || !yyjson_is_str(v)) {
        return false;
    }
    *out = (str){yyjson_get_str(v), yyjson_get_len(v)};
    return true;
}

str shows_remote_text(yyjson_val *v) {
    str s;
    return shows_remote_str(v, &s) ? s : STR("—");
}

bool shows_remote_is_true(yyjson_val *v) {
    return v != nullptr && yyjson_is_true(v);
}

uint64_t shows_remote_u64_or(yyjson_val *v, uint64_t or) {
    return v != nullptr && yyjson_is_uint(v) ? yyjson_get_uint(v) : or;
}

bool shows_remote_f64(yyjson_val *v, double *out) {
    if (v == nullptr || !yyjson_is_num(v)) {
        return false;
    }
    *out = yyjson_get_num(v);
    return true;
}

size_t shows_remote_len(yyjson_val *v) {
    return v != nullptr && yyjson_is_arr(v) ? yyjson_arr_size(v) : 0;
}

yyjson_val *shows_remote_current(yyjson_val *status) {
    uint64_t pos = shows_remote_u64_or(shows_remote_get(status, "round_pos"), 0);
    return shows_remote_at(shows_remote_get(status, "round"), (size_t)pos);
}

void shows_remote_clock(yyjson_val *v, struct buf *out) {
    double value = 0;
    if (!shows_remote_f64(v, &value) || !isfinite(value) || value < 0) {
        value = 0;
    }
    // The Rust's `as u64` saturates.
    uint64_t seconds = value >= 18446744073709551615.0 ? UINT64_MAX : (uint64_t)value;
    buf_format(out, "%llu:%02llu", (unsigned long long)(seconds / 60), (unsigned long long)(seconds % 60));
}

void shows_remote_json_write(yyjson_val *v, struct decl_json_writer *w) {
    switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_BOOL:
        decl_json_bool(w, yyjson_get_bool(v));
        return;
    case YYJSON_TYPE_NUM:
        if (yyjson_is_uint(v)) {
            decl_json_u64(w, yyjson_get_uint(v));
        } else if (yyjson_is_sint(v)) {
            decl_json_i64(w, yyjson_get_sint(v));
        } else {
            decl_json_f64(w, yyjson_get_real(v));
        }
        return;
    case YYJSON_TYPE_STR:
        decl_json_string(w, (str){yyjson_get_str(v), yyjson_get_len(v)});
        return;
    case YYJSON_TYPE_ARR: {
        decl_json_array_begin(w);
        yyjson_arr_iter it = yyjson_arr_iter_with(v);
        yyjson_val *item;
        while ((item = yyjson_arr_iter_next(&it)) != nullptr) {
            shows_remote_json_write(item, w);
        }
        decl_json_array_end(w);
        return;
    }
    case YYJSON_TYPE_OBJ: {
        decl_json_object_begin(w);
        yyjson_obj_iter it = yyjson_obj_iter_with(v);
        yyjson_val *key;
        while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
            decl_json_key(w, (str){yyjson_get_str(key), yyjson_get_len(key)});
            shows_remote_json_write(yyjson_obj_iter_get_val(key), w);
        }
        decl_json_object_end(w);
        return;
    }
    default:
        decl_json_null(w);
        return;
    }
}

void shows_remote_display(yyjson_val *v, struct buf *out) {
    struct decl_json_writer w;
    decl_json_writer_init(&w, out, decl_json_compact);
    shows_remote_json_write(v, &w);
}

str shows_remote_u64_text(uint64_t n, char *out) {
    int len = snprintf(out, 24, "%llu", (unsigned long long)n);
    return (str){out, (size_t)len};
}
