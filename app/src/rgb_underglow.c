/*
 * Copyright (c) 2020 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>

#include <math.h>
#include <stdlib.h>

#include <zephyr/logging/log.h>

#include <zephyr/drivers/led_strip.h>
#include <drivers/ext_power.h>

#include <zmk/rgb_underglow.h>

#include <zmk/activity.h>
#include <zmk/usb.h>
#include <zmk/event_manager.h>
#include <zmk/events/activity_state_changed.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/workqueue.h>

#include <dt-bindings/zmk/rgb.h>

#include "rgb_underglow_effects.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if !DT_HAS_CHOSEN(zmk_underglow)

#error "A zmk,underglow chosen node must be declared"

#endif

#define STRIP_CHOSEN DT_CHOSEN(zmk_underglow)
#define STRIP_NUM_PIXELS DT_PROP(STRIP_CHOSEN, chain_length)

#define HUE_MAX 360
#define SAT_MAX 100
#define BRT_MAX 100

BUILD_ASSERT(CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN <= CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX,
             "ERROR: RGB underglow maximum brightness is less than minimum brightness");

enum rgb_underglow_effect {
    UNDERGLOW_EFFECT_SOLID = RGB_EFFECT_SOLID,
    UNDERGLOW_EFFECT_BREATHE = RGB_EFFECT_BREATHE,
    UNDERGLOW_EFFECT_SPECTRUM = RGB_EFFECT_SPECTRUM,
    UNDERGLOW_EFFECT_SWIRL = RGB_EFFECT_SWIRL,
    UNDERGLOW_EFFECT_MAGICAL_GIRL = RGB_EFFECT_MAGICAL_GIRL,
    UNDERGLOW_EFFECT_SAKURA_BREATH = RGB_EFFECT_SAKURA_BREATH,
    UNDERGLOW_EFFECT_TRANS_WAVE = RGB_EFFECT_TRANS_WAVE,
    UNDERGLOW_EFFECT_AURORA = RGB_EFFECT_AURORA,
    UNDERGLOW_EFFECT_SPRINKLES = RGB_EFFECT_SPRINKLES,
    UNDERGLOW_EFFECT_LED_DIAGNOSTIC = RGB_EFFECT_LED_DIAGNOSTIC,
    UNDERGLOW_EFFECT_NUMBER // Used to track number of underglow effects
};

BUILD_ASSERT(UNDERGLOW_EFFECT_NUMBER == RGB_EFFECT_LED_DIAGNOSTIC + 1,
             "RGB effect IDs must remain contiguous");

#if defined(CONFIG_SHIELD_SLICEMK_ERGODOX_RIGHTPERIPHERAL)
#define UNDERGLOW_GLOBAL_PIXEL_OFFSET STRIP_NUM_PIXELS
#else
#define UNDERGLOW_GLOBAL_PIXEL_OFFSET 0
#endif

struct rgb_underglow_state {
    struct zmk_led_hsb color;
    uint8_t animation_speed;
    uint8_t current_effect;
    uint16_t animation_step;
    bool on;
};

static const struct device *led_strip;

static struct led_rgb pixels[STRIP_NUM_PIXELS];

static struct rgb_underglow_state state;
static atomic_t shutdown_in_progress;

K_MUTEX_DEFINE(underglow_transition_mutex);
K_MUTEX_DEFINE(underglow_render_mutex);

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER)
static const struct device *const ext_power = DEVICE_DT_GET(DT_INST(0, zmk_ext_power_generic));
#endif

static struct zmk_led_hsb hsb_scale_min_max(struct zmk_led_hsb hsb) {
    hsb.b = MIN(hsb.b, BRT_MAX);
    hsb.b = CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN +
            (CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX - CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN) * hsb.b / BRT_MAX;
    return hsb;
}

static struct zmk_led_hsb hsb_scale_zero_max(struct zmk_led_hsb hsb) {
    hsb.b = MIN(hsb.b, BRT_MAX);
    hsb.b = hsb.b * CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX / BRT_MAX;
    return hsb;
}

static struct led_rgb hsb_to_rgb(struct zmk_led_hsb hsb) {
    float r = 0, g = 0, b = 0;

    uint8_t i = hsb.h / 60;
    float v = hsb.b / ((float)BRT_MAX);
    float s = hsb.s / ((float)SAT_MAX);
    float f = hsb.h / ((float)HUE_MAX) * 6 - i;
    float p = v * (1 - s);
    float q = v * (1 - f * s);
    float t = v * (1 - (1 - f) * s);

    switch (i % 6) {
    case 0:
        r = v;
        g = t;
        b = p;
        break;
    case 1:
        r = q;
        g = v;
        b = p;
        break;
    case 2:
        r = p;
        g = v;
        b = t;
        break;
    case 3:
        r = p;
        g = q;
        b = v;
        break;
    case 4:
        r = t;
        g = p;
        b = v;
        break;
    case 5:
        r = v;
        g = p;
        b = q;
        break;
    }

    struct led_rgb rgb = {r : r * 255, g : g * 255, b : b * 255};

    return rgb;
}

static void zmk_rgb_underglow_effect_solid(void) {
    for (int i = 0; i < STRIP_NUM_PIXELS; i++) {
        pixels[i] = hsb_to_rgb(hsb_scale_min_max(state.color));
    }
}

static void zmk_rgb_underglow_effect_breathe(void) {
    for (int i = 0; i < STRIP_NUM_PIXELS; i++) {
        struct zmk_led_hsb hsb = state.color;
        hsb.b = abs(state.animation_step - 1200) / 12;

        pixels[i] = hsb_to_rgb(hsb_scale_zero_max(hsb));
    }

    state.animation_step += state.animation_speed * 10;

    if (state.animation_step > 2400) {
        state.animation_step = 0;
    }
}

static void zmk_rgb_underglow_effect_spectrum(void) {
    for (int i = 0; i < STRIP_NUM_PIXELS; i++) {
        struct zmk_led_hsb hsb = state.color;
        hsb.h = state.animation_step;

        pixels[i] = hsb_to_rgb(hsb_scale_min_max(hsb));
    }

    state.animation_step += state.animation_speed;
    state.animation_step = state.animation_step % HUE_MAX;
}

static void zmk_rgb_underglow_effect_swirl(void) {
    for (int i = 0; i < STRIP_NUM_PIXELS; i++) {
        struct zmk_led_hsb hsb = state.color;
        hsb.h = (HUE_MAX / STRIP_NUM_PIXELS * i + state.animation_step) % HUE_MAX;

        pixels[i] = hsb_to_rgb(hsb_scale_min_max(hsb));
    }

    state.animation_step += state.animation_speed * 2;
    state.animation_step = state.animation_step % HUE_MAX;
}

static void zmk_rgb_underglow_effect_magical_girl(void) {
    zmk_rgb_effect_palette_cycle(pixels, STRIP_NUM_PIXELS, &zmk_rgb_palette_magical_girl,
                                 state.animation_step, state.color.b,
                                 CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN,
                                 CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX);
    state.animation_step += state.animation_speed * 96U;
}

static void zmk_rgb_underglow_effect_sakura_breath(void) {
    zmk_rgb_effect_palette_breathe(pixels, STRIP_NUM_PIXELS, &zmk_rgb_palette_sakura,
                                   state.animation_step, state.color.b,
                                   CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN,
                                   CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX);
    state.animation_step += state.animation_speed * 182U;
}

static void zmk_rgb_underglow_effect_trans_wave(void) {
    zmk_rgb_effect_traveling_wave(pixels, STRIP_NUM_PIXELS, &zmk_rgb_palette_trans,
                                  state.animation_step, UINT16_MAX / 8U,
                                  UNDERGLOW_GLOBAL_PIXEL_OFFSET, state.color.b,
                                  CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN,
                                  CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX);
    state.animation_step += state.animation_speed * 128U;
}

static void zmk_rgb_underglow_effect_aurora(void) {
    zmk_rgb_effect_traveling_wave(pixels, STRIP_NUM_PIXELS, &zmk_rgb_palette_aurora,
                                  state.animation_step, UINT16_MAX / 12U,
                                  UNDERGLOW_GLOBAL_PIXEL_OFFSET, state.color.b,
                                  CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN,
                                  CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX);
    state.animation_step += state.animation_speed * 48U;
}

static void zmk_rgb_underglow_effect_sprinkles(void) {
    zmk_rgb_effect_traveling_wave(pixels, STRIP_NUM_PIXELS, &zmk_rgb_palette_sprinkles,
                                  state.animation_step, UINT16_MAX / 3U,
                                  UNDERGLOW_GLOBAL_PIXEL_OFFSET, state.color.b,
                                  CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN,
                                  CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX);
    state.animation_step += state.animation_speed * 80U;
}

static void zmk_rgb_underglow_effect_led_diagnostic(void) {
    zmk_rgb_effect_led_diagnostic(pixels, STRIP_NUM_PIXELS, state.animation_step, state.color.b,
                                  CONFIG_ZMK_RGB_UNDERGLOW_BRT_MIN,
                                  CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX);
    state.animation_step += state.animation_speed * 256U;
}

static int zmk_rgb_underglow_render(void) {
    switch (state.current_effect) {
    case UNDERGLOW_EFFECT_SOLID:
        zmk_rgb_underglow_effect_solid();
        break;
    case UNDERGLOW_EFFECT_BREATHE:
        zmk_rgb_underglow_effect_breathe();
        break;
    case UNDERGLOW_EFFECT_SPECTRUM:
        zmk_rgb_underglow_effect_spectrum();
        break;
    case UNDERGLOW_EFFECT_SWIRL:
        zmk_rgb_underglow_effect_swirl();
        break;
    case UNDERGLOW_EFFECT_MAGICAL_GIRL:
        zmk_rgb_underglow_effect_magical_girl();
        break;
    case UNDERGLOW_EFFECT_SAKURA_BREATH:
        zmk_rgb_underglow_effect_sakura_breath();
        break;
    case UNDERGLOW_EFFECT_TRANS_WAVE:
        zmk_rgb_underglow_effect_trans_wave();
        break;
    case UNDERGLOW_EFFECT_AURORA:
        zmk_rgb_underglow_effect_aurora();
        break;
    case UNDERGLOW_EFFECT_SPRINKLES:
        zmk_rgb_underglow_effect_sprinkles();
        break;
    case UNDERGLOW_EFFECT_LED_DIAGNOSTIC:
        zmk_rgb_underglow_effect_led_diagnostic();
        break;
    }

    int err = led_strip_update_rgb(led_strip, pixels, STRIP_NUM_PIXELS);
    if (err < 0) {
        LOG_ERR("Failed to update the RGB strip (%d)", err);
    }

    return err;
}

static int zmk_rgb_underglow_write_black(void) {
    for (int i = 0; i < STRIP_NUM_PIXELS; i++) {
        pixels[i] = (struct led_rgb){r : 0, g : 0, b : 0};
    }

    int err = led_strip_update_rgb(led_strip, pixels, STRIP_NUM_PIXELS);
    if (err < 0) {
        LOG_ERR("Failed to clear the RGB strip (%d)", err);
        return err;
    }

    /* Keep the final encoded data/reset bits low through the WS2812 latch interval. */
    k_busy_wait(300);
    return 0;
}

