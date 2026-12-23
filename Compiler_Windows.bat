@echo off
rem Omi 1.0.12 (NINE HANDS | DSP) - compilation locale Windows
rem Necessite : Visual Studio 2022 (charge de travail "Developpement Desktop en C++") et CMake 3.22 ou plus.
rem JUCE 8.0.15 est telecharge automatiquement au premier lancement (connexion internet necessaire),
rem ou utilisez une copie locale : Compiler_Windows.bat C:\chemin\vers\JUCE
cd /d "%~dp0"
if "%~1"=="" (
  cmake -S . -B build -G "Visual Studio 17 2022" -A x64
) else (
  cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DJUCE_DIR="%~1"
)
if errorlevel 1 goto erreur
cmake --build build --config Release --target Omi_VST3 --parallel
if errorlevel 1 goto erreur
echo.
echo OK : build\Omi_artefacts\Release\VST3\Omi.vst3
echo Copiez le dossier Omi.vst3 dans C:\Program Files\Common Files\VST3 (ou votre dossier VST3).
pause
exit /b 0
:erreur
echo.
echo ECHEC de la compilation (voir les messages ci-dessus).
pause
exit /b 1
