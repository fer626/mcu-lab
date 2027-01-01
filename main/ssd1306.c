/*
 * ssd1306.c - minimal SSD1306/SH1106 128x64 I2C OLED driver.
 *
 * Self-contained on purpose: it uses the ESP-IDF I2C master driver and a
 * 5x7 ASCII font, so the project needs no managed component and the CI build
 * stays offline-friendly.
 */
#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32S3

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "esp_log.h"

#include "board.h"
#include "ssd1306.h"

#define OLED_PAGES             (OLED_HEIGHT / 8)
#define OLED_I2C_TIMEOUT_MS    100
#define FONT_W                 5
#define FONT_H                 7

static const char *TAG = "ssd1306";

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static uint8_t s_buf[OLED_WIDTH * OLED_PAGES];

/* 5x7 font, printable ASCII 0x20..0x7E. Each byte is one column, bit0 = top. */
static const uint8_t s_font5x7[95][FONT_W] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00 }, /*   */
    { 0x00, 0x00, 0x5F, 0x00, 0x00 }, /* ! */
    { 0x00, 0x07, 0x00, 0x07, 0x00 }, /* " */
    { 0x14, 0x7F, 0x14, 0x7F, 0x14 }, /* # */
    { 0x24, 0x2A, 0x7F, 0x2A, 0x12 }, /* $ */
    { 0x23, 0x13, 0x08, 0x64, 0x62 }, /* % */
    { 0x36, 0x49, 0x55, 0x22, 0x50 }, /* & */
    { 0x00, 0x05, 0x03, 0x00, 0x00 }, /* ' */
    { 0x00, 0x1C, 0x22, 0x41, 0x00 }, /* ( */
    { 0x00, 0x41, 0x22, 0x1C, 0x00 }, /* ) */
    { 0x14, 0x08, 0x3E, 0x08, 0x14 }, /* * */
    { 0x08, 0x08, 0x3E, 0x08, 0x08 }, /* + */
    { 0x00, 0x50, 0x30, 0x00, 0x00 }, /* , */
    { 0x08, 0x08, 0x08, 0x08, 0x08 }, /* - */
    { 0x00, 0x60, 0x60, 0x00, 0x00 }, /* . */
    { 0x20, 0x10, 0x08, 0x04, 0x02 }, /* / */
    { 0x3E, 0x51, 0x49, 0x45, 0x3E }, /* 0 */
    { 0x00, 0x42, 0x7F, 0x40, 0x00 }, /* 1 */
    { 0x42, 0x61, 0x51, 0x49, 0x46 }, /* 2 */
    { 0x21, 0x41, 0x45, 0x4B, 0x31 }, /* 3 */
    { 0x18, 0x14, 0x12, 0x7F, 0x10 }, /* 4 */
    { 0x27, 0x45, 0x45, 0x45, 0x39 }, /* 5 */
    { 0x3C, 0x4A, 0x49, 0x49, 0x30 }, /* 6 */
    { 0x01, 0x71, 0x09, 0x05, 0x03 }, /* 7 */
    { 0x36, 0x49, 0x49, 0x49, 0x36 }, /* 8 */
    { 0x06, 0x49, 0x49, 0x29, 0x1E }, /* 9 */
    { 0x00, 0x36, 0x36, 0x00, 0x00 }, /* : */
    { 0x00, 0x56, 0x36, 0x00, 0x00 }, /* ; */
    { 0x00, 0x08, 0x14, 0x22, 0x41 }, /* < */
    { 0x14, 0x14, 0x14, 0x14, 0x14 }, /* = */
    { 0x41, 0x22, 0x14, 0x08, 0x00 }, /* > */
    { 0x02, 0x01, 0x51, 0x09, 0x06 }, /* ? */
    { 0x32, 0x49, 0x79, 0x41, 0x3E }, /* @ */
    { 0x7E, 0x11, 0x11, 0x11, 0x7E }, /* A */
    { 0x7F, 0x49, 0x49, 0x49, 0x36 }, /* B */
    { 0x3E, 0x41, 0x41, 0x41, 0x22 }, /* C */
    { 0x7F, 0x41, 0x41, 0x22, 0x1C }, /* D */
    { 0x7F, 0x49, 0x49, 0x49, 0x41 }, /* E */
    { 0x7F, 0x09, 0x09, 0x09, 0x01 }, /* F */
    { 0x3E, 0x41, 0x49, 0x49, 0x7A }, /* G */
    { 0x7F, 0x08, 0x08, 0x08, 0x7F }, /* H */
    { 0x00, 0x41, 0x7F, 0x41, 0x00 }, /* I */
    { 0x20, 0x40, 0x41, 0x3F, 0x01 }, /* J */
    { 0x7F, 0x08, 0x14, 0x22, 0x41 }, /* K */
    { 0x7F, 0x40, 0x40, 0x40, 0x40 }, /* L */
    { 0x7F, 0x02, 0x0C, 0x02, 0x7F }, /* M */
    { 0x7F, 0x04, 0x08, 0x10, 0x7F }, /* N */
    { 0x3E, 0x41, 0x41, 0x41, 0x3E }, /* O */
    { 0x7F, 0x09, 0x09, 0x09, 0x06 }, /* P */
    { 0x3E, 0x41, 0x51, 0x21, 0x5E }, /* Q */
    { 0x7F, 0x09, 0x19, 0x29, 0x46 }, /* R */
    { 0x46, 0x49, 0x49, 0x49, 0x31 }, /* S */
    { 0x01, 0x01, 0x7F, 0x01, 0x01 }, /* T */
    { 0x3F, 0x40, 0x40, 0x40, 0x3F }, /* U */
    { 0x1F, 0x20, 0x40, 0x20, 0x1F }, /* V */
    { 0x3F, 0x40, 0x38, 0x40, 0x3F }, /* W */
    { 0x63, 0x14, 0x08, 0x14, 0x63 }, /* X */
    { 0x07, 0x08, 0x70, 0x08, 0x07 }, /* Y */
    { 0x61, 0x51, 0x49, 0x45, 0x43 }, /* Z */
    { 0x00, 0x7F, 0x41, 0x41, 0x00 }, /* [ */
    { 0x02, 0x04, 0x08, 0x10, 0x20 }, /* \ */
    { 0x00, 0x41, 0x41, 0x7F, 0x00 }, /* ] */
    { 0x04, 0x02, 0x01, 0x02, 0x04 }, /* ^ */
    { 0x40, 0x40, 0x40, 0x40, 0x40 }, /* _ */
    { 0x00, 0x01, 0x02, 0x04, 0x00 }, /* ` */
    { 0x20, 0x54, 0x54, 0x54, 0x78 }, /* a */
    { 0x7F, 0x48, 0x44, 0x44, 0x38 }, /* b */
    { 0x38, 0x44, 0x44, 0x44, 0x20 }, /* c */
    { 0x38, 0x44, 0x44, 0x48, 0x7F }, /* d */
    { 0x38, 0x54, 0x54, 0x54, 0x18 }, /* e */
    { 0x08, 0x7E, 0x09, 0x01, 0x02 }, /* f */
    { 0x0C, 0x52, 0x52, 0x52, 0x3E }, /* g */
    { 0x7F, 0x08, 0x04, 0x04, 0x78 }, /* h */
    { 0x00, 0x44, 0x7D, 0x40, 0x00 }, /* i */
    { 0x20, 0x40, 0x44, 0x3D, 0x00 }, /* j */
    { 0x7F, 0x10, 0x28, 0x44, 0x00 }, /* k */
    { 0x00, 0x41, 0x7F, 0x40, 0x00 }, /* l */
    { 0x7C, 0x04, 0x18, 0x04, 0x78 }, /* m */
    { 0x7C, 0x08, 0x04, 0x04, 0x78 }, /* n */
    { 0x38, 0x44, 0x44, 0x44, 0x38 }, /* o */
    { 0x7C, 0x14, 0x14, 0x14, 0x08 }, /* p */
    { 0x08, 0x14, 0x14, 0x18, 0x7C }, /* q */
    { 0x7C, 0x08, 0x04, 0x04, 0x08 }, /* r */
    { 0x48, 0x54, 0x54, 0x54, 0x20 }, /* s */
    { 0x04, 0x3F, 0x44, 0x40, 0x20 }, /* t */
    { 0x3C, 0x40, 0x40, 0x20, 0x7C }, /* u */
    { 0x1C, 0x20, 0x40, 0x20, 0x1C }, /* v */
    { 0x3C, 0x40, 0x30, 0x40, 0x3C }, /* w */
    { 0x44, 0x28, 0x10, 0x28, 0x44 }, /* x */
    { 0x0C, 0x50, 0x50, 0x50, 0x3C }, /* y */
    { 0x44, 0x64, 0x54, 0x4C, 0x44 }, /* z */
    { 0x00, 0x08, 0x36, 0x41, 0x00 }, /* { */
    { 0x00, 0x00, 0x7F, 0x00, 0x00 }, /* | */
    { 0x00, 0x41, 0x36, 0x08, 0x00 }, /* } */
    { 0x08, 0x04, 0x08, 0x10, 0x08 }, /* ~ */
};

