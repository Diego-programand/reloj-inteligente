#include "calendar_service.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <sys/time.h>
#include <new>
#include <tuple>
#include "config/google_roots.h"
#include <string.h>

// ============================================================================
// 1. INCLUSIÓN DEFENSIVA DE CREDENCIALES (wifi_secrets.h vs wifi_secrets.example.h)
// ============================================================================
#if __has_include("config/wifi_secrets.h")
    #include "config/wifi_secrets.h"
    #define CALENDAR_SECRETS_FILE_EXISTS 1
#else
    #include "config/wifi_secrets.example.h"
    #define CALENDAR_SECRETS_FILE_EXISTS 0
#endif

static bool evaluateRealSecretsConfig() {
#if CALENDAR_SECRETS_FILE_EXISTS == 0
    return false;
#else
    if (!WIFI_SSID || strlen(WIFI_SSID) == 0) {
        return false;
    }
    if (strcmp(WIFI_SSID, "TU_RED_WIFI_2.4GHZ") == 0) {
        return false;
    }
    if (!GCAL_WEBHOOK_URL || strlen(GCAL_WEBHOOK_URL) == 0) {
        return false;
    }
    if (strstr(GCAL_WEBHOOK_URL, "TU_DEPLOYMENT_ID") != nullptr) {
        return false;
    }
    return String(GCAL_WEBHOOK_URL).startsWith("https://script.google.com/macros/s/");
#endif
}

// Constante evaluada al inicio que indica si existen secretos reales configurados
static const bool CALENDAR_HAS_REAL_SECRETS = evaluateRealSecretsConfig();

// ============================================================================
// 2. ASIGNADOR DE MEMORIA EN OCTAL PSRAM PARA ARDUINOJSON V7
// ============================================================================
/**
 * @brief Asignador personalizado que redirige todas las reservas de memoria de ArduinoJson
 *        hacia los 8 MB de Octal PSRAM (`MALLOC_CAP_SPIRAM`), con respaldo seguro en SRAM.
 */
class SpiRamJsonAllocator : public ArduinoJson::Allocator {
public:
    void *allocate(size_t size) override {
        void *ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ptr) {
            ptr = malloc(size);
        }
        return ptr;
    }

    void deallocate(void *pointer) override {
        heap_caps_free(pointer);
    }

    void *reallocate(void *ptr, size_t new_size) override {
        void *newPtr = heap_caps_realloc(ptr, new_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!newPtr) {
            newPtr = realloc(ptr, new_size);
        }
        return newPtr;
    }
};

static SpiRamJsonAllocator psramJsonAllocator;

// ============================================================================
// 3. ESTADO INTERNO Y CACHÉ DE EVENTOS
// ============================================================================
static CalendarEvent cachedEvents[CALENDAR_MAX_EVENTS];
static size_t cachedEventCount       = 0;
struct CalendarReply {
    CalendarEvent events[CALENDAR_MAX_EVENTS];
    size_t count;
    uint32_t serverTime;
    bool ok;
};

static QueueHandle_t replies = nullptr;
static bool syncing = false;
static bool firstRequest = true;
static const char *statusText = "Agenda sin configurar";
static uint32_t syncVersion = 0;
static uint32_t lastSyncAttemptMs = 0;

// ============================================================================
// 4. UTILIDADES DE TEXTO Y CONVERSIÓN DE FECHA/HORA (RTC PCF85063 <-> UNIX UTC)
// ============================================================================

static bool isLeapYear(uint16_t year) {
    return ((year % 4U == 0U) && (year % 100U != 0U)) || (year % 400U == 0U);
}

static uint8_t daysInMonth(uint16_t year, uint8_t month) {
    static const uint8_t DAYS_TABLE[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 30;
    }
    if (month == 2 && isLeapYear(year)) {
        return 29;
    }
    return DAYS_TABLE[month - 1];
}

/**
 * @brief Limpia cadenas UTF-8 convirtiendo tildes/eñes y elipsis a ASCII puro compatible
 *        con las fuentes internas Montserrat de LVGL, evitando caracteres rotos en pantalla.
 */
