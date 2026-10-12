@echo off
setlocal
REM ============================================================
REM BuildTestZXing.bat -- compila el smoke test de libZXing.a.
REM El .exe se genera en ..\SourceZXing\ (fuera del arbol del proyecto;
REM es desechable y no se commitea).
REM ============================================================

set MINGW=C:\hmg.3.6\mingw64\bin
set PATH=%MINGW%;%PATH%
cd /d "%~dp0"
set ROOT=%~dp0..
set ZXOUT=%ROOT%\..\SourceZXing
set ZXING_INC=..\Include\ZXing
set OUT=..\Lib

if not exist "%OUT%\libZXing.a" (
    echo ERROR: no existe %OUT%\libZXing.a ; correr BuildZXing.bat primero
    exit /b 1
)

g++ -O2 -m64 -std=c++20 -static ^
    -Wno-deprecated-declarations ^
    -I"%ZXING_INC%" ^
    -o "%ZXOUT%\TestZXing.exe" TestZXing.cpp "%OUT%\libZXing.a" || goto error

echo DONE: %ZXOUT%\TestZXing.exe
goto end

:error
echo BUILD FAILED
exit /b 1

:end
endlocal
