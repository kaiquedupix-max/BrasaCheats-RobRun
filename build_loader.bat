@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"
if errorlevel 1 exit /b 1
set "ROOT=%CD%"

set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%USERPROFILE%\Downloads\BrasaCheats-Tools\VS2022-BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo [-] Visual Studio 2022 x64 C++ build tools were not found.
  exit /b 1
)
call "%VCVARS%" >nul
if errorlevel 1 exit /b 1
cd /d "%ROOT%"
if errorlevel 1 exit /b 1

rem --- auto-increment patch version (single source: overlay-source\version.h) ---
for /f "usebackq delims=" %%V in (`powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\tools\bump_version.ps1" -VersionH "%ROOT%\overlay-source\version.h"`) do set "NEW_VER=%%V"
if "!NEW_VER!"=="" (echo [-] Version bump failed. & exit /b 1)
echo [VERSION] bumped to !NEW_VER!
rem --------------------------------------------------------------------------

if not exist "build_logs" mkdir "build_logs"
set "LOG=%ROOT%\build_logs\build_loader.log"
set "STAGE21=%ROOT%\recon\stage21\BrasaCheats_RobRun_Stage21_loader.exe"
echo [BUILD] %DATE% %TIME% > "%LOG%"
echo [BUILD] RR-Studio overlay + build-4101 ABI-v3 NvvHci loader.>> "%LOG%"
echo [VERSION] !NEW_VER!>> "%LOG%"

set "OVERLAY_SOURCE=%RR_OVERLAY_SOURCE%"
if not defined OVERLAY_SOURCE set "OVERLAY_SOURCE=%ROOT%\overlay-source"
if not exist "%OVERLAY_SOURCE%\build_port.bat" (
  echo [-] External overlay source not found: "%OVERLAY_SOURCE%" >> "%LOG%"
  goto :fail
)
set "RR_OUTPUT=%STAGE21%"
call "%OVERLAY_SOURCE%\build_port.bat" >> "%LOG%" 2>&1
set "BUILD_RESULT=!ERRORLEVEL!"
set "RR_OUTPUT="
if not "!BUILD_RESULT!"=="0" goto :fail
if not exist "%STAGE21%" goto :fail
copy /y "%STAGE21%" "%ROOT%\loader\brasamain.exe" >> "%LOG%"
if errorlevel 1 goto :fail
if not exist "%ROOT%\build" mkdir "%ROOT%\build"
copy /y "%STAGE21%" "%ROOT%\build\RobRunPort.exe" >> "%LOG%"
if errorlevel 1 goto :fail

pushd "%ROOT%\loader"
rc /nologo /fo loader.res loader.rc >> "%LOG%" 2>&1
if errorlevel 1 (popd & goto :fail)
cl /W0 /O2 /MT /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /I"%ROOT%\recon\third_party\imgui" /EHsc /nologo loader.cpp "%ROOT%\loader\protect.cpp" "%ROOT%\loadercf\trust.cpp" "%ROOT%\recon\third_party\imgui\imgui.cpp" "%ROOT%\recon\third_party\imgui\imgui_draw.cpp" "%ROOT%\recon\third_party\imgui\imgui_tables.cpp" "%ROOT%\recon\third_party\imgui\imgui_widgets.cpp" "%ROOT%\recon\third_party\imgui\backends\imgui_impl_win32.cpp" "%ROOT%\recon\third_party\imgui\backends\imgui_impl_dx11.cpp" loader.res /Fe:"BrasaCheats_Loader.exe" /link /SUBSYSTEM:WINDOWS d3d11.lib dxgi.lib windowscodecs.lib ole32.lib winhttp.lib user32.lib gdi32.lib shell32.lib advapi32.lib wintrust.lib crypt32.lib >> "%LOG%" 2>&1
set "BUILD_RESULT=%ERRORLEVEL%"
popd
if not "%BUILD_RESULT%"=="0" goto :fail

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\tools\hash_embedded_resources.ps1" -AllowUnsignedCandidate -LoaderPath "%ROOT%\loader\BrasaCheats_Loader.exe" -LogPath "%ROOT%\build_logs\embedded_resources.log" -OverlayPath "%STAGE21%" -DriverPath "%ROOT%\tools\loader\nvvhci.sys" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
if not exist "%ROOT%\artifacts" mkdir "%ROOT%\artifacts"
copy /y "%ROOT%\loader\BrasaCheats_Loader.exe" "%ROOT%\artifacts\BrasaCheats_Loader.exe" >> "%LOG%"
copy /y "%ROOT%\loader\brasamain.exe" "%ROOT%\artifacts\brasamain.exe" >> "%LOG%"
copy /y "%STAGE21%" "%ROOT%\artifacts\BrasaCheats_RobRun_Stage21_loader.exe" >> "%LOG%"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\tools\package_versioned_loader.ps1" -LoaderPath "%ROOT%\loader\BrasaCheats_Loader.exe" -SourcePath "%ROOT%\loader\loader.cpp" -ArtifactsPath "%ROOT%\artifacts" >> "%LOG%" 2>&1
if errorlevel 1 goto :fail
echo [+] Build complete. Outputs are in loader\, recon\stage21\, and artifacts\.
echo [+] Build complete.>> "%LOG%"
exit /b 0

:fail
echo [-] Build failed. See build_logs\build_loader.log.
echo [BUILD] FAILED at %DATE% %TIME%.>> "%LOG%"
exit /b 1
