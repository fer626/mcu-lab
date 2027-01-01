/*
 * ssd1306.h - minimal SSD1306/SH1106 128x64 I2C OLED driver.
 *
 * No external component is required: it talks to the panel through the
 * ESP-IDF I2C master driver and renders a 5x7 ASCII font (6 px cell).
 */
#pragma once

#include <stdint.h>

#include "esp_err.h"

/* Bring up the I2C bus and initialise the panel. Returns ESP_OK on success. */
esp_err_t ssd1306_init(void);

/* Traffic-independent panel probe: fails if the panel is gone (no ACK)
 * or if it ACKs with the display OFF (bit 6 of the status register),
 * which happens when a power rail was cut and reconnected. */
esp_err_t ssd1306_healthcheck(void);

/* Clear the local frame buffer (does not touch the panel until flush). */
void ssd1306_clear(void);

/* Draw NUL-terminated ASCII text. `y` must be a multiple of 8. */
void ssd1306_draw_text(int x, int y, const char *text);

/* GSM-style Wi-Fi signal: 3 vertical bars with heights 3/5/7 px and a
 * shared baseline at y+7. Bars below `filled` (0..3) are drawn hollow. */
void ssd1306_draw_signal_bars(int x, int y, int filled);

/* Progress bar (0..100, or -1 for rollback) shown during OTA transfers.
 * Returns the first I2C error so the caller can mark the panel as down. */
esp_err_t ssd1306_progress(int percent, const char *label);

/* Push the local frame buffer to the panel. Returns the first I2C error
 * so the caller can mark the panel as down and retry init later. */
esp_err_t ssd1306_flush(void);
