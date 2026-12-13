#!/bin/bash
# Recompila e instala ms912x con DKMS y recarga el módulo sin reiniciar.
# Uso: sudo tools/recargar.sh [--pruebas]
#   --pruebas: deja /sys/module/ms912x/parameters/* escribibles por el usuario
#              (hasta la próxima recarga) para medir sin sudo.
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
KVER="${KVER:-$(uname -r)}"
DST=/usr/src/ms912x-0.5.0
cp "$SRC"/{Makefile,dkms.conf,*.c,*.h} "$DST"/
dkms build ms912x/0.5.0 -k "$KVER" --force
dkms install ms912x/0.5.0 -k "$KVER" --force
# Desconexión lógica del adaptador (equivale a desenchufarlo)
DEV=$(grep -l 534d /sys/bus/usb/devices/*/idVendor 2>/dev/null | head -1 | xargs -r dirname)
[ -n "$DEV" ] && echo 0 > "$DEV/authorized"
for i in $(seq 20); do modprobe -r ms912x 2>/dev/null && break; sleep 0.5; done
if lsmod | grep -q '^ms912x'; then echo "ms912x sigue en uso: desenchufa el adaptador"; [ -n "$DEV" ] && echo 1 > "$DEV/authorized"; exit 1; fi
modprobe ms912x
[ -n "$DEV" ] && echo 1 > "$DEV/authorized"
[ "$1" = --pruebas ] && chmod 666 /sys/module/ms912x/parameters/*
sleep 3
dmesg | grep -i ms912x | tail -5
echo "Listo: $(modinfo -F version ms912x) srcversion $(cat /sys/module/ms912x/srcversion)"