static void zmk_rgb_underglow_tick(struct k_work *work) {
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);

    if (state.on && !atomic_get(&shutdown_in_progress)) {
        zmk_rgb_underglow_render();
    }

    k_mutex_unlock(&underglow_render_mutex);
}

K_WORK_DEFINE(underglow_tick_work, zmk_rgb_underglow_tick);

static void zmk_rgb_underglow_tick_handler(struct k_timer *timer) {
    if (!state.on || atomic_get(&shutdown_in_progress)) {
        return;
    }

    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &underglow_tick_work);
}

K_TIMER_DEFINE(underglow_tick, zmk_rgb_underglow_tick_handler, NULL);

#if IS_ENABLED(CONFIG_SETTINGS)
static int rgb_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    const char *next;
    int rc;

    if (settings_name_steq(name, "state", &next) && !next) {
        if (len != sizeof(state)) {
            return -EINVAL;
        }

        rc = read_cb(cb_arg, &state, sizeof(state));
        if (rc >= 0) {
            state.color.h %= HUE_MAX;
            state.color.s = MIN(state.color.s, SAT_MAX);
            state.color.b = MIN(state.color.b, BRT_MAX);
            state.animation_speed = CLAMP(state.animation_speed, 1, 5);
            if (state.current_effect >= UNDERGLOW_EFFECT_NUMBER) {
                state.current_effect = CONFIG_ZMK_RGB_UNDERGLOW_EFF_START;
            }
            state.animation_step = 0;

            if (state.on) {
                state.on = false;
                return zmk_rgb_underglow_on();
            }

            return 0;
        }

        return rc;
    }

    return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(rgb_underglow, "rgb/underglow", NULL, rgb_settings_set, NULL, NULL);

