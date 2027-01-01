# Makefile del proyecto multimedia unificado (C) — Raspberry Pi 3B
# Compila los módulos en src/ y los enlaza en un único binario.

CC      := gcc

# Avisos + hardening (PIE, stack protector, FORTIFY, RELRO/BIND_NOW).
CFLAGS  := -std=c11 -O2 -Wall -Wextra -Wformat=2 -Wshadow \
           -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS := -pie -Wl,-z,relro,-z,now

# FreeType por pkg-config, con fallback por si no está instalado.
FT_CFLAGS := $(shell pkg-config --cflags freetype2 2>/dev/null || echo "-I/usr/include/freetype2")
FT_LIBS   := $(shell pkg-config --libs freetype2 2>/dev/null || echo "-lfreetype")
LDLIBS    := $(FT_LIBS) -lpthread -lm -lrt

# Directorio de fuentes.
SRCDIR := src

# Todos los módulos .c de src/ (main.c es el punto de entrada).
SRCS := $(wildcard $(SRCDIR)/*.c)
OBJS := $(SRCS:$(SRCDIR)/%.c=$(SRCDIR)/%.o)

TARGET  := multimedia
PREFIX  ?= /home/plex/Documentos/multimedia
UNITDIR ?= /etc/systemd/system
# Usuario/grupo para la unit: si se ejecuta con sudo, usa SUDO_USER (el
# usuario original); si no, el usuario que ejecuta make.
SERVICE_USER ?= $(if $(SUDO_USER),$(SUDO_USER),$(shell id -un))

all: $(TARGET)

$(TARGET): $(OBJS) Makefile
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS) $(LDLIBS)

$(SRCDIR)/%.o: $(SRCDIR)/%.c Makefile
	$(CC) $(CFLAGS) $(FT_CFLAGS) -c -o $@ $<

# Instala binario + configuración (los sonidos se generan con gen_sounds.py).
# Si PREFIX es el directorio del proyecto, origen y destino coinciden y se salta
# la copia (el binario/config ya están ahí tras `make`).
# Todos los archivos instalados quedan propiedad de SERVICE_USER para que
# plex (o quien ejecute el servicio) pueda escribir en ellos (p. ej. sounds/).
install: $(TARGET)
	install -d -o $(SERVICE_USER) -g $(SERVICE_USER) $(DESTDIR)$(PREFIX)/sounds
	@src_real=$$(realpath $(TARGET)); \
	 dst_real=$$(realpath $(DESTDIR)$(PREFIX)/$(TARGET) 2>/dev/null || echo ""); \
	 if [ "$$src_real" != "$$dst_real" ]; then \
	     install -m 755 -o $(SERVICE_USER) -g $(SERVICE_USER) $(TARGET) $(DESTDIR)$(PREFIX)/$(TARGET); \
	 fi
	@src_real=$$(realpath config.yaml); \
	 dst_real=$$(realpath $(DESTDIR)$(PREFIX)/config.yaml 2>/dev/null || echo ""); \
	 if [ "$$src_real" != "$$dst_real" ]; then \
	     install -m 644 -o $(SERVICE_USER) -g $(SERVICE_USER) config.yaml $(DESTDIR)$(PREFIX)/config.yaml; \
	 fi

# Instala la unit de systemd (requiere root). Genera raspberrypi-inteligente.service a partir de
# multimedia.service.in sustituyendo @PREFIX@, @USER@ y @GROUP@ por los valores reales.
install-service: multimedia.service.in
	sed -e 's|@PREFIX@|$(PREFIX)|g' \
	    -e 's|@USER@|$(SERVICE_USER)|g' \
	    -e 's|@GROUP@|$(SERVICE_USER)|g' \
	    $< | install -m 644 -o root -g root /dev/stdin $(DESTDIR)$(UNITDIR)/raspberrypi-inteligente.service
	systemctl daemon-reload

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all install install-service clean
