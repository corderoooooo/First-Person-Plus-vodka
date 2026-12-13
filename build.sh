#!/bin/sh
set -e
x86_64-w64-mingw32-g++ -O2 -std=c++17 -shared -static -s -o FirstPersonPlus.asi src/FirstPersonPlus.cpp
echo "FirstPersonPlus.asi listo"
