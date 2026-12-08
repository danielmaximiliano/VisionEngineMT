# VisionEngineMT

Un motor de **códigos de barras y QR** para aplicaciones HMG (Harbour) en Windows de 64 bits.
Lee desde la webcam o desde un archivo de imagen, y entrega el código y su tipo listos para usar.

Este documento es la guía de uso. La documentación técnica (mediciones, banco de regresión,
historial de cambios) está en `Docs\Documentacion-Tecnica.md`.

---

## 1. Usar la aplicación

Abrí `VisionEngineMT.exe`. La ventana tiene cuatro zonas:

| Dónde | Qué hace |
|---|---|
| Panel grande arriba | Muestra el video de la cámara, o la imagen que elijas |
| Combo (izquierda, bajo el panel) | Elige la cámara. Si no hay ninguna, dice "SIN HARDWARE DETECTADO" |
| Grilla (abajo) | Una fila por código leído: **Tipo**, **Código** y **Hora** |
| Etiqueta del pie | Contadores en vivo (frames, lecturas, publicadas…) |

**Escaneando con la cámara**

1. Elegí la cámara en el combo; el video arranca solo.
2. Acercá el código al panel. Cuando lo lee: suena un **pitido**, se agrega una fila y la
   grilla se corre a esa fila nueva.
3. Si mostrás el mismo código otra vez no vuelve a sonar: hace falta un código distinto.
4. La grilla guarda las últimas **100** lecturas; la más vieja se descarta sola.

**Sin cámara (o para probar una foto)**

- Botón **Decode Image**: elegís un archivo (`jpg`, `png`, `bmp`, `gif`), se muestra en el
  panel y se lee. Si la imagen se cargó pero no tiene ningún código, avisa con un mensaje.
- Carpeta `Image\`: hay 13 imágenes de muestra, una por formato, listas para probar.

**Los otros controles**

- **Save Snapshot**: guarda el frame actual de la cámara en `debug_frame.bmp`.
- **Debug** (checkbox): guarda ese frame automáticamente cada segundo (útil para ver qué está
  viendo el motor).
- **Passá el mouse por la etiqueta del pie**: explica qué cuenta cada número.

### Formatos que lee

QR Code, Data Matrix, Aztec, PDF417, EAN-13, EAN-8, UPC-A, UPC-E, Code 128, Code 39, Code 93,
Codabar e ITF.

*(Micro QR y RMQR no: hacen falta librerías con licencia GPL que este proyecto excluye a propósito.)*

---

## 2. Usar la librería en tu propio proyecto

### Paso 1 — copiar

Desde este proyecto, a tu proyecto:

```
Source\VisionEngineMT.cpp      <- el motor
Source\VisionEngineMT.h        <- la interfaz C
Source\VisionBridgeMT.cpp      <- el puente que expone las funciones a Harbour
Include\ZXing\                 <- headers de zxing-cpp
Lib\libZXing.a                 <- la librería ya compilada
Lib\libvisionenginemt.a        <- motor + puente ya compilados
```

Si se preferí compilar, están los tres scripts de la sección 3.

### Paso 2 — decirle al compilador

En  `.hbc` (o con flags sueltos de `hbmk2`):

```
libpaths=.\Lib
libs=visionenginemt
libs=ZXing
libs=stdc++
libs=mfplat
libs=mfreadwrite
libs=mfuuid
libs=mfcore
libs=ole32
libs=uuid
libs=gdi32
```

Las `mf*` son Media Foundation (Windows saca los frames de la cámara de ahí); las demás son
obligatorias para enlazar C++.

Si además **compilás** el motor en tu proyecto (no sólo enlazás el `.a`), agregá:

```
incpaths=.\Include        # headers de zxing-cpp
incpaths=.\Source         # VisionEngineMT.h
```

**No copies** la línea `incpaths=C:\Workspace\include` que aparece en el `VisionEngineMT.hbc`
de este proyecto: es herencia del IDE Workspace y no hace falta, acá el fuente incluye
`hmg.ch`.

### Paso 3 — el código mínimo

Tres cosas: **mostrar el video**, **preguntar si hay código nuevo** y **cortar al cerrar**.

```harbour
DEFINE WINDOW Form_1 ;
   WIDTH 700 HEIGHT 740 ;
   ON INIT    StartVision() ;
   ON RELEASE VISION_STOP()

   @ 5,15 IMAGE Panel_1 WIDTH 640 HEIGHT 480 STRETCH

DEFINE TIMER Timer_Vision OF Form_1 ;
   INTERVAL 100 ;
   ACTION TakeCode()

RETURN


FUNCTION StartVision()

   VISION_SETPREVIEWWINDOW( GetControlHandle( "Panel_1", "Form_1" ) )
   VISION_INIT( 0 )          // 0 = la primera cámara

RETURN NIL


FUNCTION TakeCode()

   LOCAL cTipo, cCodigo

   IF VISION_HASNEWQR() == 1
      cTipo   := VISION_GETTYPE()      // "QR Code", "EAN-13", "UPC-A", ...
      cCodigo := VISION_GETQR()
      Form_1.Grid_Scans.AddItem( { cTipo, cCodigo, TIME() } )
      Form_1.Grid_Scans.Value := Form_1.Grid_Scans.ItemCount   // seguir la fila nueva
   ENDIF