static esp_err_t send_cmd(uint8_t cmd)
{
    uint8_t buf[2] = { 0x00, cmd };
    return i2c_master_transmit(s_dev, buf, sizeof(buf), OLED_I2C_TIMEOUT_MS);
}

/* Diagnostico: recorre el bus y registra que direcciones responden. Solo se
 * llama cuando el panel esperado no contesta, para no retrasar el arranque
 * normal (cada sonda sin ACK agota su timeout). */
static void i2c_scan(void)
{
    ESP_LOGW(TAG, "escaneando I2C (SDA=GPIO%d, SCL=GPIO%d)...",
             OLED_SDA_GPIO, OLED_SCL_GPIO);
    int found = 0;
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        if (i2c_master_probe(s_bus, addr, 20) == ESP_OK) {
            ESP_LOGW(TAG, "  dispositivo en 0x%02X", addr);
            found++;
        }
    }
    ESP_LOGW(TAG, "escaneo I2C: %d dispositivo(s)", found);
}

esp_err_t ssd1306_init(void)
{
    /* Re-ejecutable: si el bus ya existe (init previo), se desmonta y se
     * reconfiguran los GPIO. Eso despega un SDA colgado por un panel sin
     * GND/VCC y permite revivir la pantalla sin reiniciar el chip. */
    if (s_dev != NULL) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }
    if (s_bus != NULL) {
        i2c_del_master_bus(s_bus);
        s_bus = NULL;
    }

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = OLED_SDA_GPIO,
        .scl_io_num = OLED_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus: %s", esp_err_to_name(err));
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_I2C_ADDR,
        /* 100 kHz en vez de 400 kHz: con solo los pull-ups internos del S3
         * (y cables Dupont largos) el bus a 400 kHz es marginal y el panel
         * responde de forma intermitente. */
        .scl_speed_hz = 100000,
    };

    err = i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_add_device: %s", esp_err_to_name(err));
        return err;
    }

    /* Fail fast (and keep the demo running) if no panel answers. */
    err = i2c_master_probe(s_bus, OLED_I2C_ADDR, OLED_I2C_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no OLED at 0x%02X: %s", OLED_I2C_ADDR, esp_err_to_name(err));
        i2c_scan();
        return err;
    }

    /* Recuperacion completa: apagar, reconfigurar (setup + display on)
     * y pintar un frame en blanco. El latido diario usa reconfigure(). */
    uint8_t off = 0xAE;
    uint8_t buf[2] = { 0x00, 0 };
    buf[1] = off;
    err = i2c_master_transmit(s_dev, buf, sizeof(buf), OLED_I2C_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display off: %s", esp_err_to_name(err));
        return err;
    }
    if (ssd1306_reconfigure() != ESP_OK) {
        ESP_LOGE(TAG, "reconfigure: fallo tras display off");
        return ESP_FAIL;
    }

    ssd1306_clear();
    ssd1306_flush();
    return ESP_OK;
}