static void sanitizeUtf8ToAscii(const char *src, char *dst, size_t dstSize) {
    if (!dst || dstSize == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }

    size_t outIdx = 0;
    size_t inIdx  = 0;

    while (src[inIdx] != '\0' && outIdx < (dstSize - 1)) {
        uint8_t c = (uint8_t)src[inIdx];

        // Secuencia UTF-8 de 2 bytes para caracteres latinos comunes (0xC3 ...)
        if (c == 0xC3 && src[inIdx + 1] != '\0') {
            uint8_t next = (uint8_t)src[inIdx + 1];
            char mapped = '\0';
            switch (next) {
                case 0xA1: case 0xA0: case 0xA4: mapped = 'a'; break; // á à ä
                case 0xA9: case 0xA8: case 0xAB: mapped = 'e'; break; // é è ë
                case 0xAD: case 0xAC: case 0xAF: mapped = 'i'; break; // í ì ï
                case 0xB3: case 0xB2: case 0xB6: mapped = 'o'; break; // ó ò ö
                case 0xBA: case 0xB9: case 0xBC: mapped = 'u'; break; // ú ù ü
                case 0xB1:                       mapped = 'n'; break; // ñ
                case 0x81: case 0x80: case 0x84: mapped = 'A'; break; // Á À Ä
                case 0x89: case 0x88: case 0x8B: mapped = 'E'; break; // É È Ë
                case 0x8D: case 0x8C: case 0x8F: mapped = 'I'; break; // Í Ì Ï
                case 0x93: case 0x92: case 0x96: mapped = 'O'; break; // Ó Ò Ö
                case 0x9A: case 0x99: case 0x9C: mapped = 'U'; break; // Ú Ù Ü
                case 0x91:                       mapped = 'N'; break; // Ñ
                default:                         mapped = '?'; break;
            }
            dst[outIdx++] = mapped;
            inIdx += 2;
            continue;
        }

        // Secuencia UTF-8 de 3 bytes para signos tipográficos comunes (0xE2 0x80 ...)
        if (c == 0xE2 && (uint8_t)src[inIdx + 1] == 0x80 && src[inIdx + 2] != '\0') {
            uint8_t third = (uint8_t)src[inIdx + 2];
            if (third == 0xA6) { // Elipsis '…' -> "..."
                for (int k = 0; k < 3 && outIdx < (dstSize - 1); k++) {
                    dst[outIdx++] = '.';
                }
            } else if (third == 0x93 || third == 0x94) { // Guiones largos – —
                dst[outIdx++] = '-';
            }
            inIdx += 3;
            continue;
        }

        // Ignorar otros bytes UTF-8 fuera de rango ASCII imprimible
        if (c >= 0x20 && c <= 0x7E) {
            dst[outIdx++] = (char)c;
        } else if (c == '\t' || c == '\n' || c == '\r') {
            dst[outIdx++] = ' ';
        }
        inIdx++;
    }

    dst[outIdx] = '\0';
}

uint32_t calendar_service_datetime_to_unix(const WatchDateTime &localDt) {
    if (!localDt.valid) return 0;
    uint16_t year  = (localDt.year >= 2024 && localDt.year <= 2099) ? localDt.year : 2026;
    uint8_t month  = (localDt.month >= 1 && localDt.month <= 12) ? localDt.month : 11;
    uint8_t day    = (localDt.day >= 1 && localDt.day <= 31) ? localDt.day : 8;
    uint8_t hour   = (localDt.hour <= 23) ? localDt.hour : 0;
    uint8_t minute = (localDt.minute <= 59) ? localDt.minute : 0;
    uint8_t second = (localDt.second <= 59) ? localDt.second : 0;

    uint32_t totalDays = 0;
    for (uint16_t y = 1970; y < year; y++) {
        totalDays += isLeapYear(y) ? 366UL : 365UL;
    }
    for (uint8_t m = 1; m < month; m++) {
        totalDays += daysInMonth(year, m);
    }
    totalDays += (uint32_t)(day - 1U);

    int64_t localSeconds = (int64_t)totalDays * 86400LL +
                           (int64_t)hour * 3600LL +
                           (int64_t)minute * 60LL +
                           (int64_t)second;

    // Convertir de hora local (UTC-5) a Unix Epoch UTC: UTC = Local - (-5h) = Local + 5h
    int64_t utcSeconds = localSeconds - (int64_t)CALENDAR_TZ_OFFSET_SEC;
    return (utcSeconds > 0) ? (uint32_t)utcSeconds : 0U;
}