static void zmk_rgb_underglow_save_state_work(struct k_work *_work) {
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    struct rgb_underglow_state saved_state = state;
    k_mutex_unlock(&underglow_render_mutex);

    settings_save_one("rgb/underglow/state", &saved_state, sizeof(saved_state));
}

static struct k_work_delayable underglow_save_work;
#endif

static int zmk_rgb_underglow_init(void) {
    led_strip = DEVICE_DT_GET(STRIP_CHOSEN);

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER)
    if (!device_is_ready(ext_power)) {
        LOG_ERR("External power device \"%s\" is not ready", ext_power->name);
        return -ENODEV;
    }
#endif

    state = (struct rgb_underglow_state){
        color : {
            h : CONFIG_ZMK_RGB_UNDERGLOW_HUE_START,
            s : CONFIG_ZMK_RGB_UNDERGLOW_SAT_START,
            b : CONFIG_ZMK_RGB_UNDERGLOW_BRT_START,
        },
        animation_speed : CONFIG_ZMK_RGB_UNDERGLOW_SPD_START,
        current_effect : CONFIG_ZMK_RGB_UNDERGLOW_EFF_START,
        animation_step : 0,
        on : IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_ON_START)
    };

#if IS_ENABLED(CONFIG_SETTINGS)
    k_work_init_delayable(&underglow_save_work, zmk_rgb_underglow_save_state_work);
