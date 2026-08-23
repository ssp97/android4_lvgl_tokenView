#include <android/input.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lvgl.h"
#include "demos/lv_demos.h"

#define LOG_TAG "LVGL-KitKat"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

enum { DRAW_BUFFER_LINES = 40 };

typedef struct {
    struct android_app *app;
    ANativeWindow *window;

    bool lvgl_ready;
    int32_t width;
    int32_t height;
    lv_color_t *framebuffer;
    lv_color_t *draw_pixels;
    lv_disp_draw_buf_t draw_buffer;
    lv_disp_drv_t display_driver;
    lv_indev_drv_t input_driver;

    int32_t touch_x;
    int32_t touch_y;
    bool touch_pressed;
    bool touch_press_pending;
    bool touch_release_pending;

    uint64_t last_tick_ms;
} app_state_t;

static uint64_t monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return ((uint64_t)now.tv_sec * 1000ULL) + ((uint64_t)now.tv_nsec / 1000000ULL);
}

static void present_frame(app_state_t *state)
{
    if(state->window == NULL || state->framebuffer == NULL) return;

    ANativeWindow_Buffer out;
    if(ANativeWindow_lock(state->window, &out, NULL) != 0) {
        LOGE("ANativeWindow_lock failed");
        return;
    }

    const int32_t copy_width = out.width < state->width ? out.width : state->width;
    const int32_t copy_height = out.height < state->height ? out.height : state->height;

    if(out.format == WINDOW_FORMAT_RGB_565) {
        uint16_t *destination = (uint16_t *)out.bits;
        for(int32_t y = 0; y < copy_height; ++y) {
            memcpy(destination + ((size_t)y * out.stride),
                   state->framebuffer + ((size_t)y * state->width),
                   (size_t)copy_width * sizeof(uint16_t));
        }
    }
    else if(out.format == WINDOW_FORMAT_RGBA_8888 || out.format == WINDOW_FORMAT_RGBX_8888) {
        uint32_t *destination = (uint32_t *)out.bits;
        for(int32_t y = 0; y < copy_height; ++y) {
            const uint16_t *source = (const uint16_t *)(state->framebuffer + ((size_t)y * state->width));
            uint32_t *row = destination + ((size_t)y * out.stride);
            for(int32_t x = 0; x < copy_width; ++x) {
                const uint16_t pixel = source[x];
                const uint8_t red = (uint8_t)(((pixel >> 11) & 0x1FU) * 255U / 31U);
                const uint8_t green = (uint8_t)(((pixel >> 5) & 0x3FU) * 255U / 63U);
                const uint8_t blue = (uint8_t)((pixel & 0x1FU) * 255U / 31U);
                /* RGBA bytes on little-endian Android. */
                row[x] = 0xFF000000U | ((uint32_t)blue << 16) |
                         ((uint32_t)green << 8) | red;
            }
        }
    }
    else {
        LOGE("Unsupported window format: %d", out.format);
    }

    ANativeWindow_unlockAndPost(state->window);
}

static void display_flush(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels)
{
    app_state_t *state = (app_state_t *)driver->user_data;
    const int32_t area_width = area->x2 - area->x1 + 1;

    for(int32_t y = area->y1; y <= area->y2; ++y) {
        memcpy(state->framebuffer + ((size_t)y * state->width) + area->x1,
               pixels + ((size_t)(y - area->y1) * area_width),
               (size_t)area_width * sizeof(lv_color_t));
    }

    if(lv_disp_flush_is_last(driver)) present_frame(state);
    lv_disp_flush_ready(driver);
}

static void touch_read(lv_indev_drv_t *driver, lv_indev_data_t *data)
{
    app_state_t *state = (app_state_t *)driver->user_data;
    data->point.x = (lv_coord_t)state->touch_x;
    data->point.y = (lv_coord_t)state->touch_y;

    /* Preserve a very short Android tap even if DOWN and UP arrive between LVGL scans. */
    if(state->touch_press_pending) {
        state->touch_press_pending = false;
        data->state = LV_INDEV_STATE_PRESSED;
        data->continue_reading = state->touch_release_pending;
    }
    else if(state->touch_release_pending) {
        state->touch_release_pending = false;
        data->state = LV_INDEV_STATE_RELEASED;
        data->continue_reading = false;
    }
    else {
        data->state = state->touch_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
        data->continue_reading = false;
    }
}

