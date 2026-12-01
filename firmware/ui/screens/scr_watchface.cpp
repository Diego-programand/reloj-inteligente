/**
 * @file scr_watchface.cpp
 * @brief Watchface minimalista, formal y exclusiva (410x502 AMOLED) con integración
 *        interactiva de Google Calendar y modal emergente ejecutivo.
 *
 * Filosofía de diseño (AGENTS.md):
 *   - Fondo negro puro (#000000) para fundirse con el bisel físico de la pantalla AMOLED.
 *   - Formato exclusivo de 12 horas con indicador AM/PM.
 *   - Paleta monocromática de alta relojería: blanco alabastro (#F4F4F5), plata cepillada (#A1A1AA),
 *     titanio (#71717A) y grafito oscuro (#18181B / #27272A).
 *   - Línea interactiva de agenda bajo la fecha con modal emergente táctil.
 *   - Eficiencia energética máxima (Política de Consumo Cero): la pantalla solo se redibuja
 *     cuando cambia el minuto del RTC o la versión de sincronización del calendario.
 */

#include "scr_watchface.h"
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include "services/calendar_service.h"
#include "services/power_manager.h"
#include "ui/fonts/font_watch_time_108.h"

// Fondo en el formato nativo de la pantalla, leído desde la memoria del programa.
extern const uint8_t moonPixels[] asm("_binary_firmware_ui_assets_luna_rgb565_start");
static const lv_img_dsc_t moonBackground = {
    {LV_IMG_CF_TRUE_COLOR, 0, 0, 410, 502},
    410 * 502 * sizeof(lv_color_t),
    moonPixels
};

// Elementos principales de la Watchface
static lv_obj_t *lblTimeMain        = nullptr;
static lv_obj_t *lblAmPm            = nullptr;
static lv_obj_t *lblDateStr         = nullptr;
static lv_obj_t *calendarSummary    = nullptr;
static lv_obj_t *lblCalendarStart   = nullptr;
static lv_obj_t *lblCalendarTitle   = nullptr;

// Elementos del Modal Emergente de Google Calendar
static lv_obj_t *modalBackdrop      = nullptr;
static lv_obj_t *lblEventDate       = nullptr;
static lv_obj_t *details            = nullptr;
static lv_obj_t *emptyAgenda        = nullptr;
struct AgendaRow {
    lv_obj_t *group;
    lv_obj_t *date;
    lv_obj_t *range;
    lv_obj_t *title;
    lv_obj_t *location;
};
static AgendaRow rows[CALENDAR_MAX_EVENTS];
static lv_obj_t *btnCloseModal      = nullptr;

// Caché de estado para redibujar únicamente cuando cambia el minuto, el día o la agenda
static int16_t  renderedHour           = -1;
static int16_t  renderedMinute         = -1;
static int32_t  renderedDate            = -1;
static uint32_t renderedCalSyncVersion = 0xFFFFFFFFUL;

static const char *DIAS_SEMANA[] = {
    "DOMINGO", "LUNES", "MARTES", "MIERCOLES", "JUEVES", "VIERNES", "SABADO"
};

static const char *MESES_CORTOS[] = {
    "---", "ENE", "FEB", "MAR", "ABR", "MAY", "JUN",
    "JUL", "AGO", "SEP", "OCT", "NOV", "DIC"
};

/**
 * @brief Formatea el tiempo restante en formato descriptivo para el modal emergente
 *        (ej. "En curso ahora", "En 20 min", "En 1 h 30 min").
 */
static void formatRelativeTimeLong(int32_t minsUntil, bool isOngoing, char *outBuf, size_t outSize) {
    if (!outBuf || outSize == 0) {
        return;
    }
    if (isOngoing || minsUntil <= 0) {
        snprintf(outBuf, outSize, "En curso ahora");
    } else if (minsUntil < 60) {
        snprintf(outBuf, outSize, "En %ld min", (long)minsUntil);
    } else {
        long hours = (long)(minsUntil / 60);
        long mins  = (long)(minsUntil % 60);
        if (mins > 0) {
            snprintf(outBuf, outSize, "En %ld h %ld min", hours, mins);
        } else {
            snprintf(outBuf, outSize, "En %ld h", hours);
        }
    }
}

static void formatRange(const CalendarEvent &event, char *out, size_t size) {
    if (event.allDay) {
        snprintf(out, size, "Todo el dia");
        return;
    }
    char start[16], end[16];
    calendar_service_format_time_12h(event.startUnix, start, sizeof(start));
    calendar_service_format_time_12h(event.endUnix, end, sizeof(end));
    snprintf(out, size, "%s - %s", start, end);
}