WatchDateTime calendar_service_unix_to_datetime(uint32_t unixUtc) {
    WatchDateTime dt = {2026, 1, 1, 0, 0, 0, 0, false};
    if (unixUtc == 0) {
        return dt;
    }

    // Convertir de Unix Epoch UTC a hora local (UTC-5): Local = UTC + (-5h)
    int64_t localSec64 = (int64_t)unixUtc + (int64_t)CALENDAR_TZ_OFFSET_SEC;
    if (localSec64 < 0) {
        localSec64 = 0;
    }
    uint32_t localSec = (uint32_t)localSec64;

    dt.second = (uint8_t)(localSec % 60UL);
    dt.minute = (uint8_t)((localSec / 60UL) % 60UL);
    dt.hour   = (uint8_t)((localSec / 3600UL) % 24UL);

    uint32_t days = localSec / 86400UL;
    uint16_t year = 1970;
    while (true) {
        uint16_t daysInYear = isLeapYear(year) ? 366U : 365U;
        if (days < daysInYear) {
            break;
        }
        days -= daysInYear;
        year++;
    }

    uint8_t month = 1;
    while (month <= 12) {
        uint8_t dim = daysInMonth(year, month);
        if (days < dim) {
            break;
        }
        days -= dim;
        month++;
    }

    dt.year    = year;
    dt.month   = month;
    dt.day     = (uint8_t)(days + 1U);
    dt.weekday = hal_rtc_calc_weekday(dt.year, dt.month, dt.day);
    dt.valid   = true;
    return dt;
}

uint32_t calendar_service_now_unix() {
    WatchDateTime nowDt = hal_rtc_get_time();
    return calendar_service_datetime_to_unix(nowDt);
}

void calendar_service_unix_to_local_hm(uint32_t unixUtc, uint8_t &outHour24, uint8_t &outMinute) {
    WatchDateTime dt = calendar_service_unix_to_datetime(unixUtc);
    outHour24 = dt.hour;
    outMinute = dt.minute;
}

void calendar_service_format_time_12h(uint32_t unixUtc, char *outBuf, size_t outBufSize) {
    if (!outBuf || outBufSize == 0) {
        return;
    }
    uint8_t h24 = 0;
    uint8_t min = 0;
    calendar_service_unix_to_local_hm(unixUtc, h24, min);

    const char *ampm = (h24 >= 12) ? "PM" : "AM";
    uint8_t h12 = h24 % 12;
    if (h12 == 0) {
        h12 = 12;
    }
    snprintf(outBuf, outBufSize, "%02u:%02u %s", h12, min, ampm);
}

// HTTPClient elimina el formato de transferencia por partes antes de escribir aquí.
class CalendarBody : public Stream {
public:
    char bytes[4096];
    size_t used = 0;
    size_t write(const uint8_t *data, size_t size) override {
        if (size > sizeof(bytes) - used) return 0;
        memcpy(bytes + used, data, size);
        used += size;
        return size;
    }
    size_t write(uint8_t byte) override { return write(&byte, 1); }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
};

// Este SDK comprueba la firma y el nombre del servidor, pero se compiló sin
// MBEDTLS_HAVE_TIME_DATE. Validamos la vigencia antes de que HTTP envíe la URL.
static auto certificateDate(const mbedtls_x509_time &date)
    -> std::tuple<int, int, int, int, int, int> {
    return std::make_tuple(date.year, date.mon, date.day, date.hour, date.min, date.sec);
}

