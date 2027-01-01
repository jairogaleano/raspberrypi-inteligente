"""
Agente inteligente híbrido para Raspberry Pi 3B.
Cerebro: Gemini (nube). Cuerpo: raspberrypi-inteligente (C, socket UNIX).

Características:
  - Entrada por consola (interactivo) o FIFO /tmp/agente.fifo (--daemon / systemd)
  - Respuestas en voz viva (Piper TTS local si está disponible, o gTTS + mpg123)
  - Paginación automática en pantalla OLED para respuestas largas
  - Interrupción de voz (barge-in) con Enter o pulsación de botón físico GPIO
  - Temporizadores/alarmas musicales y búsqueda de canciones en MPD
  - Memoria persistente en asistente/memoria.json

Requiere GEMINI_API_KEY en el entorno o en .env
"""
import glob
import json
import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from dotenv import load_dotenv
from google import genai
from google.genai import types
from gtts import gTTS

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, BASE_DIR)
from tools_bridge import (  # noqa: E402
    MAPA_HERRAMIENTAS,
    gpio_event_seq,
    mpc_command,
    mpc_status,
    oled_clear,
    oled_show,
)

load_dotenv(os.path.join(BASE_DIR, ".env"))

API_KEY = os.getenv("GEMINI_API_KEY")
if not API_KEY:
    print("Falta GEMINI_API_KEY. Ponla en el archivo .env o exportala.")
    sys.exit(1)

client = genai.Client(api_key=API_KEY)
MODELO = "gemini-3.5-flash-lite"

MEMORIA_PATH = os.path.join(BASE_DIR, "memoria.json")
AGENTE_FIFO = "/tmp/agente.fifo"

# ---------------------------------------------------------------------------
# Memoria persistente
# ---------------------------------------------------------------------------

def _cargar_memoria() -> dict:
    try:
        with open(MEMORIA_PATH, "r", encoding="utf-8") as f:
            data = json.load(f)
            if isinstance(data, dict):
                data.setdefault("facts", [])
                data.setdefault("history", [])
                return data
    except (OSError, json.JSONDecodeError):
        pass
    return {"facts": [], "history": []}


def _guardar_memoria(mem: dict) -> None:
    try:
        mem["facts"] = mem.get("facts", [])[-30:]
        mem["history"] = mem.get("history", [])[-10:]
        with open(MEMORIA_PATH, "w", encoding="utf-8") as f:
            json.dump(mem, f, ensure_ascii=False, indent=2)
    except OSError as e:
        print(f"[Error guardando memoria: {e}]")


_memoria = _cargar_memoria()
_memoria_lock = threading.Lock()


def guardar_recuerdo(dato: str) -> str:
    """Guarda un dato o preferencia importante en la memoria persistente."""
    dato = dato.strip()
    if not dato:
        return "dato vacío"
    with _memoria_lock:
        if dato not in _memoria["facts"]:
            _memoria["facts"].append(dato)
            _guardar_memoria(_memoria)
    return f"recordado: {dato}"


# ---------------------------------------------------------------------------
# Temporizadores y alarmas musicales
# ---------------------------------------------------------------------------

_timers: list[dict] = []
_timers_lock = threading.Lock()
_timer_seq = 0
_speak_lock = threading.Lock()


def _ejecutar_temporizador(tid: int, accion: str, detalle: str) -> None:
    with _timers_lock:
        _timers[:] = [t for t in _timers if t["id"] != tid]

    print(f"\n[Temporizador #{tid} disparado: {accion} ({detalle})]")
    if accion == "stop":
        mpc_command("stop", "")
        decir("Temporizador cumplido, música detenida.")
    elif accion == "play_radio":
        mpc_command("clear_add_url", detalle or "https://streamingecuador.net:8287/hcjb")
        decir("Temporizador cumplido, reproduciendo radio.")
    elif accion == "recordatorio":
        decir(f"Recordatorio: {detalle or 'tienes un aviso programado.'}")
    else:
        decir(f"Temporizador cumplido: {detalle or accion}")


