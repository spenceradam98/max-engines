@echo off
rem Builds every MAX engine as a VST3. Needs Visual Studio 2022 (Desktop C++ workload) and CMake 3.22+.
rem   build-windows.bat            all 36 engines
rem   build-windows.bat juno106    only that engine (several: "juno106;td3")
setlocal
cd /d "%~dp0"
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DMAX_ENGINES="%~1" || exit /b 1
cmake --build build --config Release --target max_all_plugins --parallel || exit /b 1
echo.
echo Plugins are in build\MAX_*_artefacts\Release\VST3\
echo Copy the .vst3 folders to C:\Program Files\Common Files\VST3 (needs an administrator prompt), e.g.:
echo   for /d %%d in (build\MAX_*_artefacts\Release\VST3\*.vst3) do xcopy /e /i /y "%%d" "C:\Program Files\Common Files\VST3\%%~nxd"