RETURN NIL
```

Sin ventana de video también funciona: la pintura del frame está protegida por el handle, así
que si no llamás a `VISION_SETPREVIEWWINDOW()` el motor decodifica igual y sólo entrega el
código.

Y para leer un archivo, sin cámara:

```harbour
LOCAL nRet := VISION_DECODEFILE( "C:\ruta\codigo.png" )
// 1 = leyó un código (tomalo con VISION_GETQR())
// 2 = la imagen se cargó pero no tiene ningún código
// 0 = no se pudo abrir el archivo
```

---

## 3. Compilar este proyecto desde cero

Necesitás el toolchain de **HMG 3.7** (`C:\hmg.3.7`: Harbour x64 + GCC + `hbmk2`).
En orden, desde la raíz:

```
Source\BuildZXing.bat    ->  Lib\libZXing.a        (el primer paso toma 2-3 minutos)
Source\BuildLib.bat      ->  Lib\libvisionenginemt.a
Build.bat                ->  VisionEngineMT.exe
```

`BuildZXing.bat` busca el fuente de zxing-cpp en `C:\Temp\SourceZXing\zxing-cpp` (carpeta
hermana del proyecto). Si no está:

```
git clone --depth 1 https://github.com/zxing-cpp/zxing-cpp C:\Temp\SourceZXing\zxing-cpp
```

Podés saltar el primer paso si ya tenés `Lib\libZXing.a`.

---

## 4. Las funciones disponibles

Se llaman desde Harbour sin declarar nada extra; vienen con la librería.

| Función | Para qué | Devuelve |
|---|---|---|
| `VISION_COUNTDEVICES()` | Cuántas cámaras hay | número (0 si ninguna) |
| `VISION_GETDEVICENAME(n)` | Nombre de la cámara `n` (desde 0) | texto |
| `VISION_SETPREVIEWWINDOW(hWnd)` | Dónde pintar el video | nada |
| `VISION_INIT(n)` | Prender la cámara `n` | 1 arrancó, 0 no |
| `VISION_STOP()` | Apagar la cámara y limpiar el estado | nada |
| `VISION_HASNEWQR()` | ¿Hay un código que todavía no tomaste? | 1 sí, 0 no |
| `VISION_GETQR()` | El texto del código | texto |
| `VISION_GETTYPE()` | El tipo de código | texto (`"QR Code"`, `"EAN-13"`, `"UPC-A"`) |
| `VISION_DECODEFILE(ruta)` | Leer un archivo de imagen | 1 / 2 / 0 (ver arriba) |
| `VISION_SAVESNAPSHOT(ruta)` | Guardar el frame actual en BMP | 1 guardó, 0 no había frame |
| `VISION_SETDEBUG(0/1)` | Guardar un frame por segundo | nada |
| `VISION_GETSTATS()` | Los contadores del pie de ventana | texto |
| `VISION_GETLOG()` | El log interno del motor (`vision.log`) | texto |
| `VISION_GETCAMERAINFO()` | Formato efectivo `ANCHOxALTO\|FORMATO\|FPS\|STRIDE` o `NO CAMERA` | texto |
| `VISION_GETCAMERAFORMATS()` | Lista de formatos nativos separados por `;` | texto |
| `VISION_SETCAMERAFORMAT(descriptor)` | Aplica un formato de cámara y reinicia los hilos de forma segura | `1` aplicado, `0` sin cámara, `-1` inválido, `-2` no disponible, `-3` rechazado/restaurado, `-4` no se pudieron detener los hilos |
| `VISION_SETFRAME(ptr, len)` | Entrega un buffer externo de frame | nada |

### Configuración de cámara

La aplicación incluye el diálogo **Setting**. Consulta `VISION_GETCAMERAINFO()` y
`VISION_GETCAMERAFORMATS()`, permite seleccionar resolución/formato/FPS y aplica el descriptor
con `VISION_SETCAMERAFORMAT()`. Si la cámara rechaza el cambio, el motor restaura el formato
anterior. El checkbox **Debug** controla `VISION_SETDEBUG()`.

Detalle importante sobre `VISION_HASNEWQR()`: es un **slot único**. Si hay un código nuevo y no
lo tomás, el siguiente lo pisa y se pierde una lectura. Por eso el ejemplo lo consulta en un
timer de 100 ms.

---

## 5. Cosas que conviene saber

- **64 bits nomás.** Los `.a` y el exe son x64; mezclarlos con un Harbour de 32 bits da
  `file format not recognized`.
- **Sin cámaras conectadas la app igual sirve** para decodificar archivos.
- **El pitido lo emite el motor**, no la interfaz: si querés silenciarlo, hay que tocar
  `Source\VisionEngineMT.cpp`.
- **La carpeta `Image\` viaja al lado del exe**: `Decode Image` abre ese directorio por defecto.
- **`vision.log`** se escribe en el **directorio de trabajo** del proceso (en la app, la carpeta
  del exe). `VISION_GETLOG()` no lee el archivo: devuelve los últimos ~8 KB que el motor guarda
  en memoria, o sea lo mismo que va al log.

## 6. Licencia

Tu codigo en este proyecto (los fuentes, los scripts y las muestras) esta bajo
**Apache-2.0**: el texto completo esta en `LICENSE.md`.

Que incluye y que no, en simple:

- `zxing-cpp`, la libreria que decodifica, tambien es **Apache-2.0** → compatible.
- `libzueci` (esta adentro de `libZXing.a`) es **BSD-3-Clause** → solo hay que conservar su
  aviso, y esta escrito en `NOTICE.md`.
- `stb_image` (lectura de jpg/png/bmp/gif) es **dominio publico**.
- `libzint` (GPL) **no entra**: el make lo excluye, por eso MicroQR y RMQR no se generan.
- Harbour, HMG, el runtime de GCC y el SDK de Windows mantienen sus propias licencias; este
  proyecto no las re-licencia.

Leé `NOTICE.md` antes de repartir el binario: tiene el aviso de terceros y la linea de
copyright del proyecto, que dice `Copyright 2026 Daniel Maximiliano`. Si el dueño legal del
código es otro (una razón social, por ejemplo), ese nombre se corrige ahí.