def programar_temporizador(minutos: float, accion: str, detalle: str = "") -> str:
    """Programa una acción tras N minutos (stop, play_radio, recordatorio)."""
    global _timer_seq
    if minutos <= 0 or minutos > 1440:
        return "Error: los minutos deben estar entre 0.1 y 1440."
    accion = accion.strip().lower()
    if accion not in {"stop", "play_radio", "recordatorio"}:
        return "Error: acción debe ser 'stop', 'play_radio' o 'recordatorio'."

    with _timers_lock:
        _timer_seq += 1
        tid = _timer_seq
        timer = threading.Timer(
            minutos * 60.0,
            _ejecutar_temporizador,
            args=(tid, accion, detalle),
        )
        timer.daemon = True
        _timers.append({
            "id": tid,
            "accion": accion,
            "detalle": detalle,
            "vence_en": time.time() + minutos * 60.0,
            "timer": timer,
        })
        timer.start()
    return f"temporizador #{tid} programado en {minutos:.1f} minutos ({accion})"


def listar_temporizadores() -> str:
    """Lista los temporizadores activos."""
    with _timers_lock:
        if not _timers:
            return "no hay temporizadores activos"
        ahora = time.time()
        partes = []
        for t in _timers:
            rest_min = max(0.0, (t["vence_en"] - ahora) / 60.0)
            partes.append(f"#{t['id']} {t['accion']} en {rest_min:.1f} min")
        return "; ".join(partes)


def cancelar_temporizadores() -> str:
    """Cancela todos los temporizadores activos."""
    with _timers_lock:
        n = len(_timers)
        for t in _timers:
            t["timer"].cancel()
        _timers.clear()
    return f"{n} temporizadores cancelados"


def mpc_play_youtube(consulta: str) -> str:
    """Busca o extrae audio de YouTube con yt-dlp y lo reproduce en MPD."""
    consulta = consulta.strip()
    if not consulta:
        return "Error: falta la búsqueda o URL de YouTube."
    venv_ytdlp = os.path.join(os.path.dirname(sys.executable), "yt-dlp")
    ytdlp = (
        venv_ytdlp
        if os.path.isfile(venv_ytdlp)
        else (
            shutil.which("yt-dlp")
            or ("/usr/local/bin/yt-dlp" if os.path.isfile("/usr/local/bin/yt-dlp") else None)
        )
    )
    if not ytdlp:
        return "Error: yt-dlp no está instalado en el sistema."

    target = consulta if consulta.startswith(("http://", "https://")) else f"ytsearch1:{consulta}"
    try:
        res = subprocess.run(
            [
                ytdlp,
                "--no-playlist",
                "-f", "bestaudio[ext=m4a]/bestaudio/best",
                "--get-title",
                "--get-url",
                target,
            ],
            capture_output=True,
            text=True,
            timeout=25,
            check=True,
        )
        lineas = [l.strip() for l in res.stdout.splitlines() if l.strip()]
        if len(lineas) < 2:
            return "No se encontró un stream de audio válido en YouTube."
        titulo, stream_url = lineas[0], lineas[-1]
        r = mpc_command("clear_add_url", stream_url)
        if r.startswith("Error"):
            return r
        return f"reproduciendo desde YouTube: {titulo}"
    except subprocess.TimeoutExpired:
        return "Error: tiempo de espera agotado consultando YouTube."
    except subprocess.CalledProcessError as e:
        err = (e.stderr or "").strip().splitlines()
        return f"Error yt-dlp: {err[-1] if err else 'falló la extracción'}"


# ---------------------------------------------------------------------------
# Herramientas para Gemini
# ---------------------------------------------------------------------------

