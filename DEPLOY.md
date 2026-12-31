# Despliegue y operación — raspberrypi-inteligente v0.2

Este documento resume lo realizado y los pasos finales para desplegar el
proyecto en la Raspberry Pi 3B (servidor).

---

## Qué se ha realizado

| Componente | Estado | Detalle |
|------------|--------|---------|
| Cuerpo C modularizado | ✅ Hecho | 10 módulos en `src/` (utils, config, oled, mpd, spectrum, audio, gpio, sys, bridge, app, main) |
| Socket UNIX JSON bridge | ✅ Hecho | `src/bridge.c/h` expone comandos en `/tmp/raspberrypi-inteligente.sock` |
| Cerebro Python (Gemini) | ✅ Hecho | `asistente/agente.py` con function calling |
| Herramientas bridge Python | ✅ Hecho | `asistente/tools_bridge.py` comunica con el socket |
| Servicio systemd | ✅ Hecho | `systemd/raspberrypi-inteligente.service` |
| Script de instalación | ✅ Hecho | `scripts/instalar.sh` |
| Documentación | ✅ Hecho | `README.md` (v0.2) + este `DEPLOY.md` |
| Repositorio GitHub | ✅ Hecho | https://github.com/jairogaleano/raspberrypi-inteligente |
| Proyecto original multimedia-rpi | ✅ Intacto | Sin cambios |

---

## Arquitectura en resumen

```
┌─────────────────┐      socket UNIX JSON      ┌─────────────────────┐
│   Asistente     │◄────────────────────────────►│   Cuerpo C         │
│   Python (IA)   │      /tmp/raspberrypi-     │   (multimedia)       │
│   Gemini + FC   │      inteligente.sock      │   OLED + GPIO + MPD  │
└─────────────────┘                            │   Espectro FFT       │
                                               └─────────────────────┘
```

El cuerpo C se ejecuta como demonio systemd y **no se para** cuando la IA actúa.
El asistente Python se conecta como cliente y envía comandos JSON.

---

## Pasos finales — despliegue en la Raspberry Pi

### 1. Copiar el proyecto a la Pi

Desde el ThinkPad (o cualquier máquina con acceso a la Pi):

```bash
scp -r /home/xairo/Proyectos/raspberrypi-inteligente \
  plex@192.168.10.2:/home/plex/Documentos/
```

### 2. Conectar a la Pi y ejecutar la instalación

```bash
ssh plex@192.168.10.2
cd /home/plex/Documentos/raspberrypi-inteligente
sudo bash scripts/instalar.sh
```

El script:
- Instala dependencias del sistema (`build-essential`, `libfreetype-dev`, `pkg-config`, `mpg123`, `python3-venv`, etc.)
- Crea el entorno virtual Python en `asistente/venv`
- Instala `python-dotenv` y `google-genai`
- Compila el cuerpo C con `make`
- Instala binario + `config.yaml` en `PREFIX`
- Instala la unit de systemd y la arranca

### 3. Verificar que el cuerpo C está activo

```bash
systemctl status raspberrypi-inteligente.service
systemctl is-active raspberrypi-inteligente.service
```

Debe mostrar `active (running)`.

### 4. Verificar que el socket bridge existe

```bash
ls -la /tmp/raspberrypi-inteligente.sock
```

Debe existir el archivo socket.

### 5. Configurar el asistente de IA

```bash
cd /home/plex/Documentos/raspberrypi-inteligente/asistente
cp .env.example .env
```

Editar `.env` y poner la clave real:

```ini
GEMINI_API_KEY=tu_clave_real_de_gemini
```

### 6. Probar el asistente

```bash
source venv/bin/activate
python3 agente.py
```

Probar comandos como:
- "¿Cuál es la temperatura de la CPU?"
- "Pon la radio HCJB"
- "Muestra en la OLED: Hola desde la IA"
- "Estado de MPD"

Escribir `salir` para terminar.

---

## Comandos útiles de operación

```bash
# Ver logs del cuerpo C en tiempo real
sudo journalctl -u raspberrypi-inteligente.service -f

# Reiniciar el servicio
sudo systemctl restart raspberrypi-inteligente.service

# Verificar si el socket está escuchando
ls -la /tmp/raspberrypi-inteligente.sock

# Probar el bridge manualmente (desde la Pi)
echo '{"cmd":"temp_cpu"}' | socat - UNIX-CONNECT:/tmp/raspberrypi-inteligente.sock
```

*(Si `socat` no está instalado: `sudo apt install socat`)*

---

## Protocolo de comandos (socket UNIX)

Ejemplos de JSON que acepta el bridge:

| Comando | JSON de ejemplo |
|---------|-----------------|
| Estado MPD | `{"cmd":"mpc_status"}` |
| Play/Pause | `{"cmd":"mpc_command","action":"play"}` |
| Volumen | `{"cmd":"mpc_command","action":"volume","valor":"70"}` |
| Radio HCJB | `{"cmd":"mpc_clear_add_url","arg1":"https://streamingecuador.net:8287/hcjb"}` |
| Artista favorito | `{"cmd":"mpc_findadd_artist","arg1":"Abel Zavala"}` |
| Biblioteca aleatoria | `{"cmd":"mpc_add_random_library"}` |
| Temperatura CPU | `{"cmd":"temp_cpu"}` |
| Mostrar en OLED | `{"cmd":"oled_show","arg1":"Hola","arg2":"3.0"}` |
| Salir | `{"cmd":"quit"}` |

Respuesta siempre es JSON: `{"ok":true,"resultado":"..."}` o `{"ok":false,"error":"..."}`.

---

## Solución de problemas

| Problema | Solución |
|----------|----------|
| El servicio no arranca | `sudo journalctl -u raspberrypi-inteligente.service -n 50 --no-pager` |
| Socket no existe | El cuerpo C puede no haber arrancado; revisar logs |
| El asistente dice "bridge socket no disponible" | El servicio C no está corriendo; iniciarlo con `systemctl start` |
| `GEMINI_API_KEY` no encontrada | Crear `.env` en `asistente/` con la clave real |
| Error de permisos en el socket | El servicio corre como `plex`; el asistente también debe correr como `plex` |

---

## Archivos del proyecto (despliegue)

```
/home/plex/Documentos/raspberrypi-inteligente/
├── multimedia                  # binario compilado (cuerpo C)
├── config.yaml                 # configuración del cuerpo
├── src/                        # fuentes C
├── asistente/
│   ├── agente.py               # cerebro IA
│   ├── tools_bridge.py         # herramientas socket
│   ├── venv/                   # entorno Python
│   └── .env                    # GEMINI_API_KEY (crear desde .env.example)
├── systemd/
│   └── raspberrypi-inteligente.service
├── scripts/
│   └── instalar.sh
├── README.md
└── DEPLOY.md                   # este documento
```

---

## Notas importantes

- **No subir el `.env` con la clave real a GitHub.** Solo se sube `.env.example`.
- El cuerpo C y el asistente Python deben correr como el mismo usuario (`plex`) para acceder al socket UNIX sin problemas de permisos.
- El proyecto original `multimedia-rpi` no se modificó; este es un proyecto nuevo y separado.