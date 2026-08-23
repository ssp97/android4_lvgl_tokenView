#include "token_view.h"

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

LV_FONT_DECLARE(lv_font_token_digits_112)

enum { PAGE_OVERVIEW = 0, PAGE_CODEX = 1, PAGE_OPENCODE = 2, PAGE_COUNT = 3 };

typedef struct token_view token_view_t;

typedef struct {
    token_view_t *view;
    int page;
} nav_target_t;

typedef struct {
    lv_obj_t *updated;
    lv_obj_t *clock;
} header_widgets_t;

typedef struct {
    lv_obj_t *percent;
    lv_obj_t *caption;
    lv_obj_t *status;
    lv_obj_t *countdown;
    lv_obj_t *date;
    lv_obj_t *bar;
    lv_color_t accent;
} quota_widgets_t;

typedef struct {
    lv_obj_t *percent;
    lv_obj_t *status;
    lv_obj_t *bar;
    lv_color_t accent;
} compact_widgets_t;

struct token_view {
    int width;
    int height;
    int current_page;
    lv_obj_t *root;
    lv_obj_t *pager;
    lv_obj_t *pages[PAGE_COUNT];
    lv_obj_t *dots[PAGE_COUNT][PAGE_COUNT];
    nav_target_t nav_targets[PAGE_COUNT];
    header_widgets_t headers[PAGE_COUNT];

    lv_obj_t *overview_codex_state;
    quota_widgets_t overview_codex_weekly;
    lv_obj_t *overview_opencode_state;
    compact_widgets_t overview_open_session;
    compact_widgets_t overview_open_weekly;
    compact_widgets_t overview_open_monthly;

    lv_obj_t *codex_session_card;
    lv_obj_t *codex_weekly_card;
    lv_obj_t *codex_info_card;
    quota_widgets_t codex_session;
    quota_widgets_t codex_weekly;
    lv_obj_t *codex_info_state;
    lv_obj_t *codex_info_reset;
    lv_obj_t *codex_info_date;
    lv_obj_t *codex_info_updated;

    quota_widgets_t open_session;
    quota_widgets_t open_weekly;
    quota_widgets_t open_monthly;

    token_quota_snapshot_t snapshots[TOKEN_PROVIDER_COUNT];
    bool has_snapshot[TOKEN_PROVIDER_COUNT];
    bool reset_refresh_requested;
    token_view_refresh_cb_t refresh_cb;
    void *refresh_user_data;
    lv_timer_t *clock_timer;
};

static const uint32_t COLOR_BACKGROUND = 0xF3F0E9;
static const uint32_t COLOR_CARD = 0xFCFBF7;
static const uint32_t COLOR_TEXT = 0x171714;
static const uint32_t COLOR_MUTED = 0x77766F;
static const uint32_t COLOR_TRACK = 0xDDD9D0;
static const uint32_t COLOR_CODEX = 0xF05A24;
static const uint32_t COLOR_OPENCODE = 0x006D72;
static const uint32_t COLOR_WARNING = 0xD13D32;

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                            uint32_t color, int x, int y, int width)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, x, y);
    if(width > 0) lv_obj_set_width(label, width);
    return label;
}