MAPA_COMPLETO = {
    **MAPA_HERRAMIENTAS,
    "guardar_recuerdo": guardar_recuerdo,
    "programar_temporizador": programar_temporizador,
    "listar_temporizadores": listar_temporizadores,
    "cancelar_temporizadores": cancelar_temporizadores,
    "mpc_play_youtube": mpc_play_youtube,
}

HERRAMIENTAS = [
    types.FunctionDeclaration(
        name="mpc_command",
        description="Controla el reproductor MPD (play, pause, stop, next, prev, volume, status, clear_add_url, findadd_artist, add_random_library).",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "action": types.Schema(type=types.Type.STRING,
                                       description="play, pause, stop, next, prev, volume, status, clear_add_url, findadd_artist, add_random_library"),
                "valor": types.Schema(type=types.Type.STRING,
                                      description="Valor para volume (numero), clear_add_url (URL), findadd_artist (nombre artista)"),
            },
            required=["action"],
        ),
    ),
    types.FunctionDeclaration(
        name="mpc_search_play",
        description="Busca canciones por título, artista o álbum en la biblioteca MPD (insensible a mayúsculas) y las reproduce.",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "query": types.Schema(type=types.Type.STRING, description="Texto a buscar (nombre de canción, artista o álbum)"),
            },
            required=["query"],
        ),
    ),
    types.FunctionDeclaration(
        name="mpc_queue",
        description="Lista las primeras canciones en la cola actual de MPD.",
        parameters=types.Schema(type=types.Type.OBJECT, properties={}),
    ),
    types.FunctionDeclaration(
        name="mpc_play_youtube",
        description="Busca una canción en YouTube o recibe una URL de YouTube, extrae el audio con yt-dlp y la reproduce en MPD.",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "consulta": types.Schema(type=types.Type.STRING, description="Nombre de la canción/artista o URL de YouTube"),
            },
            required=["consulta"],
        ),
    ),
    types.FunctionDeclaration(
        name="mpc_status",
        description="Devuelve el estado actual de MPD (qué suena, volumen, estado).",
        parameters=types.Schema(type=types.Type.OBJECT, properties={}),
    ),
    types.FunctionDeclaration(
        name="temp_cpu",
        description="Lee la temperatura de la CPU de la Raspberry Pi.",
        parameters=types.Schema(type=types.Type.OBJECT, properties={}),
    ),
    types.FunctionDeclaration(
        name="gpio_read",
        description="Lee el estado de un pin GPIO (0 o 1).",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "pin": types.Schema(type=types.Type.INTEGER, description="Numero de pin GPIO"),
            },
            required=["pin"],
        ),
    ),
    types.FunctionDeclaration(
        name="oled_show",
        description="Muestra un mensaje en la pantalla OLED de la Raspberry Pi.",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "tipo": types.Schema(type=types.Type.STRING, description="Tipo de aviso (info, play, pausa, stop, carga, menu)"),
                "texto": types.Schema(type=types.Type.STRING, description="Texto a mostrar en la OLED"),
                "duracion": types.Schema(type=types.Type.NUMBER, description="Segundos que se muestra (default 3.0)"),
            },
            required=["texto"],
        ),
    ),
    types.FunctionDeclaration(
        name="oled_clear",
        description="Limpia el mensaje actual de la OLED y vuelve al ciclo normal de páginas.",
        parameters=types.Schema(type=types.Type.OBJECT, properties={}),
    ),
    types.FunctionDeclaration(
        name="systemctl_action",
        description="Gestiona un servicio systemd (start, stop, restart, status, is-active).",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "service": types.Schema(type=types.Type.STRING, description="Nombre del servicio systemd"),
                "action": types.Schema(type=types.Type.STRING, description="Acción: start, stop, restart, status, is-active"),
            },
            required=["service", "action"],
        ),
    ),
    types.FunctionDeclaration(
        name="shell_cmd",
        description="Ejecuta un comando de diagnóstico de solo lectura permitido (uptime, df -h, free -h, uname -a, vcgencmd measure_temp, ip addr, mpc status, who) y devuelve su salida.",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "cmd": types.Schema(type=types.Type.STRING, description="Comando permitido a ejecutar"),
            },
            required=["cmd"],
        ),
    ),
    types.FunctionDeclaration(
        name="guardar_recuerdo",
        description="Guarda un dato o preferencia del usuario en la memoria persistente entre reinicios.",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "dato": types.Schema(type=types.Type.STRING, description="Dato o preferencia a recordar"),
            },
            required=["dato"],
        ),
    ),
    types.FunctionDeclaration(
        name="programar_temporizador",
        description="Programa un temporizador o alarma musical tras un número de minutos.",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "minutos": types.Schema(type=types.Type.NUMBER, description="Minutos hasta que se ejecute"),
                "accion": types.Schema(type=types.Type.STRING, description="stop (apagar música), play_radio (poner radio) o recordatorio"),
                "detalle": types.Schema(type=types.Type.STRING, description="Texto del recordatorio o URL de radio opcional"),
            },
            required=["minutos", "accion"],
        ),
    ),
    types.FunctionDeclaration(
        name="listar_temporizadores",
        description="Lista los temporizadores activos.",
        parameters=types.Schema(type=types.Type.OBJECT, properties={}),
    ),
    types.FunctionDeclaration(
        name="cancelar_temporizadores",
        description="Cancela todos los temporizadores activos.",
        parameters=types.Schema(type=types.Type.OBJECT, properties={}),
    ),
]


