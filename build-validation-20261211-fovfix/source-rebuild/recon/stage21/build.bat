@echo off
setlocal EnableExtensions
cd /d "%~dp0..\.."
if errorlevel 1 exit /b 1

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
cd /d "%~dp0..\.."
if errorlevel 1 exit /b 1

set "OUT_EXE=%~1"
if not defined OUT_EXE set "OUT_EXE=recon\stage21\BrasaCheats_RobRun_Stage21_fov_menu_discord.exe"

rc /nologo /fo recon\stage21\BrasaCheats.res recon\stage21\lib\BrasaCheats.rc
if errorlevel 1 exit /b 1

cl /nologo /W3 /O2 /MT /TC /utf-8 /Irecon /Irecon\stage21\lib /c recon\stage21\lib\snapshot_writer.c /Fo:recon\stage21\snapshot_writer.obj
if errorlevel 1 exit /b 1

cl /nologo /W3 /O2 /MT /EHsc /utf-8 /Irecon /Irecon\stage21\lib /Irecon\stage21 /Irecon\third_party\imgui /Irecon\third_party\imgui\backends /Fo:recon\stage21\ recon\stage21\overlay.cpp recon\stage21\lib\aimbot2.cpp recon\stage21\lib\study2_esp.cpp recon\stage21\lib\study2_recoil.cpp recon\stage21\lib\weapon_icon_tex.cpp recon\third_party\imgui\imgui.cpp recon\third_party\imgui\imgui_draw.cpp recon\third_party\imgui\imgui_tables.cpp recon\third_party\imgui\imgui_widgets.cpp recon\third_party\imgui\backends\imgui_impl_win32.cpp recon\third_party\imgui\backends\imgui_impl_dx11.cpp recon\stage21\snapshot_writer.obj recon\stage21\BrasaCheats.res /Fe:"%OUT_EXE%" /link /SUBSYSTEM:WINDOWS d3d11.lib dxgi.lib dcomp.lib dwmapi.lib windowscodecs.lib ole32.lib user32.lib winhttp.lib advapi32.lib bcrypt.lib
if errorlevel 1 exit /b 1

echo [+] Stage 21 build complete: %OUT_EXE%
echo [i] The executable was not launched.
endlocal