static bool initialize_lvgl(app_state_t *state)
{
    state->window = state->app->window;
    if(state->window == NULL) return false;

    const int format_result = ANativeWindow_setBuffersGeometry(
        state->window, 0, 0, WINDOW_FORMAT_RGB_565);
    if(format_result != 0) LOGI("RGB565 surface request was not accepted: %d", format_result);

    const int32_t width = ANativeWindow_getWidth(state->window);
    const int32_t height = ANativeWindow_getHeight(state->window);
    if(width <= 0 || height <= 0) {
        LOGE("Invalid surface size: %dx%d", width, height);
        return false;
    }

    if(state->lvgl_ready) {
        if(width != state->width || height != state->height) {
            LOGE("Surface resized from %dx%d to %dx%d; restart required", state->width, state->height,
                 width, height);
            return false;
        }
        present_frame(state);
        state->last_tick_ms = monotonic_ms();
        LOGI("Surface restored: %dx%d", width, height);
        return true;
    }

    state->width = width;
    state->height = height;
    state->framebuffer = calloc((size_t)width * height, sizeof(lv_color_t));
    state->draw_pixels = malloc((size_t)width * DRAW_BUFFER_LINES * sizeof(lv_color_t));
    if(state->framebuffer == NULL || state->draw_pixels == NULL) {
        LOGE("Unable to allocate LVGL buffers for %dx%d", width, height);
        free(state->framebuffer);
        free(state->draw_pixels);
        state->framebuffer = NULL;
        state->draw_pixels = NULL;
        return false;
    }

    lv_init();
    lv_disp_draw_buf_init(&state->draw_buffer, state->draw_pixels, NULL,
                          (uint32_t)(width * DRAW_BUFFER_LINES));

    lv_disp_drv_init(&state->display_driver);
    state->display_driver.hor_res = width;
    state->display_driver.ver_res = height;
    state->display_driver.flush_cb = display_flush;
    state->display_driver.draw_buf = &state->draw_buffer;
    state->display_driver.user_data = state;
    lv_disp_drv_register(&state->display_driver);

    /* LVGL keeps this pointer, so the driver must live as long as the app state. */
    lv_indev_drv_init(&state->input_driver);
    state->input_driver.type = LV_INDEV_TYPE_POINTER;
    state->input_driver.read_cb = touch_read;
    state->input_driver.user_data = state;
    lv_indev_drv_register(&state->input_driver);

    lv_demo_widgets();
    state->last_tick_ms = monotonic_ms();
    state->lvgl_ready = true;
    LOGI("LVGL widgets demo initialized: %dx%d RGB565", width, height);
    return true;
}

static void handle_command(struct android_app *app, int32_t command)
{
    app_state_t *state = (app_state_t *)app->userData;
    switch(command) {
        case APP_CMD_INIT_WINDOW:
            initialize_lvgl(state);
            break;
        case APP_CMD_TERM_WINDOW:
            state->window = NULL;
            state->touch_pressed = false;
            state->touch_press_pending = false;
            state->touch_release_pending = true;
            LOGI("Surface released");
            break;
        default:
            break;
    }
}

static int32_t handle_input(struct android_app *app, AInputEvent *event)
{
    app_state_t *state = (app_state_t *)app->userData;
    if(AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION || !state->lvgl_ready) return 0;

    const int32_t action = AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK;
    if(action == AMOTION_EVENT_ACTION_DOWN || action == AMOTION_EVENT_ACTION_MOVE) {
        int32_t x = (int32_t)AMotionEvent_getX(event, 0);
        int32_t y = (int32_t)AMotionEvent_getY(event, 0);
        if(x < 0) x = 0;
        if(y < 0) y = 0;
        if(x >= state->width) x = state->width - 1;
        if(y >= state->height) y = state->height - 1;
        state->touch_x = x;
        state->touch_y = y;
        state->touch_pressed = true;
        if(action == AMOTION_EVENT_ACTION_DOWN) state->touch_press_pending = true;
        return 1;
    }

    if(action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_CANCEL) {
        state->touch_pressed = false;
        state->touch_release_pending = true;
        return 1;
    }

    return 0;
}

void android_main(struct android_app *app)
{
    app_state_t state;
    memset(&state, 0, sizeof(state));
    state.app = app;
    app->userData = &state;
    app->onAppCmd = handle_command;
    app->onInputEvent = handle_input;

    LOGI("NativeActivity started");

    while(!app->destroyRequested) {
        const int timeout_ms = (state.lvgl_ready && state.window != NULL) ? 5 : -1;
        int events;
        struct android_poll_source *source;
        int ident = ALooper_pollAll(timeout_ms, NULL, &events, (void **)&source);

        if(ident >= 0) {
            do {
                if(source != NULL) source->process(app, source);
                if(app->destroyRequested) break;
                ident = ALooper_pollAll(0, NULL, &events, (void **)&source);
            } while(ident >= 0);
        }

        if(state.lvgl_ready && state.window != NULL && !app->destroyRequested) {
            const uint64_t now = monotonic_ms();
            uint64_t elapsed = now - state.last_tick_ms;
            if(elapsed > 1000U) elapsed = 1000U;
            lv_tick_inc((uint32_t)elapsed);
            state.last_tick_ms = now;
            lv_timer_handler();
        }
    }

    free(state.framebuffer);
    free(state.draw_pixels);
    LOGI("NativeActivity stopped");
}