def _construir_system_instruction() -> str:
    base = (
        "Eres un asistente inteligente instalado en una Raspberry Pi 3B. "
        "Puedes controlar realmente el equipo a través del cuerpo C: "
        "reproducir música/radio con MPD, buscar y reproducir canciones de la "
        "biblioteca musical local o de YouTube, gestionar servicios systemd, leer la "
        "temperatura de la CPU, leer pines GPIO, programar temporizadores "
        "y mostrar mensajes en la OLED. "
        "Responde siempre en español, de forma clara y breve, en texto plano "
        "sin formato Markdown (no uses asteriscos, negritas, cursivas, "
        "comillas invertidas ni viñetas), ya que tus respuestas se leen en voz alta "
        "y se muestran en una pantalla OLED pequeña. "
        "Cuando el usuario pida algo que implique una acción en la Pi, usa la "
        "herramienta adecuada y reporta el resultado. No inventes acciones que "
        "no hayas ejecutado."
    )
    with _memoria_lock:
        facts = list(_memoria.get("facts", []))
        history = list(_memoria.get("history", []))
    if facts:
        base += "\n\nPreferencias y recuerdos guardados:\n- " + "\n- ".join(facts)
    if history:
        resumen = " | ".join(f"{h['role']}: {h['text'][:80]}" for h in history[-4:])
        base += f"\n\nContexto reciente previo: {resumen}"
    return base


# ---------------------------------------------------------------------------
# Voz (Piper local o gTTS) + Paginación OLED + Barge-in
# ---------------------------------------------------------------------------

def _limpiar_markdown(texto: str) -> str:
    """Elimina símbolos de Markdown para evitar que el TTS los lea en voz alta."""
    texto = re.sub(r"[`*_~]+", "", texto)
    texto = re.sub(r"^\s{0,3}#{1,6}\s+", "", texto, flags=re.MULTILINE)
    return re.sub(r"\s+", " ", texto).strip()


def _paginar_texto(texto: str, max_chars: int = 72) -> list[str]:
    """Divide texto en páginas de hasta max_chars respetando palabras."""
    palabras = texto.split()
    paginas: list[str] = []
    actual = ""
    for p in palabras:
        if not actual:
            actual = p
        elif len(actual) + 1 + len(p) <= max_chars:
            actual += " " + p
        else:
            paginas.append(actual)
            actual = p
    if actual:
        paginas.append(actual)
    return paginas or [texto]


