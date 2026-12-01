#include <Preferences.h>
/**
 * @file ui_manager.cpp
 * @brief Implementación de LVGL con Watchface Principal (Pantalla 1) y Ajustes Simplificados (Pantalla 2).
 */

#include "ui_manager.h"
#include <lvgl.h>
#include <esp_heap_caps.h>
#include <Wire.h>
#include "config/pins_config.h"
#include "hal/hal_display.h"
#include "hal/hal_touch.h"
#include "hal/hal_rtc.h"
#include "services/power_manager.h"
#include "ui/screens/scr_watchface.h"

// Buffer de PANTALLA COMPLETA (502 líneas completas en Octal PSRAM)
// Elimina de raíz cualquier quiebre horizontal al deslizar entre pantallas.
#define LVGL_BUFFER_LINES       WATCH_LCD_HEIGHT
#define LVGL_BUFFER_PIXELS      (WATCH_LCD_WIDTH * LVGL_BUFFER_LINES)

static lv_disp_draw_buf_t drawBuf;
static lv_color_t *buf1 = nullptr;
static lv_color_t *buf2 = nullptr;

// Elementos del Panel de Ajustes (Pantalla 2): Brillo, Volumen y Batería
static lv_obj_t *sliderBright   = nullptr;
static lv_obj_t *lblBrightPct   = nullptr;
static lv_obj_t *sliderVolume   = nullptr;
static lv_obj_t *lblVolumePct   = nullptr;
static lv_obj_t *lblBattPct     = nullptr;

static uint8_t currentVolumePct = 70;
static WatchPowerStatus cachedPower = {true, true, false, 4110, 100, 5000, 4330};

/**
 * @brief Actualiza el registro de volumen digital (0x32) del chip de audio ES8311 (0x18) si está activo.
 */
static void applyHardwareVolume(uint8_t volumePct) {
    if (volumePct > 100) volumePct = 100;
    currentVolumePct = volumePct;

    // Escala de 0..100% a registro DAC ES8311 (0x00 = silencio, 0xBF = 0dB máximo limpio)
    uint8_t regVal = (uint8_t)((volumePct * 0xBF) / 100);
    Wire.beginTransmission(I2C_ADDR_ES8311);
    Wire.write(0x32);
    Wire.write(regVal);
    Wire.endTransmission();
}

static Preferences settings;
static bool settingsAvailable = false;
static uint8_t savedBrightness;
static uint8_t savedVolume;

static void saveSliderOnRelease(lv_event_t *event) {
    if (!settingsAvailable) return;
    const bool brightness = lv_event_get_target(event) == sliderBright;
    uint8_t &saved = brightness ? savedBrightness : savedVolume;
    uint8_t value = brightness ? hal_display_get_brightness() : currentVolumePct;
    if (value == saved) return;
    if (settings.putUChar(brightness ? "brightness" : "volume", value) == 1) {
        saved = value;
        Serial.printf("[AJUSTES] Guardado %s=%u\n", brightness ? "brillo" : "volumen", value);
    } else {
        Serial.println("[AJUSTES] Fallo al guardar en memoria");
    }
}

static void lvgl_flush_cb(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
    // El controlador se queda con este búfer hasta la siguiente entrega.
    // Con dos búferes, LVGL ya puede dibujar en el alterno mientras tanto.
    hal_display_submit_colors(
        (uint16_t)area->x1,
        (uint16_t)area->y1,
        (uint16_t)area->x2,
        (uint16_t)area->y2,
        (const uint16_t *)color_p
    );
    lv_disp_flush_ready(disp);
}

/**
 * @brief Redondeador obligatorio para pantallas AMOLED CO5300 / SH8601 (bloques pares).
 */
static void lvgl_rounder_cb(lv_disp_drv_t *disp_drv, lv_area_t *area) {
    area->x1 = area->x1 & ~0x01;
    area->y1 = area->y1 & ~0x01;
    area->x2 = area->x2 | 0x01;
    area->y2 = area->y2 | 0x01;
}

static void lvgl_touch_read_cb(lv_indev_drv_t *indev_drv, lv_indev_data_t *data) {
    if (!hal_display_is_on()) {
        data->state = LV_INDEV_STATE_REL;
        return;
    }

    TouchPoint tp = hal_touch_read();
    if (tp.touched) {
        power_manager_notify_user_activity();
        data->state   = LV_INDEV_STATE_PR;
        data->point.x = tp.x;
        data->point.y = tp.y;
    } else {
        data->state = LV_INDEV_STATE_REL;
    }
}

