#pragma once

#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>
#include "hal/hal_rtc.h"

// Cantidad máxima de eventos almacenados en caché (alineado con calendar_bridge.gs)
#define CALENDAR_MAX_EVENTS         5

// Intervalo de sincronización automática en segundo plano: 30 minutos en milisegundos
#define CALENDAR_SYNC_INTERVAL_MS   (30UL * 60UL * 1000UL)

// Timeout máximo para conectar al Wi-Fi: 5 segundos (protección de batería y fluidez UI)
#define CALENDAR_WIFI_TIMEOUT_MS    5000UL

// Zona horaria local almacenada en el chip RTC PCF85063: UTC-5 (Colombia / Perú / EST)
#define CALENDAR_TZ_OFFSET_SEC      (-5L * 3600L)

/**
 * @brief Estructura compacta de un evento de calendario en memoria.
 *        Diseñada con tamaños fijos (`char[]`) para cero fragmentación de memoria.
 */
struct CalendarEvent {
    char id[16];            // Identificador corto único del evento (ej. "mock_ev_01" o ID de Google)
    char title[48];         // Título limpio del evento (máx. 47 caracteres + '\0')
    char location[32];      // Ubicación o sala (máx. 31 caracteres + '\0')
    uint32_t startUnix;     // Inicio del evento en segundos Unix Epoch (UTC)
    uint32_t endUnix;       // Fin del evento en segundos Unix Epoch (UTC)
    bool allDay;            // true si es un evento de día completo
    bool valid;             // true si esta ranura contiene un evento activo/válido
};

// El hilo principal aplica las respuestas a la interfaz y al reloj físico.
void calendar_service_init();
void calendar_service_loop();
void calendar_service_sync_now();
const char *calendar_service_status();

/**
 * @brief Obtiene el evento más próximo a ocurrir (o el que está ocurriendo en este instante)
 *        comparando la agenda en memoria contra la hora actual del chip RTC PCF85063.
 *
 * @param outEvent Referencia donde se copiará el evento encontrado.
 * @param outMinutesUntilStart Minutos restantes para que inicie (0 si ya está en curso).
 * @param outIsOngoing true si el evento está ocurriendo ahora mismo (`now >= start && now < end`).
 * @return true si hay un evento próximo o en curso disponible; false si la agenda está libre.
 */
bool calendar_service_get_next_event(CalendarEvent &outEvent,
                                     int32_t &outMinutesUntilStart,
                                     bool &outIsOngoing);

/**
 * @brief Devuelve un contador de versión que se incrementa cada vez que la lista de eventos
 *        cambia (por sincronización HTTPS o regeneración de Mock Data).
 *        Útil para que la pantalla LVGL (`scr_watchface`) sepa si debe redibujar sin gastar CPU.
 */
uint32_t calendar_service_get_sync_version();

/**
 * @brief Entrega acceso de solo lectura al arreglo interno de eventos y devuelve cuántos hay.
 * @param outArray Puntero donde se escribirá la dirección del arreglo de eventos.
 * @return Cantidad de eventos válidos actualmente almacenados (0 a CALENDAR_MAX_EVENTS).
 */
size_t calendar_service_get_events(const CalendarEvent **outArray);

/**
 * @brief Lee la hora local actual (`UTC-5`) desde el chip físico RTC `PCF85063` y la convierte
 *        a segundos Unix Epoch UTC.
 */
uint32_t calendar_service_now_unix();

/**
 * @brief Convierte una estructura `WatchDateTime` (en hora local `UTC-5`) a segundos Unix Epoch UTC.
 */
uint32_t calendar_service_datetime_to_unix(const WatchDateTime &localDt);

/**
 * @brief Convierte segundos Unix Epoch UTC a una estructura `WatchDateTime` en hora local (`UTC-5`).
 */
WatchDateTime calendar_service_unix_to_datetime(uint32_t unixUtc);

/**
 * @brief Extrae directamente la hora (0..23) y minuto (0..59) en zona local (`UTC-5`)
 *        a partir de un timestamp Unix Epoch UTC.
 */
void calendar_service_unix_to_local_hm(uint32_t unixUtc, uint8_t &outHour24, uint8_t &outMinute);

/**
 * @brief Formatea un timestamp Unix Epoch UTC como cadena de 12 horas en zona local (`UTC-5`),
 *        por ejemplo `"10:30 AM"` o `"04:15 PM"`.
 */
void calendar_service_format_time_12h(uint32_t unixUtc, char *outBuf, size_t outBufSize);
