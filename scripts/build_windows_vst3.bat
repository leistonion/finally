@echo off
setlocal

REM Build helper for CleanVoice VST3 on Windows using Visual Studio 2022.
REM Usage: build_windows_vst3.bat [Debug|Release]

set CONFIG=%1
if "%CONFIG%"=="" set CONFIG=Debug

if /I not "%CONFIG%"=="Debug" if /I not "%CONFIG%"=="Release" (
  echo Invalid configuration "%CONFIG%". Use Debug or Release.
  exit /b 1
)

set ROOT=%~dp0..
set BUILD_DIR=%ROOT%\build-win
set VST3_DEST=C:\Program Files\Common Files\VST3

echo [1/4] Configuring CMake for Visual Studio 2022 (%CONFIG%)...
cmake -S "%ROOT%" -B "%BUILD_DIR%" -G "Visual Studio 17 2022" || exit /b 1

echo [2/4] Building CleanVoice target...
cmake --build "%BUILD_DIR%" --config %CONFIG% --target CleanVoice || exit /b 1

set VST3_SRC=%BUILD_DIR%\CleanVoice_artefacts\%CONFIG%\VST3\CleanVoice.vst3
if not exist "%VST3_SRC%" (
  echo Could not find built plugin at:
  echo   %VST3_SRC%
  exit /b 1
)

echo [3/4] Copying plugin to system VST3 folder (Administrator may be required)...
xcopy /E /I /Y "%VST3_SRC%" "%VST3_DEST%\CleanVoice.vst3" >nul || exit /b 1

echo [4/4] Done.
echo Installed: %VST3_DEST%\CleanVoice.vst3
endlocal
