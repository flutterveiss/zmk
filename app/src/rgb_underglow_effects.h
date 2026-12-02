/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include <zephyr/drivers/led_strip.h>

struct zmk_rgb_palette {
    const struct led_rgb *colors;
    size_t length;
};

extern const struct zmk_rgb_palette zmk_rgb_palette_magical_girl;
extern const struct zmk_rgb_palette zmk_rgb_palette_sakura;
extern const struct zmk_rgb_palette zmk_rgb_palette_trans;
extern const struct zmk_rgb_palette zmk_rgb_palette_aurora;
extern const struct zmk_rgb_palette zmk_rgb_palette_sprinkles;

struct led_rgb zmk_rgb_palette_interpolate(const struct zmk_rgb_palette *palette, uint16_t phase);

void zmk_rgb_effect_palette_cycle(struct led_rgb *pixels, size_t count,
                                  const struct zmk_rgb_palette *palette, uint16_t phase,
                                  uint8_t selected_brightness, uint8_t minimum_brightness,
                                  uint8_t maximum_brightness);

void zmk_rgb_effect_palette_breathe(struct led_rgb *pixels, size_t count,
                                    const struct zmk_rgb_palette *palette, uint16_t phase,
                                    uint8_t selected_brightness, uint8_t minimum_brightness,
                                    uint8_t maximum_brightness);

void zmk_rgb_effect_traveling_wave(struct led_rgb *pixels, size_t count,
                                   const struct zmk_rgb_palette *palette, uint16_t phase,
                                   uint16_t phase_per_pixel, size_t global_pixel_offset,
                                   uint8_t selected_brightness, uint8_t minimum_brightness,
                                   uint8_t maximum_brightness);

void zmk_rgb_effect_led_diagnostic(struct led_rgb *pixels, size_t count, uint16_t phase,
                                   uint8_t selected_brightness, uint8_t minimum_brightness,
                                   uint8_t maximum_brightness);
