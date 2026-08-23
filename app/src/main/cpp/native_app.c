#include <android/input.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <pthread.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lvgl.h"
#include "token_view.h"

#define LOG_TAG "LVGL-KitKat"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

/* Fewer render chunks reduce per-frame overhead while staying friendly to old devices. */
enum { DRAW_BUFFER_LINES = 80 };

typedef struct {
    struct android_app *app;
    ANativeWindow *window;

    bool lvgl_ready;
    int32_t surface_width;
    int32_t surface_height;
    int32_t viewport_left;
    int32_t viewport_top;
    int32_t width;
    int32_t height;
    lv_color_t *framebuffer;
    lv_color_t *draw_pixels;
    lv_disp_draw_buf_t draw_buffer;
    lv_disp_drv_t display_driver;
    lv_indev_drv_t input_driver;
    token_view_t *token_view;

    int32_t touch_x;
    int32_t touch_y;
    bool touch_pressed;
    bool touch_press_pending;
    bool touch_release_pending;

    uint64_t last_tick_ms;
    uint32_t next_timer_wait_ms;

    pthread_mutex_t snapshot_mutex;
    bool snapshot_pending[TOKEN_PROVIDER_COUNT];
    token_quota_snapshot_t pending_snapshots[TOKEN_PROVIDER_COUNT];
} app_state_t;

static JNIEnv *attach_java(app_state_t *state, bool *did_attach)
{
    JNIEnv *environment = NULL;
    *did_attach = false;
    JavaVM *vm = state->app->activity->vm;
    const jint result = (*vm)->GetEnv(vm, (void **)&environment, JNI_VERSION_1_6);
    if(result == JNI_OK) return environment;
    if((*vm)->AttachCurrentThread(vm, &environment, NULL) != JNI_OK) return NULL;
    *did_attach = true;
    return environment;
}

static void detach_java(app_state_t *state, bool did_attach)
{
    if(did_attach) (*state->app->activity->vm)->DetachCurrentThread(state->app->activity->vm);
}

static void call_activity_void(app_state_t *state, const char *method_name,
                               const char *signature, jlong argument, bool has_argument)
{
    bool did_attach;
    JNIEnv *environment = attach_java(state, &did_attach);
    if(environment == NULL) return;
    jobject activity = state->app->activity->clazz;
    jclass activity_class = (*environment)->GetObjectClass(environment, activity);
    jmethodID method = (*environment)->GetMethodID(environment, activity_class,
                                                   method_name, signature);
    if(method != NULL) {
        if(has_argument) (*environment)->CallVoidMethod(environment, activity, method, argument);
        else (*environment)->CallVoidMethod(environment, activity, method);
    }
    if((*environment)->ExceptionCheck(environment)) {
        (*environment)->ExceptionClear(environment);
        LOGE("Activity bridge call failed: %s", method_name);
    }
    (*environment)->DeleteLocalRef(environment, activity_class);
    detach_java(state, did_attach);
}

static void set_native_handle(app_state_t *state, jlong handle)
{
    call_activity_void(state, "setNativeHandle", "(J)V", handle, true);
}

static void request_quota_refresh(void *user_data)
{
    app_state_t *state = (app_state_t *)user_data;
    call_activity_void(state, "requestQuotaRefresh", "()V", 0, false);
}

JNIEXPORT void JNICALL
Java_com_example_lvglkitkat_TokenViewActivity_nativeOnQuotaSnapshot(
    JNIEnv *environment, jclass activity_class, jlong native_handle,
    jint provider, jint state_value, jlong fetched_at, jint present_mask,
    jint session_used, jlong session_resets_at, jint weekly_used,
    jlong weekly_resets_at, jint monthly_used, jlong monthly_resets_at,
    jstring error_code)
{
    (void)activity_class;
    if(native_handle == 0 || provider < 0 || provider >= TOKEN_PROVIDER_COUNT) return;
    app_state_t *state = (app_state_t *)(intptr_t)native_handle;
    token_quota_snapshot_t snapshot;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.provider = provider;
    snapshot.state = state_value;
    snapshot.fetched_at_ms = fetched_at;
    snapshot.present_mask = present_mask;
    snapshot.session_used = session_used;
    snapshot.session_resets_at_ms = session_resets_at;
    snapshot.weekly_used = weekly_used;
    snapshot.weekly_resets_at_ms = weekly_resets_at;
    snapshot.monthly_used = monthly_used;
    snapshot.monthly_resets_at_ms = monthly_resets_at;
    if(error_code != NULL) {
        const char *error = (*environment)->GetStringUTFChars(environment, error_code, NULL);
        if(error != NULL) {
            snprintf(snapshot.error_code, sizeof(snapshot.error_code), "%s", error);
            (*environment)->ReleaseStringUTFChars(environment, error_code, error);
        }
    }

    pthread_mutex_lock(&state->snapshot_mutex);
    state->pending_snapshots[provider] = snapshot;
    state->snapshot_pending[provider] = true;
    pthread_mutex_unlock(&state->snapshot_mutex);
    ALooper_wake(state->app->looper);
}

