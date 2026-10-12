@echo off
setlocal
REM ============================================================
REM BuildZXing.bat
REM Compila el nucleo de zxing-cpp (lectura Y escritura) con el
REM g++ de C:\hmg.3.6\mingw64 (sin cmake) y genera Lib\libZXing.a +
REM Include\ZXing (headers) para VisionEngineMT.
REM
REM Build paralelo via mingw32-make -j (Source\Makefile.zxing).
REM
REM El fuente de zxing-cpp vive FUERA del arbol del proyecto, en
REM C:\Temp\SourceZXing (antes estaba en <proyecto>\Temp). Requiere:
REM   git clone --depth 1 https://github.com/zxing-cpp/zxing-cpp C:\Temp\SourceZXing\zxing-cpp
REM ============================================================

set MINGW=C:\hmg.3.6\mingw64\bin
set PATH=%MINGW%;%PATH%

REM Raiz del proyecto: la carpeta que contiene Source\, Include\ y Lib\
set ROOT=%~dp0..
REM Carpeta hermana del proyecto con el clon y los objetos intermedios
set ZXROOT=%ROOT%\..\SourceZXing
set ZXSRC=%ZXROOT%\zxing-cpp\core\src
set OUT=%~dp0..\Lib
set INC=%~dp0..\Include
set OBJDIR=%ZXROOT%\zxing-obj

if not exist "%ZXSRC%\ReadBarcode.h" (
    echo ERROR: no existe %ZXSRC%
    echo Clonar primero: git clone --depth 1 https://github.com/zxing-cpp/zxing-cpp "%ZXROOT%\zxing-cpp"
    exit /b 1
)

REM Version.h lo genera cmake; usar la rendicion manual oficial del
REM proyecto (wrappers/ios) para builds sin cmake. El clon es desechable.
if not exist "%ZXSRC%\Version.h" (
    copy /y "%ZXROOT%\zxing-cpp\wrappers\ios\Sources\Wrapper\Version.h" "%ZXSRC%\Version.h" || goto error
)

if exist "%OBJDIR%" rmdir /s /q "%OBJDIR%"
mkdir "%OBJDIR%"

echo ==========================================
echo COMPILING ZXING-CPP CORE (paralelo)
echo ==========================================

cd /d "%ROOT%"
mingw32-make -j%NUMBER_OF_PROCESSORS% -f "Source\Makefile.zxing" ^
    SRCDIR=../SourceZXing/zxing-cpp/core/src ^
    OBJDIR=../SourceZXing/zxing-obj ^
    LIBDIR=Lib || goto error

echo ==========================================
echo INSTALL HEADERS (robocopy, solo .h, preserva arbol)
echo ==========================================

if exist "%INC%\ZXing" rmdir /s /q "%INC%\ZXing"
mkdir "%INC%\ZXing"

robocopy "%ZXSRC%" "%INC%\ZXing" *.h /S /NJH /NJS /NDL /NFL >nul
if errorlevel 8 goto error

echo ==========================================
echo DONE: %OUT%\libZXing.a + %INC%\ZXing
echo ==========================================

goto end

:error
echo BUILD FAILED
exit /b 1

:end
endlocal
