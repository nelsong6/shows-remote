// token.rs's tests: the saved token's shape, and when the held one is kept or renewed. The sign-ins
// are the tests' own, so nothing starts romaine-auth.
#include "../src/internal.h"

#include <ammon_test.h>

#include "platform/thread.h"

static uint64_t now(void) {
    return (uint64_t)platform_unix_ms() / 1000;
}

static void held_for(struct shows_remote_held *h, uint64_t seconds) {
    shows_remote_held_init(h);
    shows_remote_held_set(h, STR("old"), now() + seconds);
}

static bool current_is(struct shows_remote_held *h, const char *want) {
    struct buf out = SHOWS_REMOTE_BUF;
    struct error err;
    bool same = shows_remote_token_current(h, nullptr, nullptr, &out, &err) == status_ok &&
                str_eq(buf_str(&out), str_from(want));
    buf_drop(&out);
    return same;
}

// A sign-in that gives "new" for five minutes once its gate opens (a nullptr gate is open).
struct gated {
    struct platform_queue *gate;
    size_t calls;
};

STATUS static enum status signed_new(void *ctx, struct buf *token, uint64_t *expires, struct error *err) {
    (void)err;
    struct gated *g = ctx;
    g->calls++;
    if (g->gate != nullptr) {
        char opened;
        (void)platform_queue_recv(g->gate, &opened);
    }
    buf_put(token, STR("new"));
    *expires = now() + 300;
    return status_ok;
}

STATUS static enum status signed_nothing(void *ctx, struct buf *token, uint64_t *expires, struct error *err) {
    (void)token;
    (void)expires;
    size_t *calls = ctx;
    ++*calls;
    error_set(err, "OpenBao is down");
    return status_failed;
}

TEST(a_saved_token_is_read_and_a_bad_one_is_refused) {
    struct buf token = SHOWS_REMOTE_BUF;
    uint64_t expires = 0;
    struct error err;
    CHECK_EQ(shows_remote_token_parsed(STR("{\"token\":\"signed\",\"expires_at\":99}"), &token, &expires, &err),
             status_ok);
    EXPECT_STR_EQ(buf_str(&token), STR("signed"));
    EXPECT_EQ(expires, 99U);
    static const str bad[] = {STR(""), STR("{}"), STR("{\"token\":\"\",\"expires_at\":99}"),
                              STR("{\"token\":\"signed\"}")};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        buf_clear(&token);
        EXPECT_EQ(shows_remote_token_parsed(bad[i], &token, &expires, &err), status_failed);
    }
    buf_drop(&token);
}

TEST(a_token_with_time_left_is_kept_without_asking_again) {
    struct shows_remote_held h;
    shows_remote_held_init(&h);
    shows_remote_held_set(&h, STR("kept"), now() + 300);
    EXPECT(current_is(&h, "kept"));
    shows_remote_held_drop(&h);
}

TEST(requests_keep_the_old_token_until_its_replacement_arrives) {
    struct shows_remote_held h;
    held_for(&h, 60);
    struct gated g = {.gate = platform_queue_new(alloc_heap(), 1)};
    CHECK(shows_remote_token_renewed_ahead(&h, signed_new, &g));
    EXPECT(current_is(&h, "old"));
    size_t refused = 0;
    EXPECT(!shows_remote_token_renewed_ahead(&h, signed_nothing, &refused));
    EXPECT_EQ(refused, 0U);
    char open = 1;
    CHECK(platform_queue_send(g.gate, &open));
    shows_remote_token_join(&h);
    EXPECT(current_is(&h, "new"));
    platform_queue_unref(g.gate);
    shows_remote_held_drop(&h);
}

TEST(a_failed_renewal_keeps_the_token_and_the_next_heartbeat_retries) {
    struct shows_remote_held h;
    held_for(&h, 60);
    size_t failed = 0;
    CHECK(shows_remote_token_renewed_ahead(&h, signed_nothing, &failed));
    shows_remote_token_join(&h);
    EXPECT_EQ(failed, 1U);
    EXPECT(current_is(&h, "old"));
    struct gated g = {0};
    CHECK(shows_remote_token_renewed_ahead(&h, signed_new, &g));
    shows_remote_token_join(&h);
    EXPECT(current_is(&h, "new"));
    shows_remote_held_drop(&h);
}

TEST(nothing_renews_with_time_in_hand_or_with_no_token) {
    struct shows_remote_held h;
    held_for(&h, 300);
    size_t calls = 0;
    EXPECT(!shows_remote_token_renewed_ahead(&h, signed_nothing, &calls));
    shows_remote_held_drop(&h);
    struct shows_remote_held empty;
    shows_remote_held_init(&empty);
    EXPECT(!shows_remote_token_renewed_ahead(&empty, signed_nothing, &calls));
    shows_remote_held_drop(&empty);
    EXPECT_EQ(calls, 0U);
}