#endif

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_USB)
    state.on = zmk_usb_is_powered();
#endif

    if (state.on) {
        state.on = false;
        return zmk_rgb_underglow_on();
    }

    return 0;
}

int zmk_rgb_underglow_save_state(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    int ret = k_work_reschedule(&underglow_save_work, K_MSEC(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE));
    return MIN(ret, 0);
#else
    return 0;
#endif
}

int zmk_rgb_underglow_get_state(bool *on_off) {
    if (!led_strip)
        return -ENODEV;

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    *on_off = state.on;
    k_mutex_unlock(&underglow_render_mutex);
    return 0;
}

int zmk_rgb_underglow_on(void) {
    if (!led_strip)
        return -ENODEV;

    k_mutex_lock(&underglow_transition_mutex, K_FOREVER);

    if (atomic_get(&shutdown_in_progress)) {
        k_mutex_unlock(&underglow_transition_mutex);
        return 0;
    }

    k_timer_stop(&underglow_tick);

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    state.on = false;
    k_mutex_unlock(&underglow_render_mutex);

    struct k_work_sync sync;
    k_work_cancel_sync(&underglow_tick_work, &sync);

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER)
    if (ext_power != NULL) {
        int rc = ext_power_enable(ext_power);
        if (rc != 0) {
            LOG_ERR("Unable to enable EXT_POWER: %d", rc);
            k_mutex_unlock(&underglow_render_mutex);
            k_mutex_unlock(&underglow_transition_mutex);
            return rc;
        }
    }
#endif

    int rc = zmk_rgb_underglow_write_black();
    if (rc < 0) {
#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER)
        if (ext_power != NULL) {
            ext_power_disable(ext_power);
        }
#endif
        k_mutex_unlock(&underglow_render_mutex);
        k_mutex_unlock(&underglow_transition_mutex);
        return rc;
    }

    state.animation_step = 0;
    rc = zmk_rgb_underglow_render();
    if (rc < 0) {
#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER)
        if (ext_power != NULL) {
            ext_power_disable(ext_power);
        }
#endif
        k_mutex_unlock(&underglow_render_mutex);
        k_mutex_unlock(&underglow_transition_mutex);
        return rc;
    }

    state.on = true;
    k_mutex_unlock(&underglow_render_mutex);

    k_timer_start(&underglow_tick, K_MSEC(50), K_MSEC(50));

    k_mutex_unlock(&underglow_transition_mutex);

    return zmk_rgb_underglow_save_state();
}

