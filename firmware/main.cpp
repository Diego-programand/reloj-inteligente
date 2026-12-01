/**
 * @file main.cpp
 * @brief Firmware Propio Reloj Inteligente ESP32-S3:
 *        Watchface minimalista, RTC PCF85063, Google Calendar, Tap-to-Wake y ahorro de pantalla.
 */

#include "config/pins_config.h"
#include "hal/hal_display.h"
#include "hal/hal_power.h"
#include "hal/hal_imu.h"
#include "hal/hal_rtc.h"
#include "hal/hal_touch.h"
#include "services/calendar_service.h"
#include "services/power_manager.h"
#include "services/time_sync.h"
#include "ui/ui_manager.h"
#include <Arduino.h>
#include <Wire.h>

static uint32_t lastClockTickMs = 0;
static uint32_t lastTelemetryMs = 0;
static bool lastBootButtonState = HIGH;

const char *identifyI2CChip(uint8_t address) {
    switch (address) {
        case I2C_ADDR_ES8311:   return "ES8311   -> Chip de Audio DAC (Altavoz)";
        case I2C_ADDR_AXP2101:  return "AXP2101  -> PMIC Gestor de Energia y Bateria";
        case I2C_ADDR_FT3168:   return "FT3168   -> Controlador de Pantalla Tactil";
        case I2C_ADDR_ES7210:   return "ES7210   -> Chip de Audio ADC (2 Microfonos)";
        case I2C_ADDR_PCF85063: return "PCF85063 -> Reloj de Tiempo Real (RTC)";
        case I2C_ADDR_QMI8658:  return "QMI8658  -> Sensor de Movimiento IMU 6 Ejes";
        default:                return "Dispositivo I2C";
    }
}

void scanI2CBus() {
    Serial.println("\n============================================================");
    Serial.println(" ESCANER DEL BUS I2C (Pines SDA=GPIO 15, SCL=GPIO 14)");
    Serial.println("============================================================");

    int foundCount = 0;
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) {
            foundCount++;
            Serial.printf("  [OK] Direccion 0x%02X : %s\n", addr, identifyI2CChip(addr));
        }
    }

    Serial.println("------------------------------------------------------------");
    Serial.printf(" Total de chips encontrados en el bus I2C: %d\n", foundCount);
    Serial.println("============================================================\n");
}

void updateAndPrintStatus(bool printReport = true) {
    WatchDateTime dt = hal_rtc_get_time();
    WatchPowerStatus st = hal_power_get_status();

    if (hal_display_is_on()) {
        ui_manager_update_time(dt);
        ui_manager_update_power(st);
    }

    if (!printReport) return;
    if (dt.valid) {
        Serial.printf("[RELOJ] %04u-%02u-%02u %02u:%02u:%02u", dt.year, dt.month, dt.day,
                      dt.hour, dt.minute, dt.second);
    } else {
        Serial.print("[RELOJ] Hora pendiente de sincronizar");
    }
    Serial.printf(" | Bateria: %s %u mV (%d%%) | USB: %s | Cargando: %s | Pantalla: %s\n",
                  st.batteryConnected ? "detectada" : "ausente", st.batteryVoltageMv, st.batteryPercent,
                  st.usbConnected ? "SI" : "NO", st.isCharging ? "SI" : "NO", hal_display_is_on() ? "ON" : "OFF");
}

void printSystemReport() {
    Serial.println("\n\n############################################################");
    Serial.println("#  FIRMWARE PROPIO - RELOJ INTELIGENTE ESP32-S3            #");
    Serial.println("############################################################");
    Serial.printf("  * Procesador (CPU) : %s @ %u MHz (%u nucleos)\n",
                  ESP.getChipModel(), ESP.getCpuFreqMHz(), ESP.getChipCores());
    Serial.printf("  * Memoria Flash    : %u MB\n", ESP.getFlashChipSize() / (1024 * 1024));
    Serial.printf("  * Memoria PSRAM    : %u KB total (%u KB libres)\n",
                  ESP.getPsramSize() / 1024, ESP.getFreePsram() / 1024);
    Serial.printf("  * Reloj Hardware   : PCF85063 RTC activo en 0x51\n");
    Serial.printf("  * Despertar Tactil : Tap-to-Wake ACTIVO + Boton PWR\n");
    Serial.printf("  * Google Calendar  : %s\n", calendar_service_status());
    Serial.printf("  * Ajustes          : brillo %u/255, volumen %u%%\n",
                  hal_display_get_brightness(), ui_manager_get_volume());

    float faceUpG;
    if (hal_imu_read_tilt(faceUpG)) Serial.printf("  * Sensor de muneca : %.2f g (eje de pantalla)\n", faceUpG);
    scanI2CBus();
    updateAndPrintStatus();
    Serial.println("\n>>> COMANDOS POR CONSOLA USB (COM5): <<<");
    Serial.println("  * Envia 'i' -> Ver este reporte completo.");
    Serial.println("  * Envia 'c' -> Forzar sincronizacion Wi-Fi con Google Calendar y ver traza de red.");
    Serial.println("  * Envia 'T2026-11-06 13:25:00' -> Ajustar fecha y hora exacta en el chip RTC.\n");
}