class CalendarClient : public WiFiClientSecure {
public:
    int connect(const char *host, uint16_t port, int32_t timeout) override {
        if (!WiFiClientSecure::connect(host, port, timeout)) return 0;
        time_t now = time(nullptr);
        struct tm utc = {};
        const mbedtls_x509_crt *peer = getPeerCertificate();
        if (peer && gmtime_r(&now, &utc)) {
            const auto today = std::make_tuple(utc.tm_year + 1900, utc.tm_mon + 1,
                utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec);
            for (; peer; peer = peer->next) {
                if (today < certificateDate(peer->valid_from) || today > certificateDate(peer->valid_to)) break;
            }
            if (!peer) return 1;
        }
        stop();
        return 0;
    }
};

static bool downloadAgenda(CalendarReply &reply, CalendarBody &body) {
    CalendarClient client;
    client.setCACert(GOOGLE_ROOTS);
    client.setHandshakeTimeout(5);
    String url = GCAL_WEBHOOK_URL;
    for (unsigned hop = 0; hop < 3; ++hop) {
        HTTPClient http;
        http.setConnectTimeout(5000);
        http.setTimeout(5000);
        if (!http.begin(client, url)) return false;
        int code = http.GET();
        if (code == HTTP_CODE_FOUND || code == HTTP_CODE_SEE_OTHER || code == HTTP_CODE_MOVED_PERMANENTLY) {
            url = http.getLocation();
            http.end();
            client.stop();
            if (!url.startsWith("https://script.googleusercontent.com/")) return false;
            continue;
        }
        if (code != HTTP_CODE_OK || http.getSize() > (int)sizeof(body.bytes)) return false;
        if (http.writeToStream(&body) <= 0) return false;
        JsonDocument doc(&psramJsonAllocator);
        if (deserializeJson(doc, body.bytes, body.used) ||
            strcmp(doc["status"] | "", "ok") != 0 || !doc["events"].is<JsonArray>()) return false;
        reply.serverTime = doc["server_time"] | 0UL;
        for (JsonObject ev : doc["events"].as<JsonArray>()) {
            if (reply.count == CALENDAR_MAX_EVENTS) break;
            uint32_t start = ev["start"] | 0UL;
            uint32_t end = ev["end"] | 0UL;
            if (!start || end <= start) continue;
            CalendarEvent &slot = reply.events[reply.count++];
            sanitizeUtf8ToAscii(ev["id"] | "", slot.id, sizeof(slot.id));
            sanitizeUtf8ToAscii(ev["title"] | "Evento", slot.title, sizeof(slot.title));
            sanitizeUtf8ToAscii(ev["loc"] | "", slot.location, sizeof(slot.location));
            slot.startUnix = start;
            slot.endUnix = end;
            slot.allDay = ev["all_day"] | false;
            slot.valid = true;
        }
        return true;
    }
    return false;
}

static void downloadTask(void *) {
    CalendarReply reply = {};
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    const uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < CALENDAR_WIFI_TIMEOUT_MS) delay(50);
    if (WiFi.status() == WL_CONNECTED) {
        if (time(nullptr) < 1700000000) {
            configTime(0, 0, "time.google.com", "pool.ntp.org");
            struct tm localTime;
            getLocalTime(&localTime, 5000);
        }
        if (time(nullptr) >= 1700000000) {
            CalendarBody *body = new (std::nothrow) CalendarBody;
            if (body) {
                reply.ok = downloadAgenda(reply, *body);
                delete body;
            }
        }
    }
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
    xQueueSend(replies, &reply, 0);
    vTaskDelete(nullptr);
}

void calendar_service_init() {
    WiFi.mode(WIFI_OFF);
    if (CALENDAR_HAS_REAL_SECRETS) {
        replies = xQueueCreate(1, sizeof(CalendarReply));
        statusText = replies ? "Agenda pendiente" : "Agenda sin actualizar";
    }
    lastSyncAttemptMs = millis();
}

