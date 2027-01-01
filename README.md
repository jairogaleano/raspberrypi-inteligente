# Raspberry Pi Inteligente — Controlador Multimedia Unificado (C + Python IA)

**Versión:** `0.2` (arquitectura híbrida: cuerpo C + cerebro Python con Gemini)  
**Plataforma:** Raspberry Pi 3B (Raspberry Pi OS, arm64)  
**Idiomas:** C11 (cuerpo), Python 3 (asistente IA)  
**Licencia:** MIT

---

## Descripción

Controlador unificado para la Raspberry Pi 3B que combina:

* **Cuerpo en C** (`src/`): un único proceso ligero (~4 MB RAM) que gestiona la
  pantalla OLED SSD1306, los botones GPIO, el cliente MPD y el visualizador de
  espectro nativo. Expone un **socket UNIX JSON** para control externo.
* **Cerebro en Python** (`asistente/`): asistente basado en **Gemini**
  (`gemini-3.5-flash-lite`) con *function calling*. Puede razonar sobre peticiones
  del usuario y ejecutarlas en el cuerpo C a través del socket UNIX.

**Arquitectura:** el cuerpo C se ejecuta como demonio (`systemd`) y expone un
socket en `/tmp/raspberrypi-inteligente.sock`. El asistente Python se conecta a
ese socket para enviar comandos (MPD, GPIO, OLED, temperatura, etc.) sin tener
que parar ni reiniciar el servicio multimedia.

---

## Arquitectura modular

### Cuerpo C (`src/`) — bajo nivel, tiempo real

| Módulo | Ficheros | Responsabilidad |
|--------|----------|-----------------|
| `utils` | `src/utils.c`, `src/utils.h` | Tiempo, log, lectura YAML simple, directorio base |
| `config` | `src/config.c`, `src/config.h` | Valores por defecto y carga de `config.yaml` |
| `oled` | `src/oled.c`, `src/oled.h` | Pantalla OLED SSD1306 + FreeType2, páginas de info, menú |
| `mpd` | `src/mpd.c`, `src/mpd.h` | Cliente MPD TCP directo (estado, volumen, playlists, radio) |
| `spectrum` | `src/spectrum.c`, `src/spectrum.h` | Analizador de espectro nativo (FFT radix-2, 1024 puntos) |
| `audio` | `src/audio.c`, `src/audio.h` | Reproductor TTS (mpg123) con cola no bloqueante |
| `gpio` | `src/gpio.c`, `src/gpio.h` | Botones GPIO vía `<linux/gpio.h>` |
| `sys` | `src/sys.c`, `src/sys.h` | Métricas de sistema (CPU, RAM, disco, temperatura, red) |
| `bridge` | `src/bridge.c`, `src/bridge.h` | **Servidor socket UNIX JSON** — expone comandos al Python |
| `app` | `src/app.c`, `src/app.h` | Lógica principal: estados, menú, eventos GPIO, renderizado |
| `main` | `src/main.c` | Punto de entrada, inicialización y bucle principal |

### Cerebro Python (`asistente/`) — capa de IA

| Fichero | Responsabilidad |
|---------|-----------------|
| `agente.py` | Chat con Gemini + *function calling*. Decide qué herramienta ejecutar. |
| `tools_bridge.py` | Herramientas que envían comandos JSON al socket UNIX del cuerpo C. |
| `.env.example` | Plantilla para `GEMINI_API_KEY` (no subir la clave real). |
| `venv/` | Entorno virtual Python (no subir). |

---

## Protocolo del socket UNIX (bridge)

El cuerpo C escucha en `/tmp/raspberrypi-inteligente.sock`. El protocolo es
líneas de texto JSON, una por comando:

**Request:**
```json
{"cmd": "mpc_status"}
{"cmd": "mpc_command", "action": "play"}
{"cmd": "mpc_command", "action": "volume", "valor": "70"}
{"cmd": "mpc_clear_add_url", "arg1": "https://streamingecuador.net:8287/hcjb"}
{"cmd": "mpc_findadd_artist", "arg1": "Abel Zavala"}
{"cmd": "temp_cpu"}
{"cmd": "gpio_read", "arg1": 17}
{"cmd": "oled_show", "arg1": "Hola", "arg2": "3.0"}
{"cmd": "quit"}
```

**Response:**
```json
{"ok": true, "resultado": "play"}
{"ok": true, "resultado": "estado=play|titulo=...|volumen=70|icono=play"}
{"ok": false, "error": "comando desconocido: xxx"}
```

---

## Instalación y compilación

### Requisitos en la Raspberry Pi

```bash
sudo apt update
sudo apt install -y build-essential libfreetype-dev pkg-config mpg123 \
                    python3 python3-venv python3-pip
```

### Compilar el cuerpo C

```bash
cd /home/plex/Documentos/raspberrypi-inteligente
make
```

Esto genera el binario `multimedia` en la raíz del proyecto.

### Instalar (requiere root)

