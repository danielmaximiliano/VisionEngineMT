# NOTICE

Avisos de terceros de **VisionEngineMT**. Complemento obligatorio del `LICENSE.md`
(Apache-2.0, sección 4(d)).

## Lo que licencia este proyecto

Los archivos propios de esta raiz: `Source\VisionEngineMT.{cpp,h,Prg}`,
`Source\VisionBridgeMT.cpp`, los scripts de build (`Build.bat`, `Source\Build*.bat`,
`Source\Makefile.zxing`), `VisionEngineMT.{hbc,hbp,rc,ws}`, `Resource\`, `Form\`, `Image\`
y esta documentacion.

Esos archivos estan bajo la **Apache License, Version 2.0** (texto completo en `LICENSE.md`).

```
Copyright 2026 Daniel Maximiliano

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
```

> **De donde salio ese nombre:** no hay ninguna linea de copyright propia en los fuentes ni en
> el `.rc` (`grep -rI "opyright" Source Resource`: **0** lineas; las unicas coincidencias del
> arbol son los headers de terceros en `Include\` y las heredades de zbar en `Docs\`). Las
> unicas huellas de autor del equipo: `git config --global user.name`, que dice
> `DanielMaximiliano`, y la insignia horneada en la imagen de bienvenida `Image\ZXing.png`
> ("DaNiElMaXiMiLiAno"). De ahi se escribio "Daniel Maximiliano". Si el titular legal es otro
> (un apellido completo o una razon social), hay que corregirlo aca. El `LICENSE.md` **no** se
> toca: es el texto canonico Apache-2.0 copia literal del upstream (`cmp` da identico) y su
> apendice lleva la plantilla `{yyyy} {name of copyright owner}` a proposito, como instruccion
> para quien licencia *sus* archivos.

## Componentes de terceros

### zxing-cpp — Apache-2.0

La libreria que decodifica y genera los codigos. Se compila a `Lib\libZXing.a` desde
`C:\Temp\SourceZXing\zxing-cpp` (107 objetos). De sus 332 archivos de `core\src`, **260**
llevan `SPDX-License-Identifier: Apache-2.0`, con multiple titularidad reconocida por upstream
(Nu-book Inc., Jeremias Maerki, Huy Cuong Nguyen, Axel Waggershauser y "ZXing authors").

- Upstream: https://github.com/zxing-cpp/zxing-cpp
- Su texto de licencia es el mismo Apache-2.0 de `LICENSE.md`.

### libzueci — BSD-3-Clause

Adentro de `core\src\libzueci`, se compila como `zueci.o` dentro de `Lib\libZXing.a`.

```
libzueci - an open source UTF-8 ECI library adapted from libzint
Copyright (C) 2022 gitlost
SPDX-License-Identifier: BSD-3-Clause
```

Redistribution and use in source and binary forms, with or without modification, are
permitted provided that the following conditions are met: Redistributions of source code
retains the above copyright notice, this list of conditions and the following disclaimer;
Redistributions in binary form reproduces the above copyright notice, this list of
conditions and the following disclaimer in the documentation and/or other materials
provided with the distribution; Neither the name of the copyright holder nor the names of
its contributors may be used to endorse or promote products derived from this software
without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.

- Upstream: https://sourceforge.net/projects/libzueci/

### stb_image v2.30 — dominio publico

`Include\stb_image.h`, usado por `Vision_DecodeFile()` para cargar jpg/png/bmp/gif.
Dedicado al dominio publico (tambien ofrece licencia MIT alternativa); no impone avisos.

- Upstream: https://github.com/nothings/stb

### No incluido a proposito

- **libzint** (GPL): vive en `core\src\libzint` del clone pero `Source\Makefile.zxing` lo
  excluye del build; solo aporta writers de simbologias exoticas (MicroQR, RMQR). No esta
  en `Lib\libZXing.a`, por eso el proyecto no hereda ninguna obligacion GPL.

### Fuera del alcance de este archivo

`VisionEngineMT.exe` enlaza ademas runtime ajenos, cada uno con sus terminos, que este
proyecto **no re-licencia**: Harbour y HMG 3.6 (`C:\hmg.3.6`, incluir sus licencias si
repartis el exe), el runtime de MinGW/GCC (`C:\hmg.3.6\mingw64\licenses`) y el SDK de
Windows (Media Foundation: `mfplat`, `mfreadwrite`, `mfuuid`, `mfcore`).

## Historial de este archivo

El 2026-10-12 se reemplazo el `LICENSE.md` que habia, que era el texto **LGPL-2.1 del
paquete zbar** (el motor anterior) y seguia con el placeholder `Copyright (C) year name of
author` sin rellenar. Ese texto viejo quedo guardado en `Docs\zbar-LICENSE-LGPL21.md`.
LGPL-2.1 era incompatible con el zxing-cpp Apache-2.0 enlazado estatico; por eso se cambio.
Detalle tecnico en `Docs\Documentacion-Tecnica.md`.
