@echo off
setlocal
cd /d "%~dp0"
windres resource.rc -O coff -o resource.o
if errorlevel 1 exit /b 1
gcc -Wall -Wextra -O2 -s -mwindows -static-libgcc sf30_intro_skipper.c resource.o -o SF30IntroSkipper.exe -lcomctl32 -lcomdlg32 -lgdi32 -luser32 -ladvapi32
if errorlevel 1 exit /b 1
del /q resource.o 2>nul
echo Build succeeded: SF30IntroSkipper.exe