```bash
sudo make install        # binario + config.yaml en $(PREFIX)
sudo make install-service # unit de systemd en /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable raspberrypi-inteligente.service
sudo systemctl start raspberrypi-inteligente.service
```

Variables del `Makefile`:

| Variable | Default | Qué controla |
|----------|---------|--------------|
| `PREFIX` | `/home/plex/Documentos/raspberrypi-inteligente` | Carpeta de instalación |
| `UNITDIR` | `/etc/systemd/system` | Destino de la unit de systemd |
| `SERVICE_USER` | usuario que ejecuta make | `User=`/`Group=` de la unit |

### Generar los sonidos (MP3)

Los clips de audio TTS no se incluyen en el repositorio. Ejecuta tras la
instalación:

```bash
python3 gen_sounds.py   # crea sonidos/ con 36 MP3
```

### Configurar el asistente Python (IA)

```bash
cd asistente
cp .env.example .env
# Editar .env y poner tu GEMINI_API_KEY real
source venv/bin/activate
python3 agente.py
```

---

## Configuración (`config.yaml`)

```yaml
oled:
  i2c_address: 0x3C
  width: 128
  height: 64
  i2c_bus: 1
  idle_seconds: 600

gpio:
  btn_black: 17   # Play/Pausa · Larga: Menú
  btn_white: 27   # Anterior · Larga: Volumen directo
  btn_red: 5      # Siguiente · Larga: Vista OLED
  debounce: 0.12
  long_press: 1.0
  min_press: 0.04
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
  gain: 2.5
  debug: false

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
sudo systemctl status raspberrypi-inteligente.service
sudo journalctl -u raspberrypi-inteligente.service -f
systemctl --failed
```

Consumo típico del cuerpo C: **~4,3 MB RSS**, ~1,1–1,3 % de un núcleo en reposo,
~2–3 % con música (espectro FFT).

### Logs y depuración

Todos los mensajes de `utils_log_msg` se escriben a stdout y son capturados por
systemd. Verlos en tiempo real:

```bash
sudo journalctl -u raspberrypi-inteligente.service -f
```

Si el espectro se ve saturado (todas las barras al máximo), reduce `espectro.gain`
en `config.yaml` (por defecto `4.0`; prueba con `2.5` o `1.5`). Si se queda muy
bajo, súbelo a `6.0` o `8.0`.

Para ver el detalle de cada barra y el estado del FIFO, activa `espectro.debug: true`
en `config.yaml` y reinicia el servicio:

```bash
sudo systemctl restart raspberrypi-inteligente.service
sudo journalctl -u raspberrypi-inteligente.service -f | grep espectro
```

**Importante:** para que el espectro reciba datos, MPD debe tener un
`audio_output` de tipo `fifo` apuntando a `/tmp/mpd.fifo` en su `mpd.conf`.
Sin eso, `spectrum_update` no leerá nada y las barras se quedarán a cero.

---

## Roadmap

* [x] v0.1 — Modularización del código C (cuerpo multimedia)
* [x] v0.2 — Arquitectura híbrida: cuerpo C + cerebro Python (Gemini) vía socket UNIX
* [ ] v0.3 — Disparador GPIO para activar el asistente por voz/botón
* [ ] v0.4 — Integración con Home Assistant / Telegram
* [ ] v1.0 — Lanzamiento estable unificado

---

## Auditoría y mejoras (con Antigravity)

Cambios de seguridad, concurrencia y estabilidad realizados mediante auditoría asistida con **Google Antigravity**:

* **Hardening del bridge UNIX (`src/bridge.c`):**
  * Permisos del socket `/tmp/raspberrypi-inteligente.sock` restringidos a `0600`.
  * Sustitución de `popen()` por `fork()` + `execvp()` sin shell en `systemctl` (con validación de acción y nombre de servicio) y en `shell` (lista blanca de solo lectura: `uptime`, `df -h`, `free -h`, `uname -a`, `vcgencmd measure_temp`, `ip addr`, `mpc status`).
  * Escape JSON en respuestas (`json_escape`) y lectura con buffer persistente para líneas fragmentadas.
  * Reactivación automática de la OLED al recibir `oled_show` por el bridge y redibujado inmediato tras `oled_clear`.
* **Sincronización multihilo (`src/app.c`, `src/app.h`, `src/mpd.c`, `src/mpd.h`):**
  * Protección con `pthread_mutex_t` para `OLEDDisplay` (`oled_lock`) y la caché de `MPDController` (`lock`), evitando condiciones de carrera entre el hilo principal, el hilo de audio y el bridge.
* **Asistente Python e instalador (`asistente/agente.py`, `scripts/instalar.sh`):**
  * Soporte completo para múltiples llamadas a herramientas en un mismo turno de *function calling*.
  * Inclusión de `gTTS` en las dependencias instaladas por `scripts/instalar.sh`.

---

## Licencia

MIT. Véase el fichero `LICENSE`.
