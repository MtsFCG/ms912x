# Protocolo según el código del fabricante

Fuente: `MS91xx_Linux_Drm_SourceCode_V3.0.2.7.zip` (GPLv2, MacroSilicon,
diciembre 2024), enlazado en rhgndf/ms912x#27; copia en
https://web.archive.org/web/20250221115408/http://www.macrosilicon.com:9080/download/USBDisplay/Linux/SourceCode/MS91xx_Linux_Drm_SourceCode_V3.0.2.7.zip
Es para el MS9132 (345f:9132), pero los comandos coinciden con los que este
driver envía al 534d:6021.

## Comandos de video (HID SET_REPORT, 8 bytes: `0xA6`, subcomando, 6 datos)

Lo que el driver llama `ms912x_write_6_bytes(addr, data)`.

| Sub | Nombre | Datos | Uso en este driver |
|---|---|---|---|
| 0x00 | TRIGGER_FRAME | índice, retardo | no se usa |
| 0x01 | UPDATE_IN_INFO | ancho16, alto16, color, byte_sel | "resolution": ancho, alto, `0x2200` |
| 0x02 | UPDATE_OUT_INFO | vic, color, ancho16, alto16 | "mode": `0x8100` = vic 0x81, color 0 |
| 0x03 | SET_TRANS_MODE | modo, parámetros | se envía 3 = MANUAL_BLOCK |
| 0x04 | TRANSFER | habilitar | 0 antes de configurar, 1 después |
| 0x05 | VIDEO_ENABLE | habilitar | 1 |
| 0x07 | POWER | encendido | power on/off |

`color` = `(salida << 4) | entrada` con 0 RGB565, 1 RGB888, 2 YUV422,
3 YUV444. Por eso `0x2200` es YUV422 de entrada y salida y `0x1100` RGB888.
No hay formato de menos de 2 bytes por píxel ni compresión.

Modos de transferencia: 0 FRAME, 1 FIX_BLOCK_MN, 2 FIX_BLOCK_WH,
3 MANUAL_BLOCK, 4 BYPASS_FRAME, 5 BYPASS_MANUAL_BLOCK.

El tamaño de entrada y el de salida se programan por separado, pero el chip
**no escala**: con entrada 640x360 y salida 1280x720 la imagen sale repetida
(probado 2026-12-13).

## Registros (lectura con `0xB5`)

| Registro | Significado |
|---|---|
| 0x30 | tipo de SDRAM |
| 0x31 | puerto de video (HDMI/VGA) |
| 0x32 | HPD (monitor conectado) |
| 0xC000+ | EDID |
| 0xD003 | FRAME_SWITCH (doble buffer) |
| 0xF000 | ID de chip MS9120 (0xFF00 en MS9132) |
| 0xFB07 | HDMI TX mute (bit 1: video) |

## Envío de imagen (bulk OUT, endpoint 4)

Cabecera `ff 00`, x/16 (u8), y (be16), ancho/16 (u8), alto (be16); luego los
píxeles UYVY; fin `ff c0 00 00 00 00 00 00`.
Medido: un solo bloque por envío. Dos bloques seguidos rompen la imagen; un
`ff c0` después de cada bloque funciona pero frena el chip. Cada envío va al
buffer contrario del doble buffer: hay que reenviar también la zona del envío
anterior.
