#!/bin/bash
# Instalación de raspberrypi-inteligente en la Raspberry Pi 3B
# Ejecutar como root: sudo bash instalar.sh

set -euo pipefail

PROJECT_DIR="/home/plex/Documentos/raspberrypi-inteligente"
USER="plex"

echo "=== Instalando dependencias del sistema ==="
apt-get update
apt-get install -y build-essential libfreetype-dev pkg-config mpg123 python3 python3-venv python3-pip

echo "=== Instalando dependencias Python ==="
sudo -u "$USER" python3 -m venv "$PROJECT_DIR/asistente/venv" 2>/dev/null || true
sudo -u "$USER" "$PROJECT_DIR/asistente/venv/bin/pip" install --upgrade pip
sudo -u "$USER" "$PROJECT_DIR/asistente/venv/bin/pip" install python-dotenv google-genai gTTS yt-dlp

echo "=== Compilando cuerpo C ==="
make -C "$PROJECT_DIR" clean
make -C "$PROJECT_DIR"

echo "=== Instalando binario y configuración ==="
make -C "$PROJECT_DIR" install PREFIX="$PROJECT_DIR"

echo "=== Instalando servicio systemd ==="
make -C "$PROJECT_DIR" install-service \
    PREFIX="$PROJECT_DIR" \
    UNITDIR=/etc/systemd/system \
    SERVICE_USER="$USER"

systemctl daemon-reload
systemctl enable raspberrypi-inteligente.service
systemctl start raspberrypi-inteligente.service

echo "=== Estado del servicio ==="
systemctl status raspberrypi-inteligente.service --no-pager

echo ""
echo "=== Instalación completa ==="
echo "El cuerpo C está ejecutándose y expone el bridge en:"
echo "  /tmp/raspberrypi-inteligente.sock"
echo ""
echo "Para usar el asistente Python (IA):"
echo "  cd $PROJECT_DIR/asistente"
echo "  source venv/bin/activate"
echo "  cp .env.example .env  # y rellena GEMINI_API_KEY"
echo "  python3 agente.py"
