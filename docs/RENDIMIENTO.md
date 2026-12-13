# Rendimiento del ms912x: qué se probó y qué se midió

Adaptador MacroSilicon 534d:6021 (USB 2.0 → HDMI), kernel 7.3.7, KDE Plasma 6
Wayland (KWin 6.8). Pruebas del 2026-12-13 en la pantalla real, con las
estadísticas del propio driver (`tools/medir.py`). Antes se había validado el
ancho de banda con usbmon (~31 MB/s).

## Resumen

El límite es el USB 2.0: el adaptador recibe 29–32 MB/s. Un cuadro completo
UYVY pesa 4,05 MB en 1080p (≈128–133 ms, **~7,5 cuadros/s**) y 1,8 MB en 720p
(≈63 ms, **~15 cuadros/s**). Para video a pantalla completa ningún cambio de
software supera eso; lo único que sube la tasa es bajar la resolución (por eso
se usa 1280x720).

Lo que sí se ganó:

- **Latencia 4× menor** para la misma tasa: un solo búfer en vuelo en vez de 4.
- **El compositor nunca espera al USB**: antes un commit esperaba hasta 20 ms
  por un búfer libre y, si no lo había, el cuadro se perdía.
- **Menos CPU**: conversión AVX2 3× más rápida y diff más barato cuando la zona
  ya está pendiente de envío.

## Resultados

| Idea | Medición | Decisión |
|---|---|---|
| Formato más liviano que UYVY | El código GPL del fabricante solo define RGB565, RGB888, YUV422 y YUV444 (≥ 2 B/px), sin compresión. El propio fabricante convierte NV12 a 4:2:2 en CPU | No existe |
| Escalador del chip (entrada 640x360, salida 1280x720) | El USB lo acepta (30 cps, 13 ms), pero en pantalla la imagen sale repetida en cuatro y rota | El chip no escala |
| Búferes en vuelo 4 → 2 → 1 | 1080p: 7,5 cps en todos los casos; latencia 525 / — / 128 ms. 720p: 15 cps; 263 / 129 / 63 ms | **1 búfer** |
| Varios bloques (cabecera+datos) seguidos en un envío | Rectángulos rotos con líneas diagonales | Descartado |
| Cada bloque con su propio fin `ffc0` en el envío | Sin roturas aparentes, pero el chip se frena tras cada fin: 29 → 24 MB/s, picos de 132 ms | Descartado |
| No reenviar la zona del cuadro anterior | Ahorra 5–25 % de bytes, pero el marco del navegador parpadea: el chip tiene doble buffer y cada envío va al buffer contrario | Se mantiene el reenvío (`merge_prev=1`) |
| Diff con tolerancia (ignorar diferencias chicas) | Con un video comprimido casi estático, el 85 % de los píxeles cambia entre cuadros; recién con error ≥16/255 por canal (visible) baja a 16 % de bloques | Descartado |
| Conversión AVX2 con croma vectorizado | Salida idéntica bit a bit; 4,6–6,2 → 1,9 ms por cuadro 1080p (espacio de usuario) | **Adoptada** |
| Diff: solo copiar si la zona ya está pendiente | 6,1 → 4,5 ms por commit con video en 720p | **Adoptado** |
| Leer el framebuffer con `drm_memcpy_from_wc` (memoria write-combined) | Diff 5,3–5,9 → 5,0–5,2 ms: la lectura solo cuesta 0,8 ms por commit; el buffer de KWin no es write-combined aquí | Se deja (no daña y sirve con otras GPU); parámetro `wc_read` |
| Comparar de a 8 bytes en vez de `memcmp` | El `memcmp` del kernel en x86-64 es un bucle byte a byte. Diff 5,3–6,4 → **2,1 ms** por commit con video 720p | **Adoptado** |
| Envío desde un worker con la copia sombra | Commits sin espera, nunca se pierde el último cuadro | **Adoptado** |

Uso de CPU con video 720p: ~22 % de un núcleo → **~13 %** tras comparar de a
8 bytes (diff 2,1 ms × 30 commits/s + conversión 3,6 ms × 19 envíos/s). Con
el gobernador `powersave` la CPU corre a ~1 GHz, por eso la conversión en el
kernel tarda el doble que en la prueba aislada.

Costo de CPU dentro del kernel antes de ese cambio: conversión ~3,5 ms por
cuadro 720p y ~7,5 ms por cuadro 1080p; diff 1–13 ms por commit según cuánto
cambie (13 ms = video 1080p donde cambia todo). Frente a los 63–133 ms del USB
no es el cuello de botella.

## Cómo funciona ahora el envío

1. `pipe_update` (commit del compositor) compara el área dañada contra la copia
   sombra (`last_frame`), copia lo que cambió y lo anota en la lista `dirty`.
   No toca el USB.
2. `ms912x_conv_work` (worker): si el búfer de envío está libre, une `dirty` con
   la zona enviada la vez anterior (doble buffer del chip), convierte esa caja
   desde la sombra a UYVY y la encola en la cola ordenada `ms912x->wq`.
3. Al terminar la transferencia se vuelve a lanzar el worker por si cambió algo
   entretanto: siempre se envía el estado más nuevo.

## Parámetros (`/sys/module/ms912x/parameters`)

| Parámetro | Por defecto | Qué hace |
|---|---|---|
| `nbufs` | 1 | Búferes en vuelo (1–4). Más búferes no aumentan la tasa, solo el retraso |
| `merge_prev` | 1 | Reenvía la zona del envío anterior. En 0 parpadean zonas que cambian poco |
| `gap` | 16 | Distancia (px) para juntar zonas cambiadas cercanas |
| `wc_read` | 1 | Leer el framebuffer con `drm_memcpy_from_wc` |

## Medir

```bash
tools/medir.py 10 etiqueta      # sin root: lee /sys/bus/usb/devices/*/ms912x_stats
```

Muestra commits/s, envíos/s, KB por envío, MB/s, % de tiempo con el USB ocupado,
MB/s efectivos del USB, latencia (cuadro convertido → transferido), costo de
conversión y de diff (desglosado en acceso al buffer, espera del lock y
lectura), errores y la transferencia más lenta.

Para probar parámetros sin sudo en cada cambio:
`sudo tools/recargar.sh --pruebas` los deja escribibles hasta la próxima recarga.

Para medir la conversión en espacio de usuario: `tools/bench_conversion.sh`.

## Recargar el driver tras cambiar el código

```bash
sudo tools/recargar.sh
```

Copia las fuentes a `/usr/src/ms912x-0.5.0`, recompila e instala con DKMS
(`dkms install --force` solo no recompila) y recarga el módulo desconectando el
adaptador por software (`authorized` 0/1), sin desenchufarlo. Si el módulo
sigue en uso avisa para desenchufarlo a mano. Tras reconectar, KWin puede
volver la pantalla a 1080p:
`kscreen-doctor output.HDMI-A-2.mode.1280x720@60`.

## Ideas no probadas

- Modos de transferencia `FIX_BLOCK_*` y `BYPASS_*` del chip (ver
  `re_notes/protocolo_fabricante.md`); ninguno reduce bytes por píxel.
- Usar `TRIGGER_FRAME` para controlar el doble buffer a mano en vez de reenviar
  la zona anterior: podría ahorrar ese 5–25 %, pero el modo `MANUAL_BLOCK`
  que usa el driver parece cambiar de buffer solo con cada fin `ffc0`.
