/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include "rgb_underglow_effects.h"

#include <zephyr/sys/util.h>

#define RGB_HEX(hex)                                                                              \
    { .r = ((hex) >> 16) & 0xFF, .g = ((hex) >> 8) & 0xFF, .b = (hex)&0xFF }

static const struct led_rgb magical_girl_colors[] = {
    RGB_HEX(0xFF9ED2), RGB_HEX(0xA5D8FF), RGB_HEX(0xD4B5FF), RGB_HEX(0xFFF5FA)};
static const struct led_rgb sakura_colors[] = {
    RGB_HEX(0xFF80AC), RGB_HEX(0xFFB5D1), RGB_HEX(0xFFE1EA), RGB_HEX(0xFFF5F8)};
static const struct led_rgb trans_colors[] = {RGB_HEX(0x5BCEFA), RGB_HEX(0xF5A9B8),
                                              RGB_HEX(0xFFFFFF), RGB_HEX(0xF5A9B8),
                                              RGB_HEX(0x5BCEFA)};
static const struct led_rgb aurora_colors[] = {
    RGB_HEX(0x80E8C8), RGB_HEX(0x72CFFF), RGB_HEX(0xA29BFF), RGB_HEX(0xD6ADFF)};
static const struct led_rgb sprinkles_colors[] = {
    RGB_HEX(0xFFB5D8), RGB_HEX(0xFFFFFF), RGB_HEX(0xA5D8FF)};