void setup() {
    pinMode(WATCH_BTN_BOOT_PIN, INPUT_PULLUP);
    Serial.begin(115200);

    uint32_t waitStart = millis();
    while (!Serial && (millis() - waitStart < 2000)) {
        delay(10);
    }
    delay(200);

    // 1. Iniciar bus I2C compartido
    Wire.begin(WATCH_I2C_SDA_PIN, WATCH_I2C_SCL_PIN, WATCH_I2C_FREQ_HZ);

    // 2. Inicializar gestor de energía AXP2101 (0x34)
    Serial.println("\n[1/5] Inicializando gestor de energia AXP2101 (0x34)...");
    hal_power_init(Wire);
    Serial.println(hal_imu_init(Wire) ? "[MUNECA] Sensor listo" : "[MUNECA] Sensor no disponible");

    // 3. Inicializar chip de Reloj en Tiempo Real PCF85063 (0x51) y Servicio de Agenda
    Serial.println("[2/5] Inicializando chip de reloj RTC PCF85063 (0x51) y Google Calendar...");
    hal_rtc_init(Wire);
    calendar_service_init();

    // 4. Inicializar panel táctil FT3168 (0x38) y pantalla AMOLED QSPI (410x502)
    Serial.println("[3/5] Inicializando panel tactil FT3168 (0x38)...");
    hal_touch_init(Wire);

    Serial.println("[4/5] Inicializando pantalla AMOLED QSPI (410x502 @ 80MHz)...");
    hal_display_init();

    // 5. Inicializar motor gráfico LVGL y gestor de pantalla (Tap-to-Wake + Timeout 20s)
    Serial.println("[5/5] Construyendo Watchface minimalista y gestor de pantalla...");
    ui_manager_init();
    power_manager_init();

    ui_manager_update_time(hal_rtc_get_time());
    ui_manager_update_power(hal_power_get_status());

    if (Serial) printSystemReport();
    lastClockTickMs = millis();
    lastTelemetryMs = millis();
}

void loop() {
    // A. Vigilancia de toque para despertar (Tap-to-Wake) y apagado por inactividad (20s)
    power_manager_update();

    // B. Gestión de sincronización periódica de Google Calendar (cada 30 min en ráfaga Wi-Fi)
    calendar_service_loop();

    // LVGL indica cuándo necesita atender el siguiente toque o fotograma.
    uint32_t nextUiMs = 5;
    if (hal_display_is_on()) {
        const uint32_t requestedDelay = ui_manager_loop();
        nextUiMs = constrain(requestedDelay, 1U, 5U);

        if (millis() - lastClockTickMs >= 1000) {
            lastClockTickMs = millis();
            ui_manager_update_time(hal_rtc_get_time());
        }
    }

    // D. Detectar botón físico BOOT (GPIO 0)
    bool currentBootState = digitalRead(WATCH_BTN_BOOT_PIN);
    if (currentBootState != lastBootButtonState) {
        delay(20);
        currentBootState = digitalRead(WATCH_BTN_BOOT_PIN);
        if (currentBootState != lastBootButtonState) {
            lastBootButtonState = currentBootState;
            if (currentBootState == LOW) {
                power_manager_notify_user_activity();
                Serial.println(">>> [BOTON] Presionado BOOT (GPIO 0) <<<");
                ui_manager_notify_button("BOOT presionado");
            }
        }
    }

    // E. Detectar botón físico PWR (Encender / Apagar la pantalla con 1 toque)
    PwrButtonEvent pwrEvent = hal_power_poll_button();
    if (pwrEvent == PWR_BTN_SHORT_PRESS) {
        power_manager_toggle_screen_manual();
    }

    // F. Procesar comandos recibidos por el cable USB (COM5)
    if (Serial.available() > 0) {
        String line = Serial.readStringUntil('\n');
        line.trim();
        if (line.equalsIgnoreCase("i")) {
            printSystemReport();
        } else if (line.equalsIgnoreCase("c")) {
            Serial.println("\n>>> [COMANDO 'c'] Forzando sincronizacion manual con Google Calendar... <<<");
            calendar_service_sync_now();
            ui_manager_update_time(hal_rtc_get_time());
        } else if (line.startsWith("T") || line.startsWith("t")) {
            line.setCharAt(0, 'T');
            if (time_sync_from_serial_string(line)) {
                ui_manager_update_time(hal_rtc_get_time());
            }
        }
    }

    // Sin monitor USB, solo actualizar la batería mientras se pueda ver en pantalla.
    const bool monitorOpen = Serial;
    const uint32_t statusInterval = monitorOpen ? 3000 : 15000;
    if ((monitorOpen || hal_display_is_on()) && millis() - lastTelemetryMs >= statusInterval) {
        lastTelemetryMs = millis();
        updateAndPrintStatus(monitorOpen);
    }
    delay(hal_display_is_on() ? nextUiMs : 20);
}