esp_err_t ssd1306_reconfigure(void)
{
    if (s_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Setup del panel sin apagar nunca el display y con el comando de
     * encendido al final: activa si estaba apagado y es idempotente si
     * ya estaba encendido. Sin frames en blanco: el caller redibuja. */
    static const uint8_t setup[] = {
        0x20, 0x02,  /* page addressing mode */
        0xB0,        /* page start 0 */
        0xC8,        /* COM scan direction remapped */
        0x00,        /* low column 0 */
        0x10,        /* high column 0 */
        0x40,        /* start line 0 */
        0x81, 0x7F,  /* contrast */
        0xA1,        /* segment remap */
        0xA6,        /* normal display */
        0xA8, 0x3F,  /* multiplex ratio 64 */
        0xA4,        /* output follows RAM */
        0xD3, 0x00,  /* display offset 0 */
        0xD5, 0x80,  /* clock divide */
        0xD9, 0xF1,  /* pre-charge */
        0xDA, 0x12,  /* COM pins */
        0xDB, 0x20,  /* VCOMH */
        0x8D, 0x14,  /* charge pump on */
        0xAF,        /* display on */
    };

    uint8_t buf[sizeof(setup) + 1];
    buf[0] = 0x00;
    memcpy(&buf[1], setup, sizeof(setup));
    esp_err_t err = i2c_master_transmit(s_dev, buf, sizeof(buf),
                                        OLED_I2C_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "reconfigure: %s", esp_err_to_name(err));
        return err;
    }
    return ESP_OK;
}

void ssd1306_clear(void)
{
    memset(s_buf, 0, sizeof(s_buf));
}

