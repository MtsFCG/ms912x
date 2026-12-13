# ms912x driver for Linux

Linux kernel driver for MacroSilicon USB to VGA/HDMI adapter.

There are two variants:
 - VID/PID is 534d:6021. Device is USB 2
 - VID/PID is 345f:9132. Device is USB 3

For kernel 6.1 checkout branch kernel-6.1

TODOs:

- Detect connector type (VGA, HDMI, etc...)
- More resolutions
- Error handling
- ~~Is RGB to YUV conversion needed?~~ The chip takes RGB565, RGB888, YUV422 or YUV444; YUV422 (2 bytes/pixel) is the lightest. See `re_notes/protocolo_fabricante.md`.

## Development 

Driver is written by analyzing wireshark captures of the device.

## Rendimiento

El límite es el USB 2.0 (~30 MB/s): ~7,5 cuadros/s a pantalla completa en
1080p y ~15 en 720p. Qué se probó, mediciones y cómo medir: `docs/RENDIMIENTO.md`.

Herramientas en `tools/`:
- `sudo tools/recargar.sh` recompila con DKMS y recarga el driver sin desenchufar.
- `tools/medir.py` mide envíos, MB/s, latencia y costo de CPU (sin root).
- `tools/bench_conversion.sh` verifica y mide la conversión AVX2.

## DKMS

Run `sudo dkms install .`

