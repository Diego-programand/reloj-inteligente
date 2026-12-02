# 06. Roadmap y Fases de Desarrollo

Para avanzar con velocidad y **cero errores acumulados**, construiremos el reloj en **6 fases incrementales**. Ninguna fase se da por terminada hasta superar su criterio de validación y quedar registrada en [`logs/BITACORA_TECNICA.md`](file:///G:/ITM/reloj-inteligente/logs/BITACORA_TECNICA.md).

---

## Fase 0: Preparación, Documentación y Respaldo de Fábrica

- [x] Identificar el hardware exacto conectado en `COM5` (`ESP32-S3-Touch-AMOLED-2.06`, 32MB Flash, 8MB Octal PSRAM).
- [x] Extraer el log de arranque original y la tabla de particiones de fábrica.
- [x] Instalar `esptool` v5.6.0 en el entorno de Windows.
- [x] Crear toda la estructura documental y scripts de automatización en `G:\ITM\reloj-inteligente`.
- [x] **Respaldo de fábrica completado:** Ejecutado `.\scripts\backup_flash_32mb.ps1` (`backups\factory_backup_32MB.bin`, `33,554,432` bytes, SHA256: `3883DB5C407AD1ABD9B60942B42ABF30636206DDA3402ACA5D38960B40214D30`).

---

## Fase 1: Entorno Base, Diagnóstico I2C y Gestión de Energía (`AXP2101`) — [COMPLETADA]

- **Objetivo:** Compilar y subir nuestro primer programa propio que tome el control seguro de la placa sin depender de nada de fábrica.
- **Tareas:**
  1. [x] Configurar el entorno de compilación (`platformio.ini`) con soporte para `ESP32-S3` (`qio_opi`: 32MB QIO Flash + 8MB OPI PSRAM + USB CDC activo).
  2. [x] Crear un escáner y verificador del bus I2C (`SDA=15`, `SCL=14`) que confirme la presencia de los 6 chips internos (`0x18`, `0x34`, `0x38`, `0x40`, `0x51`, `0x6B`).
  3. [x] Inicializar el chip **AXP2101** (`hal_power`), encender los rieles de alimentación de periféricos (`ALDO1..4`, `BLDO1..2`, `DLDO1..2`) y mostrar por el monitor serie (`COM5`) el voltaje real de la batería, el porcentaje de carga y los eventos al presionar los botones `PWR` y `BOOT`.
- **Criterio de éxito:** Consola serie en `COM5` reportando los 6 dispositivos I2C, telemetría de batería en vivo y detección limpia del botón `PWR` y `BOOT`. _(Verificado al 100% en Entrada #003 de la Bitácora)._

---

## Fase 2: Encendido de Pantalla AMOLED ($410 \times 502$) y Panel Táctil (`FT3168`) — [COMPLETADA]

- **Objetivo:** Dominar la pantalla y el panel táctil con aceleración en PSRAM.
- **Tareas:**
  1. [x] Implementar `hal_display` usando el bus QSPI (`GPIO 4, 5, 6, 7, 11, 12, 8, 13`) con el driver `CO5300 / SH8601` y offset horizontal exacto de `22` píxeles (`0x16`).
  2. [x] Probar el control de brillo por software (de 0% a 100%) y renderizado de colores puros.
  3. [x] Implementar `hal_touch` (`FT3168` en `0x38`, `RST=9`, `INT=38`) y verificar coordenadas $(X, Y)$ en tiempo real al tocar la pantalla.
  4. [x] Integrar el motor gráfico **LVGL** (`v8.4.0`) con doble _buffer_ (~402 KB) en la Octal PSRAM de 8 MB y navegación por gestos (_Swipe_).
- **Criterio de éxito:** Interfaz LVGL funcionando a 60 FPS en pantalla, respondiendo instantáneamente al dedo y deslizando entre pantallas de prueba. _(Completado en Entradas #004 y #005 de la Bitácora)._

---

## Fase 3: Reloj en Tiempo Real (`PCF85063`) y Tu Primera Watchface a Medida — [COMPLETADA]

- **Objetivo:** Convertir la placa en un reloj funcional y estético diseñado 100% a tu gusto.
- **Tareas:**
  1. [x] Implementar `hal_rtc` para leer y guardar la fecha/hora en el chip **PCF85063** (`0x51`, codificación BCD y cálculo automático de día de la semana), manteniendo la hora incluso si se reinicia el procesador.
  2. [x] Crear el módulo `time_sync` para sincronizar la hora por servidor NTP vía Wi-Fi (`UTC-5`), por puerto serie USB (`TYYYY-MM-DD HH:MM:SS` / `monitor_serial.ps1 -SyncTime`).
  3. [x] Implementar la esfera `scr_watchface`. La versión actual muestra fecha en español, hora de 12 horas en Bahnschrift y próxima cita sobre el fondo lunar.
- **Criterio de éxito:** El reloj muestra la hora exacta, conserva la hora al apagarse/reiniciarse y luce tu propio diseño visual en alta resolución. _(Completado en Entrada #006 de la Bitácora)._

---

## Fase 4. Movimiento y uso diario con batería

- [x] El sensor QMI8658 mide la inclinación con el acelerómetro en modo de bajo consumo.
- [x] El firmware reconoce la transición de brazo bajo a posición de lectura. También conserva el encendido por toque y el botón lateral.
- [x] La pantalla se apaga después de 20 segundos de inactividad. El procesador sigue ejecutando el programa.
- [x] Verificar que el botón lateral permite volver a encender el reloj con el USB desconectado.
- [ ] Medir una jornada de uso con batería. Cargar al 100 %, fijar el brillo al 50 % y anotar la hora y el porcentaje al desconectar, a las dos horas y al final del día. Registrar el tiempo de uso en muñeca, el tiempo en reposo y la disponibilidad del punto de acceso Wi-Fi del celular para poder repetir la prueba en condiciones comparables. Si el reloj se apaga antes, registrar cuándo se observó el apagado.
- [ ] Comprobar por separado que la hora se conserva tras varias horas de apagado completo. Comparar con la hora del celular al encenderlo sin cable y antes de que se sincronice con Calendar.
- Las pruebas físicas se registran en la [bitácora técnica](../logs/BITACORA_TECNICA.md), entradas #010, #011 y #021.

---

## Fase 5: Centro de Control, Menú de Apps y Utilidades Locales

- **Objetivo:** Dotar al reloj de navegación completa por gestos (_Swipe_).
- **Tareas:**
  1. **Deslizar hacia abajo:** Panel de control rápido (barra deslizante de brillo, nivel exacto de batería en mV/%, interruptor de Wi-Fi, modo linterna con pantalla blanca al 100%).
  2. **Deslizar hacia la izquierda/derecha:** Carrusel de utilidades hechas a tu medida (Cronómetro, Temporizador/Alarma con sonido por el altavoz `ES8311`, monitor de actividad/pasos).
  3. [x] Deslizar entre la esfera y Ajustes. La cabecera indica la batería y si está cargando. Brillo y volumen se guardan al soltar los controles y se recuperan al arrancar.

---

## Fase 6: Funciones Inteligentes Avanzadas (A Elección y Gusto del Usuario)

> [!NOTE]
> Para el diseño profundo de arquitectura, librerías, cuestionario de preferencias y esquemas de conexión de esta fase, consulta la carpeta:
> [`docs/07-analisis-integraciones/`](file:///G:/ITM/reloj-inteligente/docs/07-analisis-integraciones/00-resumen-ejecutivo-y-preferencias.md)

- **Opciones analizadas y listas para implementar según las respuestas del usuario:**
  - [x] **Pilar 1: Google Calendar & Timeline Ejecutivo — [COMPLETADO EN v0.8.0]:** Sincronización ligera vía Google Apps Script Webhook (`tools/google-apps-script/calendar_bridge.gs`), servicio `calendar_service` con ráfagas Wi-Fi (`WIFI_OFF` por defecto, lectura de datos en memoria externa, descarga en segundo plano y verificación del servidor), próximo evento en Watchface bajo la fecha y modal emergente ejecutivo al tocar. *(Ver `docs/07-analisis-integraciones/01-google-calendar-y-timeline.md`)*.
  - [ ] **Pilar 2: Agente de IA y Telegram en la Muñeca:** Micrófonos `ES7210` y altavoz `ES8311` con pulsador lateral para dictar notas, hacer preguntas a Google Gemini y recibir respuestas de texto/audio. *(Ver `docs/07-analisis-integraciones/02-agente-ia-telegram-y-voz.md`)*.
  - [ ] **Pilar 3: YouTube Music, Llamadas y Notificaciones (BLE):** Integración con la app de código abierto `Chronos` (pila NimBLE) para metadatos de canciones, botones multimedia, identificador de llamadas con opción de silenciar/colgar y notificaciones de Telegram/WhatsApp. *(Ver `docs/07-analisis-integraciones/03-youtube-music-llamadas-y-ble.md`)*.
  - [ ] **Pilar 4: Audio Offline y Tarjeta MicroSD:** Reproductor de música MP3/podcasts local directo al altavoz y grabadora de voz autónoma sin conexión a internet. *(Ver `docs/07-analisis-integraciones/04-audio-offline-y-microsd.md`)*.
