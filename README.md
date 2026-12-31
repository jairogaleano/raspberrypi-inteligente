# Raspberry Pi Inteligente — Controlador Multimedia Unificado (C)

**Versión:** `0.1` (nueva implementación, modularizada)  
**Plataforma:** Raspberry Pi 3B (Raspberry Pi OS, arm64)  
**Idioma:** C11, compilado con `gcc`  
**Licencia:** MIT

---

## Descripción

Controlador ligero y eficiente en C (un único proceso, ~4 MB RAM) para la
Raspberry Pi 3B que gestiona en un mismo binario:

* **Pantalla OLED SSD1306** por I2C (`/dev/i2c-1`, 128×64, dirección `0x3C`) con
  FreeType2, caché de glifos, dirty flag y apagado automático por inactividad.
* **Botones GPIO** por `/dev/gpiochip0` (`<linux/gpio.h>`): 3 botones
  (negro, blanco, rojo) con detección de pulsación corta/larga y debounce.
* **Cliente MPD** por socket TCP directo (sin subprocesos `mpc`).
* **Visualizador de espectro nativo en C** (FFT radix-2 de 1024 puntos sobre
  `/tmp/mpd.fifo`, sin proceso externo como CAVA).
* **Sonidos TTS** (mpg123) en cola secuencial no bloqueante.
* **Menú en pantalla:** Radio HCJB, Favoritos, Aleatorio todo, Volumen, Detener.

Este proyecto nace de la modularización de
[`multimedia-rpi`](https://github.com/jairogaleano/multimedia-rpi) (v2.1, un
solo fichero `multimedia.c` de 2701 líneas) en módulos independientes y
mantenibles, como primer paso hacia una implementación unificada con el asistente
de inteligencia basada en Gemini (`raspberrypi-inteligente` en Python).

> **Estado v0.1:** modularización completa del código C de bajo nivel. El
> proyecto original `multimedia-rpi` se mantiene intacto y sin cambios.

---

## Arquitectura modular

El código se divide en 10 módulos bajo `src/`:

| Módulo | Ficheros | Responsabilidad |
|--------|----------|-----------------|
| `utils` | `src/utils.c`, `src/utils.h` | Tiempo, log, lectura YAML simple, directorio base del ejecutable |
| `config` | `src/config.c`, `src/config.h` | Valores por defecto y carga de `config.yaml` |
| `oled` | `src/oled.c`, `src/oled.h` | Pantalla OLED SSD1306 + FreeType2, caché de glifos, páginas de info, menú, volumen, espectro |
| `mpd` | `src/mpd.c`, `src/mpd.h` | Cliente MPD TCP directo (estado, volumen, playlists, radio) |
| `spectrum` | `src/spectrum.c`, `src/spectrum.h` | Analizador de espectro nativo (FFT radix-2, 1024 puntos) |
| `audio` | `src/audio.c`, `src/audio.h` | Reproductor TTS (mpg123) con cola no bloqueante y hilo de trabajo |
| `gpio` | `src/gpio.c`, `src/gpio.h` | Botones GPIO vía `<linux/gpio.h>` con debounce y pulsación corta/larga |
| `sys` | `src/sys.c`, `src/sys.h` | Métricas de sistema (CPU, RAM, disco, temperatura, red, IP) |
| `app` | `src/app.c`, `src/app.h` | Lógica principal: estados, menú, eventos GPIO, renderizado, idle-off |
| `main` | `src/main.c` | Punto de entrada, inicialización y bucle principal |

**Flujo del bucle principal:**

```
main()
  ├── app_init()          → carga config.yaml + valores por defecto
  ├── oled_init()         → OLED I2C + FreeType2
  ├── spectrum_init()     → abre /tmp/mpd.fifo
  ├── mpd_init()          → configura cliente MPD
  ├── audio_init()        → lanza hilo de sonidos TTS
  ├── gpio_init()         → configura 3 botones GPIO
  └── bucle mientras running:
        ├── gpio_poll()   → detecta pulsaciones (corta/larga)
        ├── app_tick()    → estado MPD, idle-off OLED, páginas/info/espectro
        └── sleep()       → espera según gpio_poll_interval
```

---

## Características principales

### Pantalla OLED SSD1306 (128×64)

* 6 páginas de información rotativas: reloj, red, sistema, uptime, discos, MPD.
* Visualizador de espectro nativo con barras segmentadas estilo LED y pico con
  caída suave.
* Apagado automático tras `oled_idle_seconds` sin música ni pulsaciones;
  reencendido instantáneo con actividad.
* Fuente bitmap 5×7 integrada como fallback si falta FreeType2.

### Botones GPIO (3 botones)

| Botón | GPIO | Corta | Larga |
|-------|------|-------|-------|
| Negro | 17 | Play/Pausa | Entrar al menú |
| Blanco | 27 | Anterior (track) | Entrar modo volumen directo |
| Rojo | 5 (pin 29) | Siguiente (track) | Cambiar vista OLED |