static void slider_brightness_event_cb(lv_event_t *e) {
    lv_obj_t *slider = lv_event_get_target(e);
    int32_t val = lv_slider_get_value(slider);
    if (val < 15) val = 15;
    hal_display_set_brightness((uint8_t)val);

    if (lblBrightPct) {
        int pct = (val * 100) / 255;
        lv_label_set_text_fmt(lblBrightPct, "%d%%", pct);
    }
    scr_watchface_update_power(cachedPower, (uint8_t)val);
}

static void slider_volume_event_cb(lv_event_t *e) {
    lv_obj_t *slider = lv_event_get_target(e);
    int32_t val = lv_slider_get_value(slider);
    if (val < 0) val = 0;
    if (val > 100) val = 100;

    applyHardwareVolume((uint8_t)val);

    if (lblVolumePct) {
        lv_label_set_text_fmt(lblVolumePct, "%d%%", (int)val);
    }
}

static lv_obj_t *settingsLabel(lv_obj_t *parent, const char *text, const lv_font_t *font,
                               uint32_t color, lv_align_t align, int x, int y) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_align(label, align, x, y);
    return label;
}

static lv_obj_t *settingsSlider(lv_obj_t *page, const char *name, int y, int minValue,
                                int maxValue, int value, lv_obj_t *&percent, lv_event_cb_t onChange) {
    settingsLabel(page, name, &lv_font_montserrat_32, 0xF4F4F5, LV_ALIGN_TOP_LEFT, 48, y);
    percent = settingsLabel(page, "", &lv_font_montserrat_32, 0xF4F4F5, LV_ALIGN_TOP_RIGHT, -48, y);
    lv_label_set_text_fmt(percent, "%d%%", value * 100 / maxValue);

    lv_obj_t *slider = lv_slider_create(page);
    lv_obj_set_size(slider, 300, 18);
    lv_obj_align(slider, LV_ALIGN_TOP_MID, 0, y + 61);
    lv_obj_set_ext_click_area(slider, 18);
    lv_obj_set_style_anim_time(slider, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x27272A), LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0xA1A1AA), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0xF4F4F5), LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 8, LV_PART_KNOB);
    lv_slider_set_range(slider, minValue, maxValue);
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, onChange, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(slider, saveSliderOnRelease, LV_EVENT_RELEASED, nullptr);
    return slider;
}

static void shortenPageSnap(lv_event_t *event) {
    if (lv_event_get_target(event) != lv_event_get_current_target(event)) return;
    lv_anim_t *anim = lv_event_get_scroll_anim(event);
    if (anim && anim->time > 220) lv_anim_set_time(anim, 220);
}

static void returnToWatchface(lv_event_t *event) {
    lv_obj_t *pages = static_cast<lv_obj_t *>(lv_event_get_user_data(event));
    lv_obj_set_tile_id(pages, 0, 0, LV_ANIM_ON);
}

static void build_ui() {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);

    lv_obj_t *tv = lv_tileview_create(scr);
    lv_obj_set_size(tv, WATCH_LCD_WIDTH, WATCH_LCD_HEIGHT);
    lv_obj_set_style_pad_all(tv, 0, 0);
    lv_obj_set_style_bg_color(tv, lv_color_hex(0x000000), 0);
    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(tv, shortenPageSnap, LV_EVENT_SCROLL_BEGIN, nullptr);

    lv_obj_t *tileWatchface = lv_tileview_add_tile(tv, 0, 0, LV_DIR_RIGHT);
    lv_obj_t *page = lv_tileview_add_tile(tv, 1, 0, LV_DIR_LEFT);
    scr_watchface_build(tileWatchface);

    lv_obj_set_style_pad_all(page, 0, 0);
    lv_obj_set_style_bg_color(page, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    settingsLabel(page, "Ajustes", &lv_font_montserrat_48, 0xF4F4F5, LV_ALIGN_TOP_LEFT, 48, 45);
    lblBattPct = settingsLabel(page, "", &lv_font_montserrat_24, 0xA1A1AA, LV_ALIGN_TOP_RIGHT, -48, 62);

    sliderBright = settingsSlider(page, "Brillo", 145, 15, 255, hal_display_get_brightness(),
                                  lblBrightPct, slider_brightness_event_cb);
    sliderVolume = settingsSlider(page, "Volumen", 263, 0, 100, currentVolumePct,
                                  lblVolumePct, slider_volume_event_cb);

    lv_obj_t *back = lv_btn_create(page);
    lv_obj_remove_style_all(back);
    lv_obj_set_style_pad_all(back, 0, 0);
    lv_obj_set_size(back, 270, 64);
    lv_obj_align(back, LV_ALIGN_TOP_MID, 0, 391);
    lv_obj_set_style_radius(back, 32, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x27272A), 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x52525B), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
    settingsLabel(back, LV_SYMBOL_LEFT "  Volver a la hora", &lv_font_montserrat_24,
                  0xF4F4F5, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_event_cb(back, returnToWatchface, LV_EVENT_CLICKED, tv);
}