static void updateCalendarWidgets() {
    const CalendarEvent *cache = nullptr;
    const size_t cached = calendar_service_get_events(&cache);
    const uint32_t now = calendar_service_now_unix();
    const CalendarEvent *events[CALENDAR_MAX_EVENTS];
    size_t count = 0;
    for (size_t i = 0; i < cached; ++i) {
        if (now && cache[i].valid && cache[i].endUnix > now) events[count++] = &cache[i];
    }
    std::sort(events, events + count, [](const CalendarEvent *a, const CalendarEvent *b) {
        return a->startUnix == b->startUnix ? a < b : a->startUnix < b->startUnix;
    });

    const char *status = calendar_service_status();
    if (!count && strcmp(status, "Agenda actualizada") == 0) status = "Sin eventos proximos";
    char range[36] = "";
    if (count) {
        // Mostrar la próxima cita que empieza; si todas empezaron, la más reciente en curso.
        size_t index = 0;
        while (index + 1 < count && events[index]->startUnix < now) ++index;
        const CalendarEvent &event = *events[index];
        const auto date = calendar_service_unix_to_datetime(event.startUnix);
        lv_label_set_text_fmt(lblEventDate, "%02u/%02u", date.day, date.month);
        formatRange(event, range, sizeof(range));
        lv_label_set_text(lblCalendarTitle, event.title[0] ? event.title : "Evento");
    } else {
        lv_label_set_text(lblEventDate, "");
        lv_label_set_text(lblCalendarTitle, status);
    }
    lv_label_set_text(lblCalendarStart, range);

    if (lv_obj_has_flag(modalBackdrop, LV_OBJ_FLAG_HIDDEN)) return;
    if (count) lv_obj_add_flag(emptyAgenda, LV_OBJ_FLAG_HIDDEN);
    else {
        lv_label_set_text(emptyAgenda, status);
        lv_obj_clear_flag(emptyAgenda, LV_OBJ_FLAG_HIDDEN);
    }
    for (size_t i = 0; i < CALENDAR_MAX_EVENTS; ++i) {
        AgendaRow &row = rows[i];
        if (i >= count) {
            lv_obj_add_flag(row.group, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const CalendarEvent &event = *events[i];
        const auto start = calendar_service_unix_to_datetime(event.startUnix);
        // El fin de un evento de día completo es exclusivo en Calendar.
        const auto end = calendar_service_unix_to_datetime(event.endUnix - (event.allDay ? 1 : 0));
        char relative[32];
        const bool ongoing = now >= event.startUnix;
        formatRelativeTimeLong(ongoing ? 0 : (event.startUnix - now + 59) / 60,
                               ongoing, relative, sizeof(relative));
        if (start.day == end.day && start.month == end.month && start.year == end.year) {
            lv_label_set_text_fmt(row.date, "%u/%u  |  %s", start.day, start.month, relative);
        } else {
            lv_label_set_text_fmt(row.date, "%u/%u - %u/%u  |  %s",
                                  start.day, start.month, end.day, end.month, relative);
        }
        formatRange(event, range, sizeof(range));
        lv_label_set_text(row.range, range);
        lv_label_set_text(row.title, event.title[0] ? event.title : "Evento");
        lv_label_set_text(row.location, event.location);
        if (event.location[0]) lv_obj_clear_flag(row.location, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(row.location, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(row.group, LV_OBJ_FLAG_HIDDEN);
    }
}

static void calendar_summary_click_cb(lv_event_t *) {
    if (renderedDate <= 0) return;
    power_manager_notify_user_activity();
    lv_obj_clear_flag(modalBackdrop, LV_OBJ_FLAG_HIDDEN);
    updateCalendarWidgets();
    lv_obj_update_layout(details);
    lv_obj_scroll_to_y(details, 0, LV_ANIM_OFF);
    lv_obj_move_foreground(modalBackdrop);
}

/**
 * @brief Callback para cerrar el modal emergente (al tocar "CERRAR" o el fondo exterior).
 */
static void modal_close_event_cb(lv_event_t *e) {
    lv_obj_t *target = lv_event_get_target(e);
    if (target != modalBackdrop && target != btnCloseModal) {
        return;
    }

    power_manager_notify_user_activity();
    if (modalBackdrop) {
        lv_obj_add_flag(modalBackdrop, LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *agendaLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int width) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, width);
    lv_label_set_text(label, "");
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

void scr_watchface_build(lv_obj_t *parentTile) {
    lv_obj_set_style_pad_all(parentTile, 0, 0);
    lv_obj_set_style_bg_color(parentTile, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_img_src(parentTile, &moonBackground, 0);
    lv_obj_set_style_bg_opa(parentTile, LV_OPA_COVER, 0);

    lv_obj_add_event_cb(parentTile, calendar_summary_click_cb, LV_EVENT_CLICKED, nullptr);

    lblDateStr = agendaLabel(parentTile, &lv_font_montserrat_28, 0xF4F4F5, 380);
    lv_obj_set_style_text_align(lblDateStr, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lblDateStr, LV_ALIGN_TOP_MID, 0, 55);

    // La fila se centra de nuevo cuando la hora pasa de uno a dos dígitos.
    lv_obj_t *clockRow = lv_obj_create(parentTile);
    lv_obj_remove_style_all(clockRow);
    lv_obj_set_style_pad_all(clockRow, 0, 0);
    lv_obj_set_size(clockRow, 390, font_watch_time_108.line_height);
    const lv_coord_t clockBaselineY = 231;
    lv_obj_align(clockRow, LV_ALIGN_TOP_MID, 0,
                 clockBaselineY - font_watch_time_108.line_height + font_watch_time_108.base_line);
    lv_obj_clear_flag(clockRow, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(clockRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clockRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(clockRow, 9, 0);
    lblTimeMain = agendaLabel(clockRow, &font_watch_time_108, 0xF4F4F5, LV_SIZE_CONTENT);
    lblAmPm = agendaLabel(clockRow, &lv_font_montserrat_32, 0xF4F4F5, LV_SIZE_CONTENT);
    lv_obj_set_style_translate_y(lblAmPm, lv_font_montserrat_32.base_line - font_watch_time_108.base_line, 0);

    lv_obj_t *divider = lv_obj_create(parentTile);
    lv_obj_remove_style_all(divider);
    lv_obj_set_style_pad_all(divider, 0, 0);
    lv_obj_set_size(divider, 358, 2);
    lv_obj_set_style_bg_color(divider, lv_color_hex(0xA1A1AA), 0);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
    lv_obj_clear_flag(divider, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(divider, LV_ALIGN_TOP_MID, 0, 281);

    calendarSummary = lv_obj_create(parentTile);
    lv_obj_remove_style_all(calendarSummary);
    lv_obj_set_style_pad_all(calendarSummary, 0, 0);
    lv_obj_set_size(calendarSummary, 410, 219);
    lv_obj_align(calendarSummary, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(calendarSummary, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(calendarSummary, calendar_summary_click_cb, LV_EVENT_CLICKED, nullptr);

    lblEventDate = agendaLabel(calendarSummary, &lv_font_montserrat_28, 0xA1A1AA, 372);
    lv_obj_set_style_text_align(lblEventDate, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lblEventDate, LV_ALIGN_TOP_MID, 0, 15);
    lblCalendarStart = agendaLabel(calendarSummary, &lv_font_montserrat_32, 0xF4F4F5, 372);
    lv_obj_set_style_text_align(lblCalendarStart, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lblCalendarStart, LV_ALIGN_TOP_MID, 0, 64);
    lblCalendarTitle = agendaLabel(calendarSummary, &lv_font_montserrat_28, 0xF4F4F5, 356);
    lv_obj_set_height(lblCalendarTitle, 2 * lv_font_montserrat_28.line_height + 4);
    lv_label_set_long_mode(lblCalendarTitle, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lblCalendarTitle, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lblCalendarTitle, LV_ALIGN_TOP_MID, 0, 118);

    modalBackdrop = lv_obj_create(parentTile);
    lv_obj_remove_style_all(modalBackdrop);
    lv_obj_set_style_pad_all(modalBackdrop, 0, 0);
    lv_obj_set_size(modalBackdrop, 410, 502);
    lv_obj_center(modalBackdrop);
    lv_obj_set_style_bg_color(modalBackdrop, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(modalBackdrop, LV_OPA_COVER, 0);
    lv_obj_clear_flag(modalBackdrop, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(modalBackdrop, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(modalBackdrop, modal_close_event_cb, LV_EVENT_CLICKED, nullptr);

    details = lv_obj_create(modalBackdrop);
    lv_obj_remove_style_all(details);
    lv_obj_set_style_pad_all(details, 0, 0);
    // La lista se desplaza dentro de estos márgenes, lejos de las esquinas físicas.
    lv_obj_set_size(details, 330, 324);
    lv_obj_align(details, LV_ALIGN_TOP_MID, 0, 72);
    lv_obj_set_scroll_dir(details, LV_DIR_VER);
    lv_obj_set_flex_flow(details, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(details, 10, 0);
    emptyAgenda = agendaLabel(details, &lv_font_montserrat_24, 0xA1A1AA, lv_pct(100));
    for (size_t i = 0; i < CALENDAR_MAX_EVENTS; ++i) {
        AgendaRow &row = rows[i];
        row.group = lv_obj_create(details);
        lv_obj_remove_style_all(row.group);
        lv_obj_set_style_pad_all(row.group, 0, 0);
        lv_obj_set_size(row.group, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_clear_flag(row.group, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_flex_flow(row.group, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(row.group, 6, 0);
        if (i > 0) {
            lv_obj_set_style_border_side(row.group, LV_BORDER_SIDE_TOP, 0);
            lv_obj_set_style_border_width(row.group, 1, 0);
            lv_obj_set_style_border_color(row.group, lv_color_hex(0x71717A), 0);
            lv_obj_set_style_pad_top(row.group, 14, 0);
        }
        row.date = agendaLabel(row.group, &lv_font_montserrat_24, 0xA1A1AA, lv_pct(100));
        row.range = agendaLabel(row.group, &lv_font_montserrat_32, 0xF4F4F5, lv_pct(100));
        row.title = agendaLabel(row.group, &lv_font_montserrat_28, 0xF4F4F5, lv_pct(100));
        row.location = agendaLabel(row.group, &lv_font_montserrat_24, 0xA1A1AA, lv_pct(100));
        lv_obj_add_flag(row.group, LV_OBJ_FLAG_HIDDEN);
    }

    btnCloseModal = lv_btn_create(modalBackdrop);
    lv_obj_set_size(btnCloseModal, 240, 68);
    lv_obj_align(btnCloseModal, LV_ALIGN_BOTTOM_MID, 0, -26);
    lv_obj_set_style_pad_all(btnCloseModal, 0, 0);
    lv_obj_set_style_bg_color(btnCloseModal, lv_color_hex(0x27272A), 0);
    lv_obj_set_style_radius(btnCloseModal, 24, 0);
    lv_obj_set_style_shadow_width(btnCloseModal, 0, 0);
    lv_obj_add_event_cb(btnCloseModal, modal_close_event_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *close = agendaLabel(btnCloseModal, &lv_font_montserrat_28, 0xF4F4F5, LV_SIZE_CONTENT);
    lv_label_set_text(close, "Cerrar");
    lv_obj_center(close);

    renderedHour           = -1;
    renderedMinute         = -1;
    renderedDate            = -1;
    renderedCalSyncVersion = 0xFFFFFFFFUL;
}

void scr_watchface_refresh_calendar() {
    renderedCalSyncVersion = calendar_service_get_sync_version();
    updateCalendarWidgets();
}

void scr_watchface_update_time(const WatchDateTime &dt) {
    if (!dt.valid) {
        if (renderedDate != 0) {
            renderedDate = 0;
            lv_label_set_text(lblTimeMain, "");
            lv_label_set_text(lblAmPm, "");
            lv_label_set_text(lblDateStr, "Hora pendiente de sincronizar");
            lv_obj_add_flag(calendarSummary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(modalBackdrop, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    if (renderedDate == 0) lv_obj_clear_flag(calendarSummary, LV_OBJ_FLAG_HIDDEN);
    uint32_t currentCalSyncVer = calendar_service_get_sync_version();

    // Política de Consumo Cero: si no cambió el minuto, el día ni la versión de agenda,
    // retornamos de inmediato sin tocar ningún objeto de LVGL.
    const int32_t date = dt.year * 10000 + dt.month * 100 + dt.day;
    if (date == renderedDate &&
        dt.hour == renderedHour &&
        dt.minute == renderedMinute &&
        currentCalSyncVer == renderedCalSyncVersion) {
        return;
    }

    if (date != renderedDate) {
        renderedDate = date;
        uint8_t wday = (dt.weekday <= 6) ? dt.weekday : 0;
        uint8_t mon  = (dt.month >= 1 && dt.month <= 12) ? dt.month : 1;

        if (lblDateStr) {
            lv_label_set_text_fmt(lblDateStr, "%s - %02u DE %s", DIAS_SEMANA[wday], dt.day, MESES_CORTOS[mon]);
            if (Serial) Serial.printf("[ESFERA] %s\n", lv_label_get_text(lblDateStr));
        }
    }

    renderedHour           = dt.hour;
    renderedMinute         = dt.minute;
    renderedCalSyncVersion = currentCalSyncVer;

    if (lblTimeMain && lblAmPm) {
        bool isPm = (dt.hour >= 12);
        uint8_t h12 = dt.hour % 12;
        if (h12 == 0) h12 = 12;
        lv_label_set_text_fmt(lblTimeMain, "%u:%02u", h12, dt.minute);
        lv_label_set_text(lblAmPm, isPm ? "PM" : "AM");
    }

    // Actualizar la línea de resumen de Google Calendar (y el modal si está visible)
    updateCalendarWidgets();
}

void scr_watchface_update_power(const WatchPowerStatus &power, uint8_t brightness) {
    (void)power;
    (void)brightness;
}