En menú: negro = confirmar/salir · blanco = opción anterior · rojo = opción siguiente.

### MPD

* Conexión directa por socket TCP a `localhost:6600`.
* Caché de estado con TTL configurable para evitar consultas excesivas.
* Comandos: play/pause/stop/next/prev/volume, carga de URL (radio HCJB),
  `findadd` por artista (favoritos), biblioteca aleatoria.

### Sonidos (TTS)

* Clips MP3 generados con gTTS (español US, ×1.5).
* Cola secuencial no bloqueante en hilo aparte; no interrumpe el bucle principal.
* Pausa/reanuda MPD automáticamente al hablar.

---

## Instalación y compilación

### Requisitos en la Raspberry Pi

```bash
sudo apt update
sudo apt install -y build-essential libfreetype-dev pkg-config mpg123
```

### Compilar

```bash
cd /home/plex/Documentos/raspberrypi-inteligente   # o donde lo clones
make
```

Esto genera el binario `multimedia` en la raíz del proyecto.

### Instalar (requiere root)

```bash
sudo make install        # binario + config.yaml en $(PREFIX)
sudo make install-service # unit de systemd en $(UNITDIR)
sudo systemctl daemon-reload
sudo systemctl restart multimedia.service
sudo journalctl -u multimedia.service -f
```

Variables del `Makefile`:

| Variable | Default | Qué controla |
|----------|---------|--------------|
| `PREFIX` | `/home/plex/Documentos/multimedia` | Carpeta de instalación (binario + config + sounds/) |
| `UNITDIR` | `/etc/systemd/system` | Destino de la unit de systemd |
| `SERVICE_USER` | usuario que ejecuta make | `User=`/`Group=` de la unit |

Ejemplo con `sudo` (importante pasar `SERVICE_USER`):

```bash
sudo make install PREFIX=/home/plex/Documentos/multimedia
sudo make install-service PREFIX=/home/plex/Documentos/multimedia SERVICE_USER=plex
```

### Generar los sonidos (MP3)

Los clips de audio TTS no se incluyen en el repositorio. Ejecuta tras la
instalación:

```bash
python3 gen_sounds.py   # crea sounds/ con 36 MP3 (gTTS, español US ×1.5)
```

---

## Configuración (`config.yaml`)

```yaml
oled:
  i2c_address: 0x3C
  width: 128
  height: 64
  i2c_bus: 1
  idle_seconds: 600   # 0 = nunca apagar

gpio:
  btn_black: 17   # Play/Pausa · Larga: Menú
  btn_white: 27   # Anterior · Larga: Volumen directo
  btn_red: 5      # Siguiente · Larga: Vista OLED (pin 29)
  debounce: 0.12
  long_press: 1.0
  min_press: 0.04
  both_window: 0.20
  poll_interval: 0.05

mpd:
  host: localhost
  port: 6600
  hcjb_url: "https://streamingecuador.net:8287/hcjb"
  favorite_artist: "Mägo de Oz"
  library_path: "biblioteca"

ui:
  bars_seconds: 60
  info_seconds_per_page: 4
  sleep_bars: 0.04
  sleep_info: 0.30
  sleep_mpd_scroll: 0.08
  ttl_mpd: 2.0
  check_mpd_interval: 5.0
  ssd_mount_path: "/mnt/ssd-old"

audio:
  sounds_dir: "sounds"
  mpg123: "mpg123"

espectro:
  num_bars: 12
  ascii_max_range: 62

menu:
  options:
    - "Radio HCJB"
    - "Favoritos"
    - "Aleatorio todo"
    - "Volumen"
    - "Detener"
```

---

## Estado del servicio

```bash
sudo systemctl status multimedia.service      # estado, PID, reinicios
sudo journalctl -u multimedia.service -f      # logs en vivo
systemctl --failed                             # verificar 0 units fallidas
```

Consumo típico: **~4,3 MB RSS**, ~1,1–1,3 % de un núcleo en reposo,
~2–3 % con música (espectro FFT).

---

## Rollback

Si algo falla, el código anterior monolítico (`multimedia.c` de 2701 líneas)
permanece intacto en el proyecto original
[`multimedia-rpi`](https://github.com/jairogaleano/multimedia-rpi). Este
proyecto (`raspberrypi-inteligente`) es una **nueva implementación modular**
desde la versión `0.1`.

---

## Roadmap (v0.1 → v1.0)

* [x] v0.1 — Modularización del código C (este release)
* [ ] v0.2 — Integración con asistente de inteligencia (Gemini) + function calling
* [ ] v0.3 — API REST para control remoto
* [ ] v1.0 — Lanzamiento estable unificado (C + asistente)

---

## Licencia

MIT. Véase el fichero `LICENSE`.