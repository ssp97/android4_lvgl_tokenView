#ifndef TOKEN_VIEW_H
#define TOKEN_VIEW_H

#include <stdint.h>

typedef struct token_view token_view_t;
typedef void (*token_view_refresh_cb_t)(void *user_data);

enum {
    TOKEN_PROVIDER_CODEX = 0,
    TOKEN_PROVIDER_OPENCODE = 1,
    TOKEN_PROVIDER_COUNT = 2
};

enum {
    TOKEN_STATE_LOADING = 0,
    TOKEN_STATE_FRESH = 1,
    TOKEN_STATE_STALE = 2,
    TOKEN_STATE_OFFLINE = 3,
    TOKEN_STATE_AUTH_REQUIRED = 4,
    TOKEN_STATE_ERROR = 5
};

enum {
    TOKEN_MASK_SESSION = 1,
    TOKEN_MASK_WEEKLY = 2,
    TOKEN_MASK_MONTHLY = 4
};

typedef struct {
    int provider;
    int state;
    int64_t fetched_at_ms;
    int present_mask;
    int session_used;
    int64_t session_resets_at_ms;
    int weekly_used;
    int64_t weekly_resets_at_ms;
    int monthly_used;
    int64_t monthly_resets_at_ms;
    char error_code[32];
} token_quota_snapshot_t;

token_view_t *token_view_create(int width, int height,
                                token_view_refresh_cb_t refresh_cb,
                                void *refresh_user_data);
void token_view_update(token_view_t *view, const token_quota_snapshot_t *snapshot);
void token_view_destroy(token_view_t *view);

#endif
