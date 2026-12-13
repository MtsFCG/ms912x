#!/usr/bin/env python3
"""Mide el driver ms912x leyendo /sys/bus/usb/devices/*/ms912x_stats.
Uso: tools/medir.py [segundos] [etiqueta]"""
import glob, sys, time

def leer():
    f = glob.glob('/sys/bus/usb/devices/*/ms912x_stats')
    if not f:
        sys.exit('no hay ms912x_stats (¿driver nuevo cargado?)')
    return {k: int(v) for k, v in (l.split() for l in open(f[0]))}

seg = float(sys.argv[1]) if len(sys.argv) > 1 else 10
tag = sys.argv[2] if len(sys.argv) > 2 else ''
a = leer(); time.sleep(seg); b = leer()
d = {k: b[k] - a[k] for k in a}
t = d['time_ns'] / 1e9
tr = max(d['transfers'], 1)
c = max(d['commits'], 1)
print(f"{tag:>24} | {t:5.1f}s | commits/s {d['commits']/t:5.1f} (sin cambio {d['nochange']/t:4.1f})"
      f" | envíos/s {d['transfers']/t:5.1f} | bloques/envío {d['blocks']/tr:4.2f}"
      f" | KB/envío {d['bytes']/tr/1024:7.1f} | MB/s {d['bytes']/t/1e6:5.2f}"
      f" | USB ocupado {d['usb_ns']/d['time_ns']*100:5.1f}%"
      f" | MB/s en USB {d['bytes']/max(d['usb_ns'],1)*1e3:5.1f}"
      f" | ms/envío {d['usb_ns']/tr/1e6:6.1f} | latencia {d['lat_ns']/tr/1e6:6.1f} ms"
      f" | conv {d['conv_ns']/tr/1e6:5.2f} ms/envío | diff {d['diff_ns']/max(d['commits'],1)/1e6:5.2f} ms/commit"
      + (f" | acceso {d['access_ns']/c/1e6:5.2f} lock {d['lock_ns']/c/1e6:5.2f} lectura {d['read_ns']/c/1e6:5.2f} ms/commit" if 'read_ns' in d else '')
      + f" | errores {d['errors']} | máx USB {b['usb_max_ns']/1e6:.0f} ms")
