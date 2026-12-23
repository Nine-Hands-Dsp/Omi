#!/bin/bash
# Omi 1.0.13 (NINE HANDS | DSP) - compilation locale macOS (Xcode + CMake 3.22 ou plus)
cd "$(dirname "$0")"
cmake -S . -B build -G Xcode ${1:+-DJUCE_DIR="$1"} && cmake --build build --config Release --target Omi_VST3 \
  && echo "OK : build/Omi_artefacts/Release/VST3/Omi.vst3 -> copiez-le dans ~/Library/Audio/Plug-Ins/VST3"
