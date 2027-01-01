"""
Agente inteligente híbrido para Raspberry Pi 3B.
Cerebro: Gemini (nube). Cuerpo: raspberrypi-inteligente (C, socket UNIX).

Funciona en dos modos:
  - interactivo: lee de stdin (para pruebas desde consola)
  - puente:    se conecta al socket UNIX del cuerpo C para ejecutar acciones

Requiere GEMINI_API_KEY en el entorno o en .env
"""
import os
import re
import sys
import json
import subprocess
import tempfile
from dotenv import load_dotenv
from google import genai
from google.genai import types
from gtts import gTTS

# Importar herramientas del bridge
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tools_bridge import MAPA_HERRAMIENTAS

load_dotenv()

API_KEY = os.getenv("GEMINI_API_KEY")
if not API_KEY:
    print("Falta GEMINI_API_KEY. Ponla en el archivo .env o exportala.")
    sys.exit(1)

client = genai.Client(api_key=API_KEY)

MODELO = "gemini-3.5-flash-lite"

# Declaración de herramientas para Gemini (function calling)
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
        description="Gestiona un servicio systemd (start, stop, restart, status, enable, disable).",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "service": types.Schema(type=types.Type.STRING, description="Nombre del servicio systemd"),
                "action": types.Schema(type=types.Type.STRING, description="Acción: start, stop, restart, status, enable, disable"),
            },
            required=["service", "action"],
        ),
    ),
    types.FunctionDeclaration(
        name="shell_cmd",
        description="Ejecuta un comando de diagnóstico de solo lectura permitido (uptime, df -h, free -h, uname -a, vcgencmd measure_temp, ip addr, mpc status) y devuelve su salida.",
        parameters=types.Schema(
            type=types.Type.OBJECT,
            properties={
                "cmd": types.Schema(type=types.Type.STRING, description="Comando permitido a ejecutar"),
            },
            required=["cmd"],
        ),
    ),
]

SYSTEM_INSTRUCTION = (
    "Eres un asistente inteligente instalado en una Raspberry Pi 3B. "
    "Puedes controlar realmente el equipo a través del cuerpo C: "
    "reproducir música/radio con MPD, buscar y reproducir canciones de la "
    "biblioteca musical local, gestionar servicios systemd, leer la "
    "temperatura de la CPU, leer pines GPIO, y mostrar mensajes en la OLED. "
    "Responde siempre en español, de forma clara y breve, en texto plano "
    "sin formato Markdown (no uses asteriscos, negritas, cursivas, "
    "comillas invertidas ni viñetas), ya que tus respuestas se leen en voz alta "
    "y se muestran en una pantalla OLED pequeña. "
    "Cuando el usuario pida algo que implique una acción en la Pi, usa la "
    "herramienta adecuada y reporta el resultado. No inventes acciones que "
    "no hayas ejecutado."
)


def _limpiar_markdown(texto: str) -> str:
    """Elimina símbolos de Markdown para evitar que gTTS los lea en voz alta."""
    texto = re.sub(r"[`*_~]+", "", texto)
    texto = re.sub(r"^\s{0,3}#{1,6}\s+", "", texto, flags=re.MULTILINE)
    return re.sub(r"\s+", " ", texto).strip()


def decir(texto: str) -> None:
    """Reproduce texto por voz (gTTS + mpg123) y lo muestra en la OLED.
    Pausa MPD antes de hablar y lo reanuda después si estaba reproduciendo.
    La OLED se muestra sincronizada exactamente con el tiempo de voz."""
    texto = _limpiar_markdown(texto)
    if not texto:
        return

    # 1. Consultar estado de MPD y pausar si está reproduciendo
    estaba_reproduciendo = False
    try:
        from tools_bridge import mpc_status, mpc_command
        estado = mpc_status()
        if "estado=play" in estado:
            estaba_reproduciendo = True
            mpc_command("pause", "")
            print("[MPD pausado para hablar]")
    except Exception as e:
        print(f"[Error gestionando MPD: {e}]")

    # 2. Mostrar en OLED (duración larga como seguridad; se limpia justo después del MP3)
    try:
        from tools_bridge import oled_show, oled_clear
        oled_show("info", texto, 60.0)
    except Exception as e:
        print(f"[Error OLED: {e}]")

    # 3. Generar MP3 temporal con gTTS (español) y reproducirlo con mpg123 (bloqueante)
    try:
        tts = gTTS(texto, lang="es")
        with tempfile.NamedTemporaryFile(suffix=".mp3", delete=False) as tmp:
            tmp_path = tmp.name
        tts.save(tmp_path)
        subprocess.run(
            ["mpg123", "-q", tmp_path],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=30,
        )
        try:
            os.unlink(tmp_path)
        except OSError:
            pass
    except Exception as e:
        print(f"[Error TTS: {e}]")

    # 4. Limpiar override de OLED inmediatamente después de terminar la voz
    try:
        from tools_bridge import oled_clear
        oled_clear()
        print("[OLED override limpiado, vuelve al ciclo normal]")
    except Exception as e:
        print(f"[Error limpiando OLED: {e}]")

    # 5. Reanudar MPD si estaba reproduciendo antes de hablar
    if estaba_reproduciendo:
        try:
            from tools_bridge import mpc_command
            mpc_command("play", "")
            print("[MPD reanudado después de hablar]")
        except Exception as e:
            print(f"[Error reanudando MPD: {e}]")


def main(modo: str = "interactivo"):
    chat = client.chats.create(
        model=MODELO,
        config=types.GenerateContentConfig(
            system_instruction=SYSTEM_INSTRUCTION,
            tools=[types.Tool(function_declarations=HERRAMIENTAS)],
            tool_config=types.ToolConfig(
                function_calling_config=types.FunctionCallingConfig(mode="AUTO")
            ),
        ),
    )

    if modo == "interactivo":
        print("Agente inteligente listo. Escribe 'salir' para terminar.\n")

    while True:
        try:
            if modo == "interactivo":
                usuario = input("Tú: ")
            else:
                # En modo puente, leer una línea del socket o stdin
                # Por ahora, modo interactivo por defecto
                usuario = input("Tú: ")
        except (EOFError, KeyboardInterrupt):
            print("\nAdios.")
            break
        if usuario.strip().lower() in {"salir", "exit", "quit"}:
            print("Adios.")
            break
        if not usuario.strip():
            continue

        try:
            respuesta = chat.send_message(usuario)

            # Procesar llamadas a herramientas en cadena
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

                        if nombre in MAPA_HERRAMIENTAS:
                            resultado = MAPA_HERRAMIENTAS[nombre](**args)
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
                        decir(texto_respuesta)
                    break

        except Exception as e:
            print(f"Error: {e}\n")


if __name__ == "__main__":
    modo = sys.argv[1] if len(sys.argv) > 1 else "interactivo"
    main(modo)