static void consume_pending_snapshots(app_state_t *state)
{
    if(state->token_view == NULL) return;
    token_quota_snapshot_t pending[TOKEN_PROVIDER_COUNT];
    bool available[TOKEN_PROVIDER_COUNT] = { false, false };
    pthread_mutex_lock(&state->snapshot_mutex);
    for(int provider = 0; provider < TOKEN_PROVIDER_COUNT; ++provider) {
        if(state->snapshot_pending[provider]) {
            pending[provider] = state->pending_snapshots[provider];
            state->snapshot_pending[provider] = false;
            available[provider] = true;
        }
    }
    pthread_mutex_unlock(&state->snapshot_mutex);
    for(int provider = 0; provider < TOKEN_PROVIDER_COUNT; ++provider) {
        if(available[provider]) token_view_update(state->token_view, &pending[provider]);
    }
}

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

    const int32_t available_width = out.width - state->viewport_left;
    const int32_t available_height = out.height - state->viewport_top;
    const int32_t copy_width = available_width < state->width ? available_width : state->width;
    const int32_t copy_height = available_height < state->height ? available_height : state->height;
    if(copy_width <= 0 || copy_height <= 0) {
        ANativeWindow_unlockAndPost(state->window);
        return;
    }

    if(out.format == WINDOW_FORMAT_RGB_565) {
        uint16_t *destination = (uint16_t *)out.bits;
        for(int32_t y = 0; y < copy_height; ++y) {
            memcpy(destination + ((size_t)(y + state->viewport_top) * out.stride) +
                       state->viewport_left,
                   state->framebuffer + ((size_t)y * state->width),
                   (size_t)copy_width * sizeof(uint16_t));
        }
    }
    else if(out.format == WINDOW_FORMAT_RGBA_8888 || out.format == WINDOW_FORMAT_RGBX_8888) {
        uint32_t *destination = (uint32_t *)out.bits;
        for(int32_t y = 0; y < copy_height; ++y) {
            const uint16_t *source = (const uint16_t *)(state->framebuffer + ((size_t)y * state->width));
            uint32_t *row = destination + ((size_t)(y + state->viewport_top) * out.stride) +
                            state->viewport_left;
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

    const int32_t surface_width = ANativeWindow_getWidth(state->window);
    const int32_t surface_height = ANativeWindow_getHeight(state->window);
    if(surface_width <= 0 || surface_height <= 0) {
        LOGE("Invalid surface size: %dx%d", surface_width, surface_height);
        return false;
    }

    int32_t viewport_left = 0;
    int32_t viewport_top = 0;
    int32_t viewport_right = surface_width;
    int32_t viewport_bottom = surface_height;
    const ARect content = state->app->contentRect;
    if(content.right > content.left && content.bottom > content.top) {
        viewport_left = content.left < 0 ? 0 : content.left;
        viewport_top = content.top < 0 ? 0 : content.top;
        viewport_right = content.right > surface_width ? surface_width : content.right;
        viewport_bottom = content.bottom > surface_height ? surface_height : content.bottom;
    }

    const int32_t width = viewport_right - viewport_left;
    const int32_t height = viewport_bottom - viewport_top;
    if(width <= 0 || height <= 0) {
        LOGE("Invalid content viewport: [%d,%d]-[%d,%d]", viewport_left, viewport_top,
             viewport_right, viewport_bottom);
        return false;
    }

    if(state->lvgl_ready) {
        if(width != state->width || height != state->height) {
            /* KitKat briefly reports the natural portrait size while a landscape window is
             * reattached. Pause rendering until the final content rect arrives. */
            state->window = NULL;
            LOGI("Waiting through transient viewport %dx%d (expected %dx%d)", width, height,
                 state->width, state->height);
            return false;
        }
        state->surface_width = surface_width;
        state->surface_height = surface_height;
        state->viewport_left = viewport_left;
        state->viewport_top = viewport_top;
        present_frame(state);
        state->last_tick_ms = monotonic_ms();
        LOGI("Surface restored: %dx%d, viewport [%d,%d] %dx%d", surface_width,
             surface_height, viewport_left, viewport_top, width, height);
        return true;
    }

    state->surface_width = surface_width;
    state->surface_height = surface_height;
    state->viewport_left = viewport_left;
    state->viewport_top = viewport_top;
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

    state->token_view = token_view_create(width, height, request_quota_refresh, state);
    if(state->token_view == NULL) {
        LOGE("Unable to create Token View UI");
        return false;
    }
    state->last_tick_ms = monotonic_ms();
    state->next_timer_wait_ms = 1;
    state->lvgl_ready = true;
    consume_pending_snapshots(state);
    LOGI("Token View initialized: surface %dx%d, viewport [%d,%d] %dx%d RGB565",
         surface_width, surface_height, viewport_left, viewport_top, width, height);
    return true;
}

static void handle_command(struct android_app *app, int32_t command)
{
    app_state_t *state = (app_state_t *)app->userData;
    switch(command) {
        case APP_CMD_INIT_WINDOW:
            LOGI("Content rect at window init: [%d,%d]-[%d,%d]",
                 app->contentRect.left, app->contentRect.top,
                 app->contentRect.right, app->contentRect.bottom);
            if(app->contentRect.right > app->contentRect.left &&
               app->contentRect.bottom > app->contentRect.top) {
                initialize_lvgl(state);
            }
            else {
                state->window = app->window;
                LOGI("Waiting for the status-bar content rect before initializing LVGL");
            }
            break;
        case APP_CMD_CONTENT_RECT_CHANGED:
            LOGI("Content rect changed: [%d,%d]-[%d,%d]",
                 app->contentRect.left, app->contentRect.top,
                 app->contentRect.right, app->contentRect.bottom);
            if(app->window != NULL) initialize_lvgl(state);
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
        int32_t x = (int32_t)AMotionEvent_getX(event, 0) - state->viewport_left;
        int32_t y = (int32_t)AMotionEvent_getY(event, 0) - state->viewport_top;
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
    pthread_mutex_init(&state.snapshot_mutex, NULL);
    state.app = app;
    app->userData = &state;
    app->onAppCmd = handle_command;
    app->onInputEvent = handle_input;

    set_native_handle(&state, (jlong)(intptr_t)&state);
    LOGI("Token View NativeActivity started");

    while(!app->destroyRequested) {
        int timeout_ms = -1;
        if(state.lvgl_ready && state.window != NULL) {
            uint32_t wait = state.next_timer_wait_ms;
            if(wait == LV_NO_TIMER_READY || wait > 1000U) wait = 1000U;
            if(wait < 1U) wait = 1U;
            timeout_ms = (int)wait;
        }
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

        consume_pending_snapshots(&state);
        if(state.lvgl_ready && state.window != NULL && !app->destroyRequested) {
            const uint64_t now = monotonic_ms();
            uint64_t elapsed = now - state.last_tick_ms;
            if(elapsed > 1000U) elapsed = 1000U;
            lv_tick_inc((uint32_t)elapsed);
            state.last_tick_ms = now;
            const uint64_t handler_started_ms = monotonic_ms();
            uint32_t next_wait = lv_timer_handler();
            const uint64_t handler_elapsed_ms = monotonic_ms() - handler_started_ms;
            /* LVGL's manual tick does not advance while rendering. Account for that work so a
             * 16 ms animation timer produces a 16 ms frame period, not render-time + 16 ms. */
            if(next_wait != LV_NO_TIMER_READY) {
                next_wait = next_wait > handler_elapsed_ms ?
                    next_wait - (uint32_t)handler_elapsed_ms : 1U;
            }
            state.next_timer_wait_ms = next_wait;
        }
    }

    set_native_handle(&state, 0);
    if(state.token_view != NULL) token_view_destroy(state.token_view);
    free(state.framebuffer);
    free(state.draw_pixels);
    pthread_mutex_destroy(&state.snapshot_mutex);
    LOGI("Token View NativeActivity stopped");
}
