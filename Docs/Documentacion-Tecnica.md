# VisionEngineMT — documentacion tecnica

> **Este no es el documento de uso.** Para usar la libreria o la app, esta la
> guia simple en la raiz: `..\README.md`. Ac vive el archivo tecnico: medidas,
> banco de regresion, hashes de cada build e historial de reformas. Paso aca
> el 2026-10-12, cuando la documentacion se separo en dos.

Demo AUTÓNOMO de captura y lectura de códigos de barras / QR por webcam.
propios `Source\`, `Include\` y `Lib\`.

## Qué hace

- Ventana HMG con preview de la cámara embebido (los frames YUY2 de
  Media Foundation se convierten a RGB y se pintan con `StretchDIBits`
  sobre el handle de un control `IMAGE`).
- Decodificación en un thread propio con **ZXing-cpp 3.x** sobre el
  buffer de luminancia (Y8): la máscara de formatos la fija
  `MakeReaderOptions()` en `Source\VisionEngineMT.cpp` (QRCode +
  MicroQR/RMQR, DataMatrix, Aztec, PDF417/MicroPDF417, EAN-13,
  Code 128; `tryHarder` y `tryRotate`).
- Un código sólo se da por bueno tras 3 lecturas iguales; suena un beep
  y se dibuja un recuadro verde (TTL de 10 frames) sobre el símbolo.
- Grid con tipo / código / hora, snapshot BMP del último frame, checkbox
  de debug (guarda `debug_frame.bmp` cada segundo) y log en `vision.log`.

## Arquitectura

```
VisionEngineMT.Prg   (Harbour/HMG, UI + timer de 100 ms que consulta VISION_HASNEWQR)
        |  HB_FUNC
VisionBridgeMT.cpp   (puente: VISION_* -> Vision_*)
        |  C API
VisionEngineMT.cpp   (motor: Media Foundation + GDI + ZXing, 2 threads)
```

Hilos del motor:
- `FrameThread`: `ReadSample` -> extrae Y al doble buffer (A/B) y pinta
  el preview RGB con el overlay.
- `DecodeThread`: `ReadBarcodes()` de ZXing sobre el frame Y8 consumido;
  confirmación de 3 lecturas, beep, y publicación de código/tipo/box.

## API del puente (HB_FUNC)

| Función | Devuelve / hace |
|---|---|
| `VISION_COUNTDEVICES()` | cantidad de cámaras |
| `VISION_GETDEVICENAME(n)` | nombre amigable de la cámara n |
| `VISION_INIT(n)` | abre cámara n y arranca los threads (1 = ok) |
| `VISION_SETPREVIEWWINDOW(hwnd)` | HWND del control donde pintar |
| `VISION_SETDEBUG(0/1)` | dump periódico de frames en debug |
| `VISION_HASNEWQR()` | 1 si hay código nuevo sin leer |
| `VISION_GETQR()` | contenido del último código (consume el flag) |
| `VISION_GETTYPE()` | tipo ZXing del último código ("QRCode", "EAN-13"...) |
| `VISION_GETSTATS()` | cadena con los contadores del motor (ver "Contadores") |
| `VISION_GETLOG()` | buffer de log del motor |
| `VISION_SAVESNAPSHOT(cFile)` | guarda el último frame como BMP (1 = ok) |
| `VISION_STOP()` | detiene threads y libera todo (idempotente) |