void ssd1306_draw_text(int x, int y, const char *text)
{
    int page = y / 8;
    if (page < 0 || page >= OLED_PAGES) {
        return;
    }

    for (const char *p = text; *p != '\0'; p++) {
        if (x + FONT_W + 1 > OLED_WIDTH) {
            break;
        }
        uint8_t c = (uint8_t)*p;
        if (c < 0x20 || c > 0x7E) {
            c = '?';
        }
        const uint8_t *glyph = s_font5x7[c - 0x20];
        for (int col = 0; col < FONT_W; col++) {
            s_buf[page * OLED_WIDTH + x + col] = glyph[col];
        }
        s_buf[page * OLED_WIDTH + x + FONT_W] = 0x00;
        x += FONT_W + 1;
    }
}

esp_err_t ssd1306_progress(int percent, const char *label)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;

    ssd1306_clear();
    ssd1306_draw_text(0, 0, label != NULL ? label : "OTA");

    /* Barra: pagina 3 (y=24..31), borde de 1 px y relleno proporcional. */
    const int top = 24, bottom = 31, left = 0, right = OLED_WIDTH - 1;
    for (int y = top; y <= bottom; y++) {
        int page = y / 8;
        uint8_t mask = (uint8_t)(1u << (y % 8));
        s_buf[page * OLED_WIDTH + left] |= mask;
        s_buf[page * OLED_WIDTH + right] |= mask;
    }
    for (int x = left; x <= right; x++) {
        s_buf[(top / 8) * OLED_WIDTH + x] |= 0x01;
        s_buf[(bottom / 8) * OLED_WIDTH + x] |= 0x80;
    }

    int inner = OLED_WIDTH - 2;
    int filled = (inner * percent) / 100;
    for (int x = 1; x < 1 + filled; x++) {
        for (int y = top + 1; y < bottom; y++) {
            int page = y / 8;
            s_buf[page * OLED_WIDTH + x] |= (uint8_t)(1u << (y % 8));
        }
    }

    char pct[24];
    snprintf(pct, sizeof(pct), "OTA %d%%", percent);
    ssd1306_draw_text(0, 40, pct);
    return ssd1306_flush();
}

bool ssd1306_present(void)
{
    if (s_bus == NULL) {
        return false;
    }
    return i2c_master_probe(s_bus, OLED_I2C_ADDR, 20) == ESP_OK;
}

/* Barritas de señal estilo GSM: 3 columnas de 2 px con alturas 3/5/7 y
 * base común en y+7. Las barras por debajo de `filled` quedan huecas:
 * 3 llenas = excelente, 2 = estable, 1 = mala pero conectada, 0 = nula. */
void ssd1306_draw_signal_bars(int x, int y, int filled)
{
    static const int heights[3] = { 3, 5, 7 };

    if (filled < 0) filled = 0;
    if (filled > 3) filled = 3;

    /* Barritas estilo GSM: 3 px de ancho con hueco de 1 px entre ellas.
     * Llena = rectangulo solido; vacia = mismo rectangulo con el
     * contorno completo (arriba, abajo, costados) e interior hueco,
     * legible para cualquiera, no solo para quien conoce la simbologia. */
    for (int b = 0; b < 3; b++) {
        for (int col = 0; col < 3; col++) {
            for (int yy = 0; yy < 8; yy++) {
                int py = y + yy;
                if (py < 0 || py >= OLED_HEIGHT) {
                    continue;
                }
                int px = x + b * 4 + col;
                if (px < 0 || px >= OLED_WIDTH) {
                    continue;
                }
                bool on;
                if (b < filled) {
                    on = yy >= 8 - heights[b];
                } else {
                    on = (col == 0 || col == 2) ||
                         (yy == 8 - heights[b] || yy == 7);
                }
                if (on) {
                    s_buf[(py / 8) * OLED_WIDTH + px] |= (uint8_t)(1u << (py % 8));
                }
            }
        }
    }
}

esp_err_t ssd1306_flush(void)
{
    static uint8_t chunk[OLED_WIDTH + 1];
    esp_err_t first_err = ESP_OK;

    for (int page = 0; page < OLED_PAGES; page++) {
        esp_err_t err = send_cmd((uint8_t)(0xB0 | page));
        if (err == ESP_OK) err = send_cmd(0x00);
        if (err == ESP_OK) err = send_cmd(0x10);
        if (err == ESP_OK) {
            chunk[0] = 0x40;
            memcpy(&chunk[1], &s_buf[page * OLED_WIDTH], OLED_WIDTH);
            err = i2c_master_transmit(s_dev, chunk, sizeof(chunk),
                                      OLED_I2C_TIMEOUT_MS);
        }
        if (err != ESP_OK && first_err == ESP_OK) {
            first_err = err;
        }
    }
    return first_err;
}

#endif /* CONFIG_IDF_TARGET_ESP32S3 */
