@echo off
setlocal
REM ============================================================
REM Build.bat -- compila VisionEngineMT.exe contra HMG 3.6 64-bit
REM (hbmk2 + hmg64.hbc), espejando el build64.bat de HMG.
REM Requiere antes: Source\BuildZXing.bat y Source\BuildLib.bat.
REM -static evita depender de libmcfgthread-1.dll y amigas.
REM ============================================================

cd /d "%~dp0"

set HMGPATH=C:\hmg.3.6\
set PATH=%HMGPATH%harbour64\bin;%HMGPATH%mingw64\bin;%PATH%

REM Recursos: mismo esquema que build64.bat de HMG (hmg64.hbc espera
REM enlazar un _temp.o generado con windres).
echo #define HMGRPATH %HMGPATH%RESOURCES > _hmg_resconfig.h
copy /b "%HMGPATH%resources\hmg64.rc"+"VisionEngineMT.rc"+"%HMGPATH%resources\filler" _temp.rc >nul
windres -i _temp.rc -o _temp.o >windres.log 2>&1

hbmk2 -ldflag="-pthread -static-libgcc -static-libstdc++ -static -lpthread" ^
      -mt -oVisionEngineMT VisionEngineMT.hbc %HMGPATH%hmg64.hbc -gtgui -q VisionEngineMT.hbp

set RC=%ERRORLEVEL%
del _hmg_resconfig.h _temp.rc _temp.o windres.log 2>nul

if %RC% neq 0 (
    echo BUILD FAILED
    exit /b 1
)

echo DONE: %~dp0VisionEngineMT.exe
endlocal

pause