#define PALETTE(name)                                                                              \
    { .colors = name##_colors, .length = ARRAY_SIZE(name##_colors) }

const struct zmk_rgb_palette zmk_rgb_palette_magical_girl = PALETTE(magical_girl);
const struct zmk_rgb_palette zmk_rgb_palette_sakura = PALETTE(sakura);
const struct zmk_rgb_palette zmk_rgb_palette_trans = PALETTE(trans);
const struct zmk_rgb_palette zmk_rgb_palette_aurora = PALETTE(aurora);
const struct zmk_rgb_palette zmk_rgb_palette_sprinkles = PALETTE(sprinkles);

static uint8_t interpolate_channel(uint8_t from, uint8_t to, uint16_t fraction) {
    int32_t delta = (int32_t)to - from;
    return from + (delta * fraction) / UINT16_MAX;
}

struct led_rgb zmk_rgb_palette_interpolate(const struct zmk_rgb_palette *palette, uint16_t phase) {
    if (palette == NULL || palette->colors == NULL || palette->length == 0) {
        return (struct led_rgb){0};
    }

    if (palette->length == 1) {
        return palette->colors[0];
    }

    uint32_t position = (uint32_t)phase * palette->length;
    size_t index = position >> 16;
    uint16_t fraction = position & UINT16_MAX;
    const struct led_rgb *from = &palette->colors[index];
    const struct led_rgb *to = &palette->colors[(index + 1) % palette->length];

    return (struct led_rgb){.r = interpolate_channel(from->r, to->r, fraction),
                            .g = interpolate_channel(from->g, to->g, fraction),
                            .b = interpolate_channel(from->b, to->b, fraction)};
}

static struct led_rgb scale_rgb(struct led_rgb color, uint8_t selected_brightness,
                                uint8_t minimum_brightness, uint8_t maximum_brightness,
                                uint8_t envelope) {
    uint32_t minimum = MIN(minimum_brightness, 100);
    uint32_t maximum = MAX(minimum, MIN(maximum_brightness, 100));
    uint32_t level =
        minimum + (maximum - minimum) * MIN(selected_brightness, 100) / 100U;
    level = level * MIN(envelope, 100) / 100U;

    color.r = (uint32_t)color.r * level / 100U;
    color.g = (uint32_t)color.g * level / 100U;
    color.b = (uint32_t)color.b * level / 100U;
    return color;
}

#define BREATHE_ENVELOPE_MAX 0x7FFFU
#define BREATHE_ENVELOPE_REST ((BREATHE_ENVELOPE_MAX * 15U + 50U) / 100U)

static uint16_t smooth_breathe_envelope(uint16_t phase) {
    uint32_t progress = phase < 0x8000U ? phase : UINT16_MAX - phase;
    uint32_t divisor = BREATHE_ENVELOPE_MAX * BREATHE_ENVELOPE_MAX;
    uint64_t numerator =
        (uint64_t)progress * progress * (3U * BREATHE_ENVELOPE_MAX - 2U * progress);
    uint32_t smoothstep = (numerator + divisor / 2U) / divisor;

    return BREATHE_ENVELOPE_REST +
           ((BREATHE_ENVELOPE_MAX - BREATHE_ENVELOPE_REST) * smoothstep +
            BREATHE_ENVELOPE_MAX / 2U) /
               BREATHE_ENVELOPE_MAX;
}

static struct led_rgb scale_rgb_breathe(struct led_rgb color, uint8_t selected_brightness,
                                        uint8_t minimum_brightness, uint8_t maximum_brightness,
                                        uint16_t envelope) {
    if (selected_brightness == 0) {
        return (struct led_rgb){0};
    }

    uint32_t minimum = MIN(minimum_brightness, 100);
    uint32_t maximum = MAX(minimum, MIN(maximum_brightness, 100));
    uint32_t level =
        minimum + (maximum - minimum) * MIN(selected_brightness, 100) / 100U;
    uint32_t divisor = 100U * BREATHE_ENVELOPE_MAX;

    color.r = ((uint32_t)color.r * level * envelope + divisor / 2U) / divisor;
    color.g = ((uint32_t)color.g * level * envelope + divisor / 2U) / divisor;
    color.b = ((uint32_t)color.b * level * envelope + divisor / 2U) / divisor;
    return color;
}

void zmk_rgb_effect_palette_cycle(struct led_rgb *pixels, size_t count,
                                  const struct zmk_rgb_palette *palette, uint16_t phase,
                                  uint8_t selected_brightness, uint8_t minimum_brightness,
                                  uint8_t maximum_brightness) {
    struct led_rgb color = scale_rgb(zmk_rgb_palette_interpolate(palette, phase),
                                     selected_brightness, minimum_brightness, maximum_brightness,
                                     100);

    for (size_t i = 0; i < count; i++) {
        pixels[i] = color;
    }
}

void zmk_rgb_effect_palette_breathe(struct led_rgb *pixels, size_t count,
                                    const struct zmk_rgb_palette *palette, uint16_t phase,
                                    uint8_t selected_brightness, uint8_t minimum_brightness,
                                    uint8_t maximum_brightness) {
    uint16_t envelope = smooth_breathe_envelope(phase);
    struct led_rgb color =
        scale_rgb_breathe(zmk_rgb_palette_interpolate(palette, phase), selected_brightness,
                          minimum_brightness, maximum_brightness, envelope);

    for (size_t i = 0; i < count; i++) {
        pixels[i] = color;
    }
}

void zmk_rgb_effect_traveling_wave(struct led_rgb *pixels, size_t count,
                                   const struct zmk_rgb_palette *palette, uint16_t phase,
                                   uint16_t phase_per_pixel, size_t global_pixel_offset,
                                   uint8_t selected_brightness, uint8_t minimum_brightness,
                                   uint8_t maximum_brightness) {
    for (size_t i = 0; i < count; i++) {
        uint16_t pixel_phase = phase + (uint32_t)(global_pixel_offset + i) * phase_per_pixel;
        pixels[i] = scale_rgb(zmk_rgb_palette_interpolate(palette, pixel_phase),
                              selected_brightness, minimum_brightness, maximum_brightness, 100);
    }
}

void zmk_rgb_effect_led_diagnostic(struct led_rgb *pixels, size_t count, uint16_t phase,
                                   uint8_t selected_brightness, uint8_t minimum_brightness,
                                   uint8_t maximum_brightness) {
    for (size_t i = 0; i < count; i++) {
        pixels[i] = (struct led_rgb){0};
    }

    if (count == 0) {
        return;
    }

    size_t active = ((uint32_t)phase * count) >> 16;
    struct led_rgb diagnostic = {.r = 255, .g = 255, .b = 255};
    pixels[active] = scale_rgb(diagnostic, MIN(selected_brightness, 50), minimum_brightness,
                               maximum_brightness, 100);
}
