@echo off
x86_64-w64-mingw32-g++ -O2 -std=c++17 -shared -static -s -o FirstPersonPlus.asi src\FirstPersonPlus.cpp
if errorlevel 1 (echo Error al compilar & exit /b 1)
echo FirstPersonPlus.asi listo
