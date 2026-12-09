// discovery.rs's test: the inventory's PCs, this one marked, and a name that isn't a host refused.
#include "../src/internal.h"

#include <ammon_test.h>

static bool has_target(const struct shows_remote_targets *t, str host, bool local) {
    for (size_t i = 0; i < t->len; i++) {
        if (str_eq(buf_str(&t->items[i].host), host) && t->items[i].local == local) {
            return true;
        }
    }
    return false;
}

STATUS static enum status targets_of(const char *json, str computer, struct shows_remote_targets *out, struct error *err) {
    struct shows_remote_json j;
    if (shows_remote_json_parse(str_from(json), &j, err) != status_ok) {
        return status_failed;
    }
    enum status st = shows_remote_targets_from(shows_remote_json_root(&j), computer, out, err);
    shows_remote_json_drop(&j);
    return st;
}

TEST(inventory_includes_every_pc_and_identifies_self) {
    struct shows_remote_targets found;
    struct error err;
    CHECK_EQ(targets_of("{\"machines\":{\"livingroom\":{\"computer\":\"TV\"},\"desk\":{\"computer\":\"DESK\"}}}",
                        STR("desk"), &found, &err),
             status_ok);
    EXPECT_EQ(found.len, 2U);
    EXPECT(has_target(&found, STR("desk"), true));
    EXPECT(has_target(&found, STR("livingroom"), false));
    shows_remote_targets_drop(&found);
    EXPECT_EQ(targets_of("{\"machines\":{\"-oProxyCommand=bad\":{}}}", STR("desk"), &found, &err), status_failed);
    EXPECT_STR_EQ(error_text(&err), STR("Invalid computer name in home inventory: -oProxyCommand=bad"));
}
