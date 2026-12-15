// discovery.rs's test: the house's PCs (house_pcs.h), this one marked.
#include "../src/internal.h"

#include <test_harness.h>

static bool has_target(const struct shows_remote_targets *t, str host, bool local) {
    for (size_t i = 0; i < t->len; i++) {
        if (str_eq(buf_str(&t->items[i].host), host) && t->items[i].local == local) {
            return true;
        }
    }
    return false;
}

TEST(the_house_includes_every_pc_and_identifies_self) {
    struct shows_remote_targets found;
    shows_remote_targets_from(STR("desktop-rrtrpmt"), &found);
    EXPECT_EQ(found.len, 4U);
    EXPECT(has_target(&found, STR("treadmill"), true));
    EXPECT(has_target(&found, STR("nelsonpc"), false));
    EXPECT(has_target(&found, STR("nelsonlaptop"), false));
    EXPECT(has_target(&found, STR("upstairspc"), false));
    for (size_t i = 0; i < found.len; i++) {
        EXPECT(shows_remote_valid_host(buf_str(&found.items[i].host)));
    }
    shows_remote_targets_drop(&found);
    // A PC that isn't the house's is none of them.
    shows_remote_targets_from(STR("ELSEWHERE"), &found);
    EXPECT_EQ(found.len, 4U);
    for (size_t i = 0; i < found.len; i++) {
        EXPECT(!found.items[i].local);
    }
    shows_remote_targets_drop(&found);
}
