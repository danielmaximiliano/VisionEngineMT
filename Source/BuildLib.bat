@echo off
setlocal
cd /d "%~dp0"
set MINGW=C:\hmg.3.6\mingw64\bin
set PATH=%MINGW%;%PATH%
set HB_INC=C:\hmg.3.6\harbour64\include
set ZXING_INC=..\Include\ZXing
set OUT=..\Lib

cls

echo ==========================================
echo CLEAN OBJECTS
echo ==========================================

del /Q "%OUT%\VisionEngineMT.o" 2>nul
del /Q "%OUT%\VisionBridgeMT.o" 2>nul
del /Q "%OUT%\libvisionenginemt.a" 2>nul

echo ==========================================
echo COMPILING ENGINE
echo ==========================================

g++ -c VisionEngineMT.cpp -o "%OUT%\VisionEngineMT.o" ^
-I. -I"%HB_INC%" -I"%ZXING_INC%" ^
-O2 -m64 -std=c++20 -static-libgcc -static-libstdc++ ^
-DWIN32_LEAN_AND_MEAN -Wno-deprecated-declarations

if errorlevel 1 goto error

echo ==========================================
echo COMPILING BRIDGE
echo ==========================================

g++ -c VisionBridgeMT.cpp -o "%OUT%\VisionBridgeMT.o" ^
-I. -I"%HB_INC%" ^
-O2 -m64 -static-libgcc -static-libstdc++ ^
-DWIN32_LEAN_AND_MEAN

if errorlevel 1 goto error

echo ==========================================
echo BUILD STATIC LIB
echo ==========================================

ar rcs "%OUT%\libvisionenginemt.a" "%OUT%\VisionEngineMT.o"  "%OUT%\VisionBridgeMT.o"

if errorlevel 1 goto error

echo ==========================================
echo EXPORT CHECK
echo ==========================================

nm "%OUT%\libvisionenginemt.a" | findstr Vision_

echo ==========================================
echo DONE
echo ==========================================

goto end

:error
echo BUILD FAILED
exit /b 1

:end
endlocal