static lv_obj_t *make_card(lv_obj_t *parent, int x, int y, int width, int height)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, width, height);
    lv_obj_set_style_bg_color(card, lv_color_hex(COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 24, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

static lv_obj_t *make_bar(lv_obj_t *parent, int x, int y, int width, lv_color_t accent)
{
    lv_obj_t *bar = lv_bar_create(parent);
    lv_obj_set_pos(bar, x, y);
    lv_obj_set_size(bar, width, 7);
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar, accent, LV_PART_INDICATOR);
    return bar;
}

static quota_widgets_t make_quota(lv_obj_t *card, const char *caption, uint32_t accent,
                                  int percent_x, int percent_y, int bar_y, int bar_width)
{
    quota_widgets_t widgets;
    memset(&widgets, 0, sizeof(widgets));
    widgets.accent = lv_color_hex(accent);
    widgets.caption = make_label(card, caption, &lv_font_montserrat_20, COLOR_TEXT,
                                 percent_x, 22, bar_width);
    widgets.percent = make_label(card, "--", &lv_font_token_digits_112, accent,
                                 percent_x - 5, percent_y, bar_width + 30);
    widgets.status = make_label(card, "LOADING", &lv_font_montserrat_14, COLOR_MUTED,
                                percent_x, percent_y + 118, bar_width);
    widgets.bar = make_bar(card, percent_x, bar_y, bar_width, widgets.accent);
    widgets.countdown = make_label(card, "RESET --", &lv_font_montserrat_20, COLOR_TEXT,
                                   percent_x, bar_y + 22, bar_width);
    widgets.date = make_label(card, "--", &lv_font_montserrat_14, COLOR_MUTED,
                              percent_x, bar_y + 52, bar_width);
    return widgets;
}

static compact_widgets_t make_compact(lv_obj_t *card, const char *caption, uint32_t accent,
                                      int y, int width)
{
    compact_widgets_t widgets;
    memset(&widgets, 0, sizeof(widgets));
    widgets.accent = lv_color_hex(accent);
    make_label(card, caption, &lv_font_montserrat_20, COLOR_TEXT, 24, y, 190);
    widgets.percent = make_label(card, "--", &lv_font_montserrat_32, accent,
                                 width - 116, y - 8, 88);
    lv_obj_set_style_text_align(widgets.percent, LV_TEXT_ALIGN_RIGHT, 0);
    widgets.status = make_label(card, "UNAVAILABLE", &lv_font_montserrat_12, COLOR_MUTED,
                                24, y + 30, 190);
    widgets.bar = make_bar(card, 24, y + 52, width - 48, widgets.accent);
    return widgets;
}

static const char *snapshot_state_text(const token_quota_snapshot_t *snapshot)
{
    switch(snapshot->state) {
        case TOKEN_STATE_FRESH: return "LIVE";
        case TOKEN_STATE_STALE: return "STALE / CACHED";
        case TOKEN_STATE_OFFLINE: return "OFFLINE / CACHED";
        case TOKEN_STATE_AUTH_REQUIRED:
            return snapshot->provider == TOKEN_PROVIDER_CODEX ?
                "REPROVISION CODEX" : "REPROVISION OPENCODE";
        case TOKEN_STATE_ERROR: return "SERVICE ERROR / CACHED";
        default: return "LOADING";
    }
}

static void format_countdown(int64_t reset_ms, char *output, size_t output_size)
{
    const int64_t now_ms = (int64_t)time(NULL) * 1000LL;
    if(reset_ms <= 0) {
        snprintf(output, output_size, "RESET --");
        return;
    }
    int64_t seconds = (reset_ms - now_ms) / 1000LL;
    if(seconds <= 0) {
        snprintf(output, output_size, "RESETTING");
        return;
    }
    const long days = (long)(seconds / 86400LL);
    const long hours = (long)((seconds % 86400LL) / 3600LL);
    const long minutes = (long)((seconds % 3600LL) / 60LL);
    if(days > 0) snprintf(output, output_size, "RESET IN %ldD %02ldH", days, hours);
    else snprintf(output, output_size, "RESET IN %02ldH %02ldM", hours, minutes);
}

static void format_date(int64_t timestamp_ms, char *output, size_t output_size)
{
    if(timestamp_ms <= 0) {
        snprintf(output, output_size, "--");
        return;
    }
    const time_t seconds = (time_t)(timestamp_ms / 1000LL);
    struct tm local;
    localtime_r(&seconds, &local);
    strftime(output, output_size, "%b %d / %H:%M", &local);
    for(char *cursor = output; *cursor != '\0'; ++cursor) {
        if(*cursor >= 'a' && *cursor <= 'z') *cursor = (char)(*cursor - 'a' + 'A');
    }
}

static void format_updated(int64_t fetched_ms, char *output, size_t output_size)
{
    if(fetched_ms <= 0) {
        snprintf(output, output_size, "UPDATED --");
        return;
    }
    const time_t seconds = (time_t)(fetched_ms / 1000LL);
    struct tm local;
    localtime_r(&seconds, &local);
    strftime(output, output_size, "UPDATED %H:%M", &local);
}

static void update_quota(quota_widgets_t *widgets, bool present, int used, int64_t reset_ms,
                         const token_quota_snapshot_t *snapshot)
{
    char text[64];
    if(!present || used < 0) {
        lv_label_set_text(widgets->percent, "--");
        lv_label_set_text(widgets->status, "UNAVAILABLE");
        lv_obj_set_style_text_color(widgets->percent, lv_color_hex(COLOR_MUTED), 0);
        lv_bar_set_value(widgets->bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(widgets->bar, widgets->accent, LV_PART_INDICATOR);
        lv_label_set_text(widgets->countdown, "RESET --");
        lv_label_set_text(widgets->date, "--");
        return;
    }

    if(used < 0) used = 0;
    if(used > 100) used = 100;
    snprintf(text, sizeof(text), "%d%%", used);
    lv_label_set_text(widgets->percent, text);
    const lv_color_t quota_color = used >= 90 ? lv_color_hex(COLOR_WARNING) : widgets->accent;
    lv_obj_set_style_text_color(widgets->percent, quota_color, 0);
    lv_obj_set_style_bg_color(widgets->bar, quota_color, LV_PART_INDICATOR);
    lv_bar_set_value(widgets->bar, used, LV_ANIM_OFF);

    if(snapshot->state == TOKEN_STATE_AUTH_REQUIRED || snapshot->state == TOKEN_STATE_OFFLINE ||
       snapshot->state == TOKEN_STATE_ERROR || snapshot->state == TOKEN_STATE_STALE) {
        lv_label_set_text(widgets->status, snapshot_state_text(snapshot));
    }
    else {
        lv_label_set_text(widgets->status, used >= 100 ? "LIMIT REACHED" : "USED");
    }
    format_countdown(reset_ms, text, sizeof(text));
    lv_label_set_text(widgets->countdown, text);
    format_date(reset_ms, text, sizeof(text));
    lv_label_set_text(widgets->date, text);
}

static void update_compact(compact_widgets_t *widgets, bool present, int used,
                           const token_quota_snapshot_t *snapshot)
{
    char text[16];
    if(!present || used < 0) {
        lv_label_set_text(widgets->percent, "--");
        lv_label_set_text(widgets->status, "UNAVAILABLE");
        lv_obj_set_style_text_color(widgets->percent, lv_color_hex(COLOR_MUTED), 0);
        lv_bar_set_value(widgets->bar, 0, LV_ANIM_OFF);
        return;
    }
    if(used > 100) used = 100;
    if(used < 0) used = 0;
    snprintf(text, sizeof(text), "%d%%", used);
    lv_label_set_text(widgets->percent, text);
    const lv_color_t quota_color = used >= 90 ? lv_color_hex(COLOR_WARNING) : widgets->accent;
    lv_obj_set_style_text_color(widgets->percent, quota_color, 0);
    lv_obj_set_style_bg_color(widgets->bar, quota_color, LV_PART_INDICATOR);
    lv_bar_set_value(widgets->bar, used, LV_ANIM_OFF);
    if(snapshot->state == TOKEN_STATE_AUTH_REQUIRED || snapshot->state == TOKEN_STATE_OFFLINE ||
       snapshot->state == TOKEN_STATE_ERROR || snapshot->state == TOKEN_STATE_STALE) {
        lv_label_set_text(widgets->status, snapshot_state_text(snapshot));
    }
    else {
        lv_label_set_text(widgets->status, used >= 100 ? "LIMIT REACHED" : "USED");
    }
}

static void update_dots(token_view_t *view)
{
    for(int page = 0; page < PAGE_COUNT; ++page) {
        for(int dot = 0; dot < PAGE_COUNT; ++dot) {
            lv_obj_set_style_bg_color(view->dots[page][dot],
                lv_color_hex(dot == view->current_page ? COLOR_TEXT : 0xC8C4BA), 0);
            lv_obj_set_size(view->dots[page][dot], dot == view->current_page ? 18 : 8, 8);
        }
    }
}

static void go_to_page(token_view_t *view, int page)
{
    if(page < 0 || page >= PAGE_COUNT) return;
    view->current_page = page;
    lv_obj_scroll_to_x(view->pager, page * view->width, LV_ANIM_ON);
    update_dots(view);
}

static void nav_event(lv_event_t *event)
{
    nav_target_t *target = (nav_target_t *)lv_event_get_user_data(event);
    go_to_page(target->view, target->page);
}

static void refresh_event(lv_event_t *event)
{
    token_view_t *view = (token_view_t *)lv_event_get_user_data(event);
    if(view->refresh_cb != NULL) view->refresh_cb(view->refresh_user_data);
}

static void make_refresh_button(token_view_t *view, lv_obj_t *parent)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_pos(button, view->width - 319, 14);
    lv_obj_set_size(button, 36, 36);
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(COLOR_TRACK), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(button, lv_color_hex(COLOR_TRACK), 0);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_set_ext_click_area(button, 8);
    lv_obj_add_event_cb(button, refresh_event, LV_EVENT_CLICKED, view);

    lv_obj_t *icon = make_label(button, LV_SYMBOL_REFRESH, &lv_font_montserrat_20,
                                COLOR_TEXT, 0, 0, 24);
    lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(icon);
}

static void pager_event(lv_event_t *event)
{
    if(lv_event_get_code(event) != LV_EVENT_SCROLL_END) return;
    token_view_t *view = (token_view_t *)lv_event_get_user_data(event);
    const int scroll_x = lv_obj_get_scroll_x(view->pager);
    int page = (scroll_x + view->width / 2) / view->width;
    if(page < 0) page = 0;
    if(page >= PAGE_COUNT) page = PAGE_COUNT - 1;
    view->current_page = page;
    update_dots(view);
}

static void make_header(token_view_t *view, int page, const char *title, bool back)
{
    lv_obj_t *parent = view->pages[page];
    if(back) {
        lv_obj_t *back_label = make_label(parent, LV_SYMBOL_LEFT, &lv_font_montserrat_24,
                                          COLOR_TEXT, 26, 22, 32);
        lv_obj_add_flag(back_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(back_label, 14);
        lv_obj_add_event_cb(back_label, nav_event, LV_EVENT_CLICKED,
                            &view->nav_targets[PAGE_OVERVIEW]);
        make_label(parent, title, &lv_font_montserrat_24, COLOR_TEXT, 64, 20, 280);
    }
    else {
        make_label(parent, title, &lv_font_montserrat_24, COLOR_TEXT, 28, 20, 280);
    }
    make_refresh_button(view, parent);
    view->headers[page].updated = make_label(parent, "UPDATED --", &lv_font_montserrat_14,
                                             COLOR_MUTED, view->width - 275, 26, 160);
    lv_obj_set_style_text_align(view->headers[page].updated, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_flag(view->headers[page].updated, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(view->headers[page].updated, 12);
    lv_obj_add_event_cb(view->headers[page].updated, refresh_event, LV_EVENT_CLICKED, view);
    view->headers[page].clock = make_label(parent, "--:--", &lv_font_montserrat_20,
                                           COLOR_TEXT, view->width - 98, 20, 72);
    lv_obj_set_style_text_align(view->headers[page].clock, LV_TEXT_ALIGN_RIGHT, 0);
}

static void make_footer(token_view_t *view, int page)
{
    for(int dot = 0; dot < PAGE_COUNT; ++dot) {
        lv_obj_t *object = lv_obj_create(view->pages[page]);
        lv_obj_set_pos(object, view->width / 2 - 28 + dot * 24, view->height - 22);
        lv_obj_set_size(object, 8, 8);
        lv_obj_set_style_radius(object, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(object, 0, 0);
        lv_obj_set_style_pad_all(object, 0, 0);
        lv_obj_clear_flag(object, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(object, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(object, 10);
        lv_obj_add_event_cb(object, nav_event, LV_EVENT_CLICKED, &view->nav_targets[dot]);
        view->dots[page][dot] = object;
    }
}

static void build_overview(token_view_t *view)
{
    lv_obj_t *page = view->pages[PAGE_OVERVIEW];
    make_header(view, PAGE_OVERVIEW, "TOKEN VIEW", false);

    lv_obj_t *codex = make_card(page, 24, 70, 386, 356);
    lv_obj_add_flag(codex, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(codex, nav_event, LV_EVENT_CLICKED, &view->nav_targets[PAGE_CODEX]);
    make_label(codex, "CODEX", &lv_font_montserrat_20, COLOR_CODEX, 24, 20, 180);
    view->overview_codex_state = make_label(codex, "LOADING", &lv_font_montserrat_12,
                                            COLOR_MUTED, 206, 26, 154);
    lv_obj_set_style_text_align(view->overview_codex_state, LV_TEXT_ALIGN_RIGHT, 0);
    view->overview_codex_weekly = make_quota(codex, "WEEKLY", COLOR_CODEX,
                                             24, 88, 254, 338);
    lv_obj_set_pos(view->overview_codex_weekly.caption, 24, 55);

    lv_obj_t *open = make_card(page, 428, 70, 402, 356);
    lv_obj_add_flag(open, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(open, nav_event, LV_EVENT_CLICKED, &view->nav_targets[PAGE_OPENCODE]);
    make_label(open, "OPENCODE GO", &lv_font_montserrat_20, COLOR_OPENCODE, 24, 20, 200);
    view->overview_opencode_state = make_label(open, "LOADING", &lv_font_montserrat_12,
                                               COLOR_MUTED, 220, 26, 156);
    lv_obj_set_style_text_align(view->overview_opencode_state, LV_TEXT_ALIGN_RIGHT, 0);
    view->overview_open_session = make_compact(open, "5H SESSION", COLOR_OPENCODE, 70, 402);
    view->overview_open_weekly = make_compact(open, "WEEKLY", COLOR_OPENCODE, 162, 402);
    view->overview_open_monthly = make_compact(open, "MONTHLY", COLOR_OPENCODE, 254, 402);
    make_footer(view, PAGE_OVERVIEW);
}

static void build_codex(token_view_t *view)
{
    lv_obj_t *page = view->pages[PAGE_CODEX];
    make_header(view, PAGE_CODEX, "CODEX", true);

    view->codex_session_card = make_card(page, 28, 70, 384, 356);
    view->codex_session = make_quota(view->codex_session_card, "5H SESSION", COLOR_CODEX,
                                     26, 66, 252, 332);

    view->codex_weekly_card = make_card(page, 28, 70, 480, 356);
    view->codex_weekly = make_quota(view->codex_weekly_card, "WEEKLY", COLOR_CODEX,
                                    28, 66, 252, 424);

    view->codex_info_card = make_card(page, 528, 70, 298, 356);
    make_label(view->codex_info_card, "NEXT RESET", &lv_font_montserrat_14,
               COLOR_MUTED, 24, 28, 250);
    view->codex_info_reset = make_label(view->codex_info_card, "RESET --",
                                        &lv_font_montserrat_24, COLOR_TEXT, 24, 60, 250);
    view->codex_info_date = make_label(view->codex_info_card, "--",
                                       &lv_font_montserrat_20, COLOR_TEXT, 24, 104, 250);
    make_label(view->codex_info_card, "STATUS", &lv_font_montserrat_14,
               COLOR_MUTED, 24, 182, 250);
    view->codex_info_state = make_label(view->codex_info_card, "LOADING",
                                        &lv_font_montserrat_20, COLOR_CODEX, 24, 214, 250);
    view->codex_info_updated = make_label(view->codex_info_card, "UPDATED --",
                                          &lv_font_montserrat_14, COLOR_MUTED, 24, 302, 250);
    lv_obj_add_flag(view->codex_info_updated, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(view->codex_info_updated, 12);
    lv_obj_add_event_cb(view->codex_info_updated, refresh_event, LV_EVENT_CLICKED, view);
    lv_obj_add_flag(view->codex_session_card, LV_OBJ_FLAG_HIDDEN);
    make_footer(view, PAGE_CODEX);
}

static void build_opencode(token_view_t *view)
{
    lv_obj_t *page = view->pages[PAGE_OPENCODE];
    make_header(view, PAGE_OPENCODE, "OPENCODE GO", true);

    lv_obj_t *session_card = make_card(page, 28, 70, 386, 356);
    view->open_session = make_quota(session_card, "5H SESSION", COLOR_OPENCODE,
                                    26, 66, 252, 334);

    lv_obj_t *weekly_card = make_card(page, 432, 70, 394, 168);
    make_label(weekly_card, "WEEKLY", &lv_font_montserrat_20, COLOR_TEXT, 24, 18, 160);
    view->open_weekly.accent = lv_color_hex(COLOR_OPENCODE);
    view->open_weekly.percent = make_label(weekly_card, "--", &lv_font_montserrat_48,
                                           COLOR_OPENCODE, 224, 12, 144);
    lv_obj_set_style_text_align(view->open_weekly.percent, LV_TEXT_ALIGN_RIGHT, 0);
    view->open_weekly.status = make_label(weekly_card, "UNAVAILABLE", &lv_font_montserrat_12,
                                          COLOR_MUTED, 24, 58, 180);
    view->open_weekly.bar = make_bar(weekly_card, 24, 88, 346, view->open_weekly.accent);
    view->open_weekly.countdown = make_label(weekly_card, "RESET --", &lv_font_montserrat_14,
                                             COLOR_TEXT, 24, 108, 220);
    view->open_weekly.date = make_label(weekly_card, "--", &lv_font_montserrat_12,
                                        COLOR_MUTED, 246, 111, 124);
    lv_obj_set_style_text_align(view->open_weekly.date, LV_TEXT_ALIGN_RIGHT, 0);

    lv_obj_t *monthly_card = make_card(page, 432, 254, 394, 172);
    make_label(monthly_card, "MONTHLY", &lv_font_montserrat_20, COLOR_TEXT, 24, 18, 160);
    view->open_monthly.accent = lv_color_hex(COLOR_OPENCODE);
    view->open_monthly.percent = make_label(monthly_card, "--", &lv_font_montserrat_48,
                                            COLOR_OPENCODE, 224, 12, 144);
    lv_obj_set_style_text_align(view->open_monthly.percent, LV_TEXT_ALIGN_RIGHT, 0);
    view->open_monthly.status = make_label(monthly_card, "UNAVAILABLE", &lv_font_montserrat_12,
                                           COLOR_MUTED, 24, 58, 180);
    view->open_monthly.bar = make_bar(monthly_card, 24, 88, 346, view->open_monthly.accent);
    view->open_monthly.countdown = make_label(monthly_card, "RESET --", &lv_font_montserrat_14,
                                              COLOR_TEXT, 24, 108, 220);
    view->open_monthly.date = make_label(monthly_card, "--", &lv_font_montserrat_12,
                                         COLOR_MUTED, 246, 111, 124);
    lv_obj_set_style_text_align(view->open_monthly.date, LV_TEXT_ALIGN_RIGHT, 0);
    make_footer(view, PAGE_OPENCODE);
}

static void update_headers(token_view_t *view)
{
    char updated[32];
    int64_t codex_time = view->has_snapshot[TOKEN_PROVIDER_CODEX] ?
        view->snapshots[TOKEN_PROVIDER_CODEX].fetched_at_ms : 0;
    int64_t open_time = view->has_snapshot[TOKEN_PROVIDER_OPENCODE] ?
        view->snapshots[TOKEN_PROVIDER_OPENCODE].fetched_at_ms : 0;
    format_updated(codex_time > open_time ? codex_time : open_time, updated, sizeof(updated));
    lv_label_set_text(view->headers[PAGE_OVERVIEW].updated, updated);
    format_updated(codex_time, updated, sizeof(updated));
    lv_label_set_text(view->headers[PAGE_CODEX].updated, updated);
    lv_label_set_text(view->codex_info_updated, updated);
    format_updated(open_time, updated, sizeof(updated));
    lv_label_set_text(view->headers[PAGE_OPENCODE].updated, updated);
}

static void update_codex(token_view_t *view)
{
    const token_quota_snapshot_t *snapshot = &view->snapshots[TOKEN_PROVIDER_CODEX];
    const bool session_present = (snapshot->present_mask & TOKEN_MASK_SESSION) != 0;
    const bool weekly_present = (snapshot->present_mask & TOKEN_MASK_WEEKLY) != 0;
    lv_label_set_text(view->overview_codex_state, snapshot_state_text(snapshot));
    update_quota(&view->overview_codex_weekly, weekly_present, snapshot->weekly_used,
                 snapshot->weekly_resets_at_ms, snapshot);

    update_quota(&view->codex_session, session_present, snapshot->session_used,
                 snapshot->session_resets_at_ms, snapshot);
    update_quota(&view->codex_weekly, weekly_present, snapshot->weekly_used,
                 snapshot->weekly_resets_at_ms, snapshot);
    lv_label_set_text(view->codex_info_state, snapshot_state_text(snapshot));
    char text[64];
    format_countdown(snapshot->weekly_resets_at_ms, text, sizeof(text));
    lv_label_set_text(view->codex_info_reset, text);
    format_date(snapshot->weekly_resets_at_ms, text, sizeof(text));
    lv_label_set_text(view->codex_info_date, text);

    if(session_present) {
        lv_obj_clear_flag(view->codex_session_card, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(view->codex_weekly_card, 430, 70);
        lv_obj_set_width(view->codex_weekly_card, 396);
        lv_obj_set_width(view->codex_weekly.bar, 340);
        lv_obj_add_flag(view->codex_info_card, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_add_flag(view->codex_session_card, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(view->codex_weekly_card, 28, 70);
        lv_obj_set_width(view->codex_weekly_card, 480);
        lv_obj_set_width(view->codex_weekly.bar, 424);
        lv_obj_clear_flag(view->codex_info_card, LV_OBJ_FLAG_HIDDEN);
    }
}

static void update_opencode(token_view_t *view)
{
    const token_quota_snapshot_t *snapshot = &view->snapshots[TOKEN_PROVIDER_OPENCODE];
    const bool session = (snapshot->present_mask & TOKEN_MASK_SESSION) != 0;
    const bool weekly = (snapshot->present_mask & TOKEN_MASK_WEEKLY) != 0;
    const bool monthly = (snapshot->present_mask & TOKEN_MASK_MONTHLY) != 0;
    lv_label_set_text(view->overview_opencode_state, snapshot_state_text(snapshot));
    update_compact(&view->overview_open_session, session, snapshot->session_used, snapshot);
    update_compact(&view->overview_open_weekly, weekly, snapshot->weekly_used, snapshot);
    update_compact(&view->overview_open_monthly, monthly, snapshot->monthly_used, snapshot);
    update_quota(&view->open_session, session, snapshot->session_used,
                 snapshot->session_resets_at_ms, snapshot);
    update_quota(&view->open_weekly, weekly, snapshot->weekly_used,
                 snapshot->weekly_resets_at_ms, snapshot);
    update_quota(&view->open_monthly, monthly, snapshot->monthly_used,
                 snapshot->monthly_resets_at_ms, snapshot);
}

static void update_clock(lv_timer_t *timer)
{
    token_view_t *view = (token_view_t *)timer->user_data;
    const time_t now = time(NULL);
    struct tm local;
    char text[64];
    localtime_r(&now, &local);
    strftime(text, sizeof(text), "%H:%M", &local);
    for(int page = 0; page < PAGE_COUNT; ++page) {
        lv_label_set_text(view->headers[page].clock, text);
    }

    if(view->has_snapshot[TOKEN_PROVIDER_CODEX]) update_codex(view);
    if(view->has_snapshot[TOKEN_PROVIDER_OPENCODE]) update_opencode(view);

    const int64_t now_ms = (int64_t)now * 1000LL;
    bool expired = false;
    for(int provider = 0; provider < TOKEN_PROVIDER_COUNT; ++provider) {
        if(!view->has_snapshot[provider]) continue;
        token_quota_snapshot_t *snapshot = &view->snapshots[provider];
        if((snapshot->present_mask & TOKEN_MASK_SESSION) && snapshot->session_resets_at_ms > 0 &&
           snapshot->session_resets_at_ms <= now_ms) expired = true;
        if((snapshot->present_mask & TOKEN_MASK_WEEKLY) && snapshot->weekly_resets_at_ms > 0 &&
           snapshot->weekly_resets_at_ms <= now_ms) expired = true;
        if((snapshot->present_mask & TOKEN_MASK_MONTHLY) && snapshot->monthly_resets_at_ms > 0 &&
           snapshot->monthly_resets_at_ms <= now_ms) expired = true;
    }
    if(expired && !view->reset_refresh_requested) {
        view->reset_refresh_requested = true;
        if(view->refresh_cb != NULL) view->refresh_cb(view->refresh_user_data);
    }
}

token_view_t *token_view_create(int width, int height,
                                token_view_refresh_cb_t refresh_cb,
                                void *refresh_user_data)
{
    token_view_t *view = calloc(1, sizeof(*view));
    if(view == NULL) return NULL;
    view->width = width;
    view->height = height;
    view->refresh_cb = refresh_cb;
    view->refresh_user_data = refresh_user_data;
    for(int index = 0; index < PAGE_COUNT; ++index) {
        view->nav_targets[index].view = view;
        view->nav_targets[index].page = index;
    }

    lv_obj_t *screen = lv_scr_act();
    lv_obj_set_style_bg_color(screen, lv_color_hex(COLOR_BACKGROUND), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(screen, 0, 0);

    view->root = lv_obj_create(screen);
    lv_obj_set_pos(view->root, 0, 0);
    lv_obj_set_size(view->root, width, height);
    lv_obj_set_style_bg_color(view->root, lv_color_hex(COLOR_BACKGROUND), 0);
    lv_obj_set_style_bg_opa(view->root, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(view->root, 0, 0);
    lv_obj_set_style_pad_all(view->root, 0, 0);
    lv_obj_clear_flag(view->root, LV_OBJ_FLAG_SCROLLABLE);

    view->pager = lv_obj_create(view->root);
    lv_obj_set_pos(view->pager, 0, 0);
    lv_obj_set_size(view->pager, width, height);
    lv_obj_set_style_bg_opa(view->pager, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(view->pager, 0, 0);
    lv_obj_set_style_pad_all(view->pager, 0, 0);
    lv_obj_set_style_radius(view->pager, 0, 0);
    lv_obj_set_style_anim_time(view->pager, 180, 0);
    lv_obj_set_scroll_dir(view->pager, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(view->pager, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scrollbar_mode(view->pager, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(view->pager, LV_OBJ_FLAG_SCROLL_ONE);
    lv_obj_add_event_cb(view->pager, pager_event, LV_EVENT_SCROLL_END, view);

    for(int page = 0; page < PAGE_COUNT; ++page) {
        lv_obj_t *object = lv_obj_create(view->pager);
        lv_obj_set_pos(object, page * width, 0);
        lv_obj_set_size(object, width, height);
        lv_obj_set_style_bg_color(object, lv_color_hex(COLOR_BACKGROUND), 0);
        lv_obj_set_style_bg_opa(object, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(object, 0, 0);
        lv_obj_set_style_pad_all(object, 0, 0);
        lv_obj_set_style_radius(object, 0, 0);
        lv_obj_clear_flag(object, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(object, LV_OBJ_FLAG_SNAPPABLE);
        view->pages[page] = object;
    }

    build_overview(view);
    build_codex(view);
    build_opencode(view);
    update_dots(view);
    view->clock_timer = lv_timer_create(update_clock, 1000, view);
    lv_timer_ready(view->clock_timer);
    return view;
}

void token_view_update(token_view_t *view, const token_quota_snapshot_t *snapshot)
{
    if(view == NULL || snapshot == NULL || snapshot->provider < 0 ||
       snapshot->provider >= TOKEN_PROVIDER_COUNT) return;
    view->snapshots[snapshot->provider] = *snapshot;
    view->has_snapshot[snapshot->provider] = true;
    view->reset_refresh_requested = false;
    if(snapshot->provider == TOKEN_PROVIDER_CODEX) update_codex(view);
    else update_opencode(view);
    update_headers(view);
}

void token_view_destroy(token_view_t *view)
{
    if(view == NULL) return;
    if(view->clock_timer != NULL) lv_timer_del(view->clock_timer);
    if(view->root != NULL) lv_obj_del(view->root);
    free(view);
}