def _buscar_piper() -> tuple[str | None, str | None]:
    piper_bin = os.getenv("PIPER_BIN") or shutil.which("piper")
    piper_model = os.getenv("PIPER_MODEL")
    if not piper_model:
        candidatos = glob.glob(os.path.join(BASE_DIR, "piper", "*.onnx"))
        if candidatos:
            piper_model = candidatos[0]
    if piper_bin and piper_model and os.path.isfile(piper_model):
        return piper_bin, piper_model
    return None, None


def _lanzar_tts(texto: str) -> tuple[subprocess.Popen | None, str | None]:
    """Genera audio con Piper (si existe) o gTTS y devuelve (Popen, tmp_path)."""
    piper_bin, piper_model = _buscar_piper()
    if piper_bin and piper_model and shutil.which("aplay"):
        try:
            with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tmp:
                wav_path = tmp.name
            subprocess.run(
                [piper_bin, "--model", piper_model, "--output_file", wav_path],
                input=texto.encode("utf-8"),
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=15,
                check=True,
            )
            proc = subprocess.Popen(
                ["aplay", "-q", wav_path],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            return proc, wav_path
        except Exception as e:
            print(f"[Fallback gTTS tras error Piper: {e}]")

    try:
        tts = gTTS(texto, lang="es")
        with tempfile.NamedTemporaryFile(suffix=".mp3", delete=False) as tmp:
            mp3_path = tmp.name
        tts.save(mp3_path)
        proc = subprocess.Popen(
            ["mpg123", "-q", mp3_path],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        return proc, mp3_path
    except Exception as e:
        print(f"[Error TTS: {e}]")
        return None, None


def decir(texto: str) -> None:
    """Reproduce texto por voz, pagina la OLED y soporta interrupción (barge-in)."""
    texto = _limpiar_markdown(texto)
    if not texto:
        return

    with _speak_lock:
        estaba_reproduciendo = False
        try:
            if "estado=play" in mpc_status():
                estaba_reproduciendo = True
                mpc_command("pause", "")
        except Exception as e:
            print(f"[Error gestionando MPD: {e}]")

        paginas = _paginar_texto(texto, max_chars=72)
        page_idx = 0
        try:
            oled_show("info", paginas[0], 15.0)
        except Exception as e:
            print(f"[Error OLED: {e}]")

        proc, tmp_path = _lanzar_tts(texto)
        if proc is not None:
            seq_ini = gpio_event_seq()
            inicio = time.monotonic()
            ultimo_cambio = inicio
            ultimo_poll_gpio = inicio
            try:
                while proc.poll() is None:
                    ahora = time.monotonic()
                    if (ahora - inicio) > 35.0:
                        proc.terminate()
                        break

                    # Rotar páginas OLED si la respuesta es larga
                    if len(paginas) > 1 and (ahora - ultimo_cambio) >= 3.5:
                        page_idx = (page_idx + 1) % len(paginas)
                        oled_show("info", paginas[page_idx], 15.0)
                        ultimo_cambio = ahora

                    # Barge-in por teclado (Enter en consola interactiva)
                    if sys.stdin.isatty():
                        r, _, _ = select.select([sys.stdin], [], [], 0.0)
                        if r:
                            sys.stdin.readline()
                            proc.terminate()
                            print("[Voz interrumpida por teclado]")
                            break

                    # Barge-in por botón físico GPIO en la Raspberry Pi
                    if seq_ini >= 0 and (ahora - ultimo_poll_gpio) >= 0.45:
                        ultimo_poll_gpio = ahora
                        if gpio_event_seq() > seq_ini:
                            proc.terminate()
                            print("[Voz interrumpida por botón GPIO]")
                            break

                    time.sleep(0.15)
            finally:
                try:
                    proc.wait(timeout=1.0)
                except Exception:
                    proc.kill()
                if tmp_path:
                    try:
                        os.unlink(tmp_path)
                    except OSError:
                        pass

        try:
            oled_clear()
        except Exception as e:
            print(f"[Error limpiando OLED: {e}]")

        if estaba_reproduciendo:
            try:
                mpc_command("play", "")
            except Exception as e:
                print(f"[Error reanudando MPD: {e}]")


# ---------------------------------------------------------------------------
# Bucle principal (interactivo o daemon FIFO)
# ---------------------------------------------------------------------------

def _procesar_turno(chat, usuario: str) -> None:
    try:
        respuesta = chat.send_message(usuario)
        max_turns = 5
        for _ in range(max_turns):
            partes = respuesta.candidates[0].content.parts
            fn_responses = []
            texto_respuesta = ""

            for parte in partes:
                if hasattr(parte, "function_call") and parte.function_call:
                    fc = parte.function_call
                    nombre = fc.name
                    args = {k: v for k, v in fc.args.items()} if fc.args else {}
                    print(f"[Agente ejecuta: {nombre}({args})]")

                    if nombre in MAPA_COMPLETO:
                        resultado = MAPA_COMPLETO[nombre](**args)
                    else:
                        resultado = f"Herramienta desconocida: {nombre}"

                    fn_responses.append(
                        types.Part(
                            function_response=types.FunctionResponse(
                                name=nombre,
                                response={"resultado": resultado},
                            )
                        )
                    )
                elif hasattr(parte, "text") and parte.text:
                    texto_respuesta += parte.text

            if fn_responses:
                respuesta = chat.send_message(fn_responses)
            else:
                if texto_respuesta:
                    print(f"Pi: {texto_respuesta}\n")
                    with _memoria_lock:
                        _memoria["history"].append({"role": "user", "text": usuario})
                        _memoria["history"].append({"role": "model", "text": texto_respuesta})
                        _guardar_memoria(_memoria)
                    decir(texto_respuesta)
                break
    except Exception as e:
        print(f"Error: {e}\n")


def main(modo: str = "interactivo") -> None:
    chat = client.chats.create(
        model=MODELO,
        config=types.GenerateContentConfig(
            system_instruction=_construir_system_instruction(),
            tools=[types.Tool(function_declarations=HERRAMIENTAS)],
            tool_config=types.ToolConfig(
                function_calling_config=types.FunctionCallingConfig(mode="AUTO")
            ),
        ),
    )

    if modo == "daemon" or not sys.stdin.isatty():
        if os.path.exists(AGENTE_FIFO):
            try:
                os.unlink(AGENTE_FIFO)
            except OSError:
                pass
        os.mkfifo(AGENTE_FIFO, 0o600)
        print(f"Agente en modo daemon escuchando en {AGENTE_FIFO}")
        try:
            while True:
                with open(AGENTE_FIFO, "r", encoding="utf-8") as fifo:
                    for linea in fifo:
                        usuario = linea.strip()
                        if not usuario:
                            continue
                        if usuario.lower() in {"salir", "exit", "quit"}:
                            return
                        _procesar_turno(chat, usuario)
        except KeyboardInterrupt:
            print("\nDaemon detenido.")
        finally:
            try:
                os.unlink(AGENTE_FIFO)
            except OSError:
                pass
        return

    print("Agente inteligente listo. Escribe 'salir' para terminar (Enter mientras habla interrumpe).\n")
    while True:
        try:
            usuario = input("Tú: ")
        except (EOFError, KeyboardInterrupt):
            print("\nAdios.")
            break
        if usuario.strip().lower() in {"salir", "exit", "quit"}:
            print("Adios.")
            break
        if not usuario.strip():
            continue
        _procesar_turno(chat, usuario)


if __name__ == "__main__":
    arg = sys.argv[1] if len(sys.argv) > 1 else "interactivo"
    modo_sel = "daemon" if arg in {"--daemon", "daemon", "puente"} else "interactivo"
    main(modo_sel)