int zmk_rgb_underglow_off(void) {
    if (!led_strip)
        return -ENODEV;

    k_mutex_lock(&underglow_transition_mutex, K_FOREVER);

    if (atomic_get(&shutdown_in_progress)) {
        k_mutex_unlock(&underglow_transition_mutex);
        return 0;
    }

    k_timer_stop(&underglow_tick);

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    state.on = false;
    k_mutex_unlock(&underglow_render_mutex);

    struct k_work_sync sync;
    k_work_cancel_sync(&underglow_tick_work, &sync);

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    int rc = zmk_rgb_underglow_write_black();

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER)
    if (ext_power != NULL) {
        int power_rc = ext_power_disable(ext_power);
        if (power_rc != 0) {
            LOG_ERR("Unable to disable EXT_POWER: %d", power_rc);
            if (rc == 0) {
                rc = power_rc;
            }
        }
    }
#endif

    k_mutex_unlock(&underglow_render_mutex);
    k_mutex_unlock(&underglow_transition_mutex);

    int save_rc = zmk_rgb_underglow_save_state();
    return rc < 0 ? rc : save_rc;
}

int zmk_rgb_underglow_prepare_for_shutdown(void) {
    if (!led_strip) {
        return -ENODEV;
    }

    k_mutex_lock(&underglow_transition_mutex, K_FOREVER);

    if (atomic_get(&shutdown_in_progress)) {
        k_mutex_unlock(&underglow_transition_mutex);
        return 0;
    }

    atomic_set(&shutdown_in_progress, true);
    k_timer_stop(&underglow_tick);

    struct k_work_sync sync;
    k_work_cancel_sync(&underglow_tick_work, &sync);

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    int rc = zmk_rgb_underglow_write_black();

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER)
    if (ext_power != NULL) {
        int power_rc = ext_power_disable(ext_power);
        if (power_rc != 0) {
            LOG_ERR("Unable to disable EXT_POWER for shutdown: %d", power_rc);
            if (rc == 0) {
                rc = power_rc;
            }
        }
    }
#endif

    k_mutex_unlock(&underglow_render_mutex);
    k_mutex_unlock(&underglow_transition_mutex);

    return rc;
}

int zmk_rgb_underglow_shutdown_cancelled(void) {
    if (!led_strip) {
        return -ENODEV;
    }

    k_mutex_lock(&underglow_transition_mutex, K_FOREVER);
    bool restore = atomic_get(&shutdown_in_progress) && state.on;
    atomic_set(&shutdown_in_progress, false);
    k_mutex_unlock(&underglow_transition_mutex);

    return restore ? zmk_rgb_underglow_on() : 0;
}

int zmk_rgb_underglow_calc_effect(int direction) {
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    int effect =
        (state.current_effect + UNDERGLOW_EFFECT_NUMBER + direction) % UNDERGLOW_EFFECT_NUMBER;
    k_mutex_unlock(&underglow_render_mutex);
    return effect;
}

int zmk_rgb_underglow_select_effect(int effect) {
    if (!led_strip)
        return -ENODEV;

    if (effect < 0 || effect >= UNDERGLOW_EFFECT_NUMBER) {
        return -EINVAL;
    }

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    state.current_effect = effect;
    state.animation_step = 0;
    k_mutex_unlock(&underglow_render_mutex);

    return zmk_rgb_underglow_save_state();
}

int zmk_rgb_underglow_cycle_effect(int direction) {
    return zmk_rgb_underglow_select_effect(zmk_rgb_underglow_calc_effect(direction));
}

int zmk_rgb_underglow_toggle(void) {
    bool on;
    int rc = zmk_rgb_underglow_get_state(&on);
    return rc < 0 ? rc : (on ? zmk_rgb_underglow_off() : zmk_rgb_underglow_on());
}

int zmk_rgb_underglow_set_hsb(struct zmk_led_hsb color) {
    if (color.h > HUE_MAX || color.s > SAT_MAX || color.b > BRT_MAX) {
        return -ENOTSUP;
    }

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    state.color = color;
    k_mutex_unlock(&underglow_render_mutex);

    return 0;
}

struct zmk_led_hsb zmk_rgb_underglow_calc_hue(int direction) {
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    struct zmk_led_hsb color = state.color;
    k_mutex_unlock(&underglow_render_mutex);

    color.h += HUE_MAX + (direction * CONFIG_ZMK_RGB_UNDERGLOW_HUE_STEP);
    color.h %= HUE_MAX;

    return color;
}