void calendar_service_sync_now() {
    if (!replies || syncing) return;
    lastSyncAttemptMs = millis();
    firstRequest = false;
    uint32_t rtc = calendar_service_now_unix();
    if (rtc) {
        timeval now = {static_cast<time_t>(rtc), 0};
        settimeofday(&now, nullptr);
    }
    syncing = xTaskCreate(downloadTask, "calendar", 10240, nullptr, 1, nullptr) == pdPASS;
    statusText = syncing ? "Actualizando agenda" : "Agenda sin actualizar";
    ++syncVersion;
    Serial.println(statusText);
}

void calendar_service_loop() {
    if (!replies) return;
    CalendarReply reply;
    if (syncing && xQueueReceive(replies, &reply, 0) == pdTRUE) {
        syncing = false;
        statusText = "Agenda sin actualizar";
        if (reply.ok) {
            memcpy(cachedEvents, reply.events, sizeof(cachedEvents));
            cachedEventCount = reply.count;
            statusText = cachedEventCount ? "Agenda actualizada" : "Sin eventos proximos";
            if (reply.serverTime > 1700000000UL) {
                int64_t delta = (int64_t)reply.serverTime - calendar_service_now_unix();
                if (delta > 2 || delta < -2) hal_rtc_set_time(calendar_service_unix_to_datetime(reply.serverTime));
            }
        }
        ++syncVersion;
        Serial.println(reply.ok ? "[CALENDAR] Agenda recibida" : "[CALENDAR] Fallo de red o de respuesta");
    }
    if (millis() - lastSyncAttemptMs >= (firstRequest ? 3000UL : CALENDAR_SYNC_INTERVAL_MS))
        calendar_service_sync_now();
}

const char *calendar_service_status() { return statusText; }

bool calendar_service_get_next_event(CalendarEvent &outEvent,
                                     int32_t &outMinutesUntilStart,
                                     bool &outIsOngoing) {
    if (!cachedEventCount) {
        outEvent = {};
        outMinutesUntilStart = -1;
        outIsOngoing = false;
        return false;
    }

    uint32_t nowUnix = calendar_service_now_unix();

    if (!nowUnix) {
        outEvent = {};
        outMinutesUntilStart = -1;
        outIsOngoing = false;
        return false;
    }
    // Buscar el primer evento válido que esté en curso o próximo a iniciar
    const CalendarEvent *bestCandidate = nullptr;
    for (size_t i = 0; i < cachedEventCount; i++) {
        const CalendarEvent &ev = cachedEvents[i];
        if (!ev.valid) {
            continue;
        }
        // Si el evento ya terminó (nowUnix >= endUnix), pasar al siguiente
        if (nowUnix >= ev.endUnix) {
            continue;
        }
        if (!bestCandidate || ev.startUnix < bestCandidate->startUnix) {
            bestCandidate = &ev;
        }
    }

    if (!bestCandidate) {
        memset(&outEvent, 0, sizeof(outEvent));
        outMinutesUntilStart = -1;
        outIsOngoing         = false;
        return false;
    }

    outEvent = *bestCandidate;
    if (nowUnix >= bestCandidate->startUnix && nowUnix < bestCandidate->endUnix) {
        outIsOngoing         = true;
        outMinutesUntilStart = 0;
    } else {
        outIsOngoing = false;
        uint32_t diffSec = bestCandidate->startUnix - nowUnix;
        // División con techo (ceiling) para que 19m 15s restantes se muestre como 20 min
        outMinutesUntilStart = (int32_t)((diffSec + 59UL) / 60UL);
    }

    return true;
}

uint32_t calendar_service_get_sync_version() {
    return syncVersion;
}

size_t calendar_service_get_events(const CalendarEvent **outArray) {
    if (outArray) {
        *outArray = cachedEvents;
    }
    return cachedEventCount;
}