bool ui_manager_init() {
    lv_init();

    buf1 = (lv_color_t *)heap_caps_malloc(LVGL_BUFFER_PIXELS * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    buf2 = (lv_color_t *)heap_caps_malloc(LVGL_BUFFER_PIXELS * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);

    if (!buf1 || !buf2) {
        return false;
    }

    lv_disp_draw_buf_init(&drawBuf, buf1, buf2, LVGL_BUFFER_PIXELS);

    static lv_disp_drv_t dispDrv;
    lv_disp_drv_init(&dispDrv);
    dispDrv.hor_res    = WATCH_LCD_WIDTH;
    dispDrv.ver_res    = WATCH_LCD_HEIGHT;
    dispDrv.flush_cb   = lvgl_flush_cb;
    dispDrv.rounder_cb = lvgl_rounder_cb;
    dispDrv.draw_buf   = &drawBuf;
    lv_disp_drv_register(&dispDrv);

    static lv_indev_drv_t indevDrv;
    lv_indev_drv_init(&indevDrv);
    indevDrv.type    = LV_INDEV_TYPE_POINTER;
    indevDrv.read_cb = lvgl_touch_read_cb;
    lv_indev_drv_register(&indevDrv);

    settingsAvailable = settings.begin("reloj-ui", false);
    savedBrightness = hal_display_get_brightness();
    savedVolume = currentVolumePct;
    if (settingsAvailable) {
        uint8_t brightness = settings.getUChar("brightness", savedBrightness);
        uint8_t volume = settings.getUChar("volume", savedVolume);
        if (brightness >= 15) savedBrightness = brightness;
        if (volume <= 100) savedVolume = volume;
    }
    hal_display_set_brightness(savedBrightness);
    applyHardwareVolume(savedVolume);
    build_ui();
    return true;
}

uint32_t ui_manager_loop() {
    return lv_timer_handler();
}

void ui_manager_update_time(const WatchDateTime &dt) {
    scr_watchface_update_time(dt);
}

void ui_manager_update_power(const WatchPowerStatus &status) {
    cachedPower = status;
    scr_watchface_update_power(status, hal_display_get_brightness());

    if (lblBattPct) {
        const char *batteryLevels[] = {LV_SYMBOL_BATTERY_EMPTY, LV_SYMBOL_BATTERY_1,
                                       LV_SYMBOL_BATTERY_2, LV_SYMBOL_BATTERY_3, LV_SYMBOL_BATTERY_FULL};
        char text[32];
        if (status.batteryConnected && status.batteryPercent >= 0 && status.batteryPercent <= 100) {
            const char *icon = batteryLevels[(status.batteryPercent + 12) / 25];
            snprintf(text, sizeof(text), "%s%s %d%%", status.isCharging ? LV_SYMBOL_CHARGE : "",
                     icon, status.batteryPercent);
        } else {
            snprintf(text, sizeof(text), LV_SYMBOL_BATTERY_EMPTY " --");
        }
        if (strcmp(text, lv_label_get_text(lblBattPct)) != 0) lv_label_set_text(lblBattPct, text);
    }
}

void ui_manager_notify_button(const char *buttonText) {
    (void)buttonText;
}

void ui_manager_sync_brightness(uint8_t brightness) {
    if (sliderBright && brightness >= 15) {
        lv_slider_set_value(sliderBright, brightness, LV_ANIM_ON);
    }
    if (lblBrightPct) {
        int pct = (brightness * 100) / 255;
        lv_label_set_text_fmt(lblBrightPct, "%d%%", pct);
    }
    scr_watchface_update_power(cachedPower, brightness);
}

uint8_t ui_manager_get_volume() {
    return currentVolumePct;
}