struct zmk_led_hsb zmk_rgb_underglow_calc_sat(int direction) {
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    struct zmk_led_hsb color = state.color;
    k_mutex_unlock(&underglow_render_mutex);

    int s = color.s + (direction * CONFIG_ZMK_RGB_UNDERGLOW_SAT_STEP);
    if (s < 0) {
        s = 0;
    } else if (s > SAT_MAX) {
        s = SAT_MAX;
    }
    color.s = s;

    return color;
}

struct zmk_led_hsb zmk_rgb_underglow_calc_brt(int direction) {
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    struct zmk_led_hsb color = state.color;
    k_mutex_unlock(&underglow_render_mutex);

    int b = color.b + (direction * CONFIG_ZMK_RGB_UNDERGLOW_BRT_STEP);
    color.b = CLAMP(b, 0, BRT_MAX);

    return color;
}

int zmk_rgb_underglow_change_hue(int direction) {
    if (!led_strip)
        return -ENODEV;

    struct zmk_led_hsb color = zmk_rgb_underglow_calc_hue(direction);
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    state.color = color;
    k_mutex_unlock(&underglow_render_mutex);

    return zmk_rgb_underglow_save_state();
}

int zmk_rgb_underglow_change_sat(int direction) {
    if (!led_strip)
        return -ENODEV;

    struct zmk_led_hsb color = zmk_rgb_underglow_calc_sat(direction);
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    state.color = color;
    k_mutex_unlock(&underglow_render_mutex);

    return zmk_rgb_underglow_save_state();
}

int zmk_rgb_underglow_change_brt(int direction) {
    if (!led_strip)
        return -ENODEV;

    struct zmk_led_hsb color = zmk_rgb_underglow_calc_brt(direction);
    k_mutex_lock(&underglow_render_mutex, K_FOREVER);
    state.color = color;
    k_mutex_unlock(&underglow_render_mutex);

    return zmk_rgb_underglow_save_state();
}

int zmk_rgb_underglow_change_spd(int direction) {
    if (!led_strip)
        return -ENODEV;

    k_mutex_lock(&underglow_render_mutex, K_FOREVER);

    if (state.animation_speed == 1 && direction < 0) {
        k_mutex_unlock(&underglow_render_mutex);
        return 0;
    }

    state.animation_speed += direction;

    if (state.animation_speed > 5) {
        state.animation_speed = 5;
    }

    k_mutex_unlock(&underglow_render_mutex);

    return zmk_rgb_underglow_save_state();
}

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_IDLE) ||                                          \
    IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_USB)
struct rgb_underglow_sleep_state {
    bool is_awake;
    bool rgb_state_before_sleeping;
};

static int rgb_underglow_auto_state(bool target_wake_state) {
    static struct rgb_underglow_sleep_state sleep_state = {
        is_awake : true,
        rgb_state_before_sleeping : false
    };

    // wake up event while awake, or sleep event while sleeping -> no-op
    if (target_wake_state == sleep_state.is_awake) {
        return 0;
    }
    sleep_state.is_awake = target_wake_state;

    if (sleep_state.is_awake) {
        if (sleep_state.rgb_state_before_sleeping) {
            return zmk_rgb_underglow_on();
        } else {
            return zmk_rgb_underglow_off();
        }
    } else {
        sleep_state.rgb_state_before_sleeping = state.on;
        return zmk_rgb_underglow_off();
    }
}

static int rgb_underglow_event_listener(const zmk_event_t *eh) {

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_IDLE)
    if (as_zmk_activity_state_changed(eh)) {
        return rgb_underglow_auto_state(zmk_activity_get_state() == ZMK_ACTIVITY_ACTIVE);
    }
#endif

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_USB)
    if (as_zmk_usb_conn_state_changed(eh)) {
        return rgb_underglow_auto_state(zmk_usb_is_powered());
    }
#endif

    return -ENOTSUP;
}

ZMK_LISTENER(rgb_underglow, rgb_underglow_event_listener);
#endif // IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_IDLE) ||
       // IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_USB)

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_IDLE)
ZMK_SUBSCRIPTION(rgb_underglow, zmk_activity_state_changed);
#endif

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_USB)
ZMK_SUBSCRIPTION(rgb_underglow, zmk_usb_conn_state_changed);
#endif

SYS_INIT(zmk_rgb_underglow_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
