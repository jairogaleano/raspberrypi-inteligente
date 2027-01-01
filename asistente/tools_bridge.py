"""
Herramientas que se comunican con el cuerpo C de raspberrypi-inteligente
a través del socket UNIX JSON en /tmp/raspberrypi-inteligente.sock.

Cada herramienta envía un comando JSON y espera una respuesta JSON.
Si el socket no está disponible, devuelve un error descriptivo.
"""
import json
import socket
import os

BRIDGE_SOCKET = "/tmp/raspberrypi-inteligente.sock"
SOCKET_TIMEOUT = 5.0


def _send_cmd(cmd: dict) -> dict:
    """Envía un comando al bridge y devuelve la respuesta parseada."""
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
            s.settimeout(SOCKET_TIMEOUT)
            s.connect(BRIDGE_SOCKET)
            s.sendall((json.dumps(cmd) + "\n").encode("utf-8"))
            data = b""
            while True:
                chunk = s.recv(4096)
                if not chunk:
                    break
                data += chunk
                if b"\n" in data:
                    break
    except FileNotFoundError:
        return {"ok": False, "error": "bridge socket no disponible (¿está el cuerpo C ejecutándose?)"}
    except socket.timeout:
        return {"ok": False, "error": "timeout comunicando con el bridge"}
    except ConnectionRefusedError:
        return {"ok": False, "error": "conexión rechazada por el bridge"}

    try:
        texto = data.decode("utf-8").strip()
        if not texto:
            return {"ok": False, "error": "respuesta vacía del bridge"}
        return json.loads(texto)
    except json.JSONDecodeError:
        return {"ok": False, "error": f"respuesta no válida del bridge: {texto[:100]}"}


def mpc_command(action: str, valor: str = "") -> str:
    """Controla MPD a través del cuerpo C."""
    # Mapa de acciones Gemini -> comandos del cuerpo C (bridge.c)
    action_map = {
        "play": "mpc_play",
        "pause": "mpc_pause",
        "stop": "mpc_stop",
        "next": "mpc_next",
        "prev": "mpc_prev",
        "volume": "mpc_setvol",
        "status": "mpc_status",
        "clear_add_url": "mpc_clear_add_url",
        "findadd_artist": "mpc_findadd_artist",
        "add_random_library": "mpc_add_random_library",
    }
    cmd_name = action_map.get(action)
    if not cmd_name:
        return f"Error: acción MPD desconocida '{action}'"
    cmd = {"cmd": cmd_name}
    if action == "volume" and valor:
        cmd["arg1"] = valor
    elif action == "clear_add_url" and valor:
        cmd["arg1"] = valor
    elif action == "findadd_artist" and valor:
        cmd["arg1"] = valor
    resp = _send_cmd(cmd)
    if not resp.get("ok"):
        return f"Error bridge MPD: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "ok")


def mpc_status() -> str:
    """Devuelve el estado actual de MPD."""
    resp = _send_cmd({"cmd": "mpc_status"})
    if not resp.get("ok"):
        return f"Error bridge MPD status: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "sin estado")


def mpc_add_random_library() -> str:
    """Añade toda la biblioteca aleatoriamente a MPD."""
    resp = _send_cmd({"cmd": "mpc_add_random_library"})
    if not resp.get("ok"):
        return f"Error bridge random library: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "ok")


def mpc_resume_if_paused() -> str:
    """Reanuda MPD si él mismo se puso en pausa."""
    resp = _send_cmd({"cmd": "mpc_resume_if_paused"})
    if not resp.get("ok"):
        return f"Error bridge resume: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "ok")


def mpc_search_play(query: str) -> str:
    """Busca canciones por título/artista/álbum y reproduce."""
    resp = _send_cmd({"cmd": "mpc_search_play", "arg1": query})
    if not resp.get("ok"):
        return f"Error bridge search_play: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "ok")


def mpc_queue() -> str:
    """Lista las primeras canciones de la cola actual de MPD."""
    resp = _send_cmd({"cmd": "mpc_queue"})
    if not resp.get("ok"):
        return f"Error bridge queue: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "cola vacía")


def gpio_event_seq() -> int:
    """Devuelve el contador incremental de pulsaciones GPIO (para barge-in)."""
    resp = _send_cmd({"cmd": "gpio_event_seq"})
    if not resp.get("ok"):
        return -1
    try:
        return int(resp.get("resultado", "-1"))
    except ValueError:
        return -1


def temp_cpu() -> str:
    """Lee la temperatura de la CPU."""
    resp = _send_cmd({"cmd": "temp_cpu"})
    if not resp.get("ok"):
        return f"Error bridge temperatura: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "desconocida")


def gpio_read(pin: int) -> str:
    """Lee el estado de un pin GPIO."""
    resp = _send_cmd({"cmd": "gpio_read", "arg1": str(pin)})
    if not resp.get("ok"):
        return f"Error bridge GPIO: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "desconocido")


def oled_show(tipo: str, texto: str, duracion: float = 3.0) -> str:
    """Muestra un mensaje en la OLED a través del cuerpo C."""
    resp = _send_cmd({
        "cmd": "oled_show",
        "arg1": texto,
        "arg2": str(duracion),
    })
    if not resp.get("ok"):
        return f"Error bridge OLED: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "ok")


def oled_clear() -> str:
    """Limpia el override de la OLED para volver al ciclo normal de páginas."""
    resp = _send_cmd({
        "cmd": "oled_clear",
    })
    if not resp.get("ok"):
        return f"Error bridge OLED clear: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "ok")


def systemctl_action(service: str, action: str) -> str:
    """Gestiona servicios systemd (vía bridge, si está implementado)."""
    resp = _send_cmd({
        "cmd": "systemctl",
        "arg1": service,
        "arg2": action,
    })
    if not resp.get("ok"):
        return f"Error bridge systemctl: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "ok")


def shell_cmd(cmd: str) -> str:
    """Ejecuta un comando de solo lectura seguro."""
    resp = _send_cmd({
        "cmd": "shell",
        "arg1": cmd,
    })
    if not resp.get("ok"):
        return f"Error bridge shell: {resp.get('error', 'desconocido')}"
    return resp.get("resultado", "")


# Mapa de herramientas para el asistente (clave = nombre de función Gemini)
MAPA_HERRAMIENTAS = {
    "mpc_command": mpc_command,
    "mpc_status": mpc_status,
    "mpc_add_random_library": mpc_add_random_library,
    "mpc_resume_if_paused": mpc_resume_if_paused,
    "mpc_search_play": mpc_search_play,
    "mpc_queue": mpc_queue,
    "temp_cpu": temp_cpu,
    "gpio_read": gpio_read,
    "oled_show": oled_show,
    "oled_clear": oled_clear,
    "systemctl_action": systemctl_action,
    "shell_cmd": shell_cmd,
}
