@echo off
setlocal
rem Build the ROB RUN overlay, ImGui menu and embedded artwork.
rem Output: RobRunPort.exe in this folder.
cd /d "%~dp0"

set "VS="
for %%P in (
    "C:\Program Files\Microsoft Visual Studio\18\Community"
    "C:\Program Files\Microsoft Visual Studio\18\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Community"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional"
) do if not defined VS if exist "%%~P\VC\Auxiliary\Build\vcvars64.bat" set "VS=%%~P"
rem Build Tools installed outside the default roots (custom folder) are found
rem through vswhere, which every VS 2017+ setup registers. The query lives in a
rem subroutine: a parenthesised block cannot hold an unquoted "(x86)" expansion.
if not defined VS call :find_vs
if not defined VS (
    echo [ERROR] vcvars64.bat not found - edit the VS detection above.
    pause
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 ( echo VCVARS_FAIL & exit /b 1 )

set "CFLAGS=/nologo /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /MT /utf-8"
set "CXXFLAGS=/nologo /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /MT /EHsc /utf-8"
if not defined RR_OUTPUT set "RR_OUTPUT=RobRunPort.exe"

set "RR_TEST_DIR=%LOCALAPPDATA%\Temp\opencode\rr-aim-test"
if not exist "%RR_TEST_DIR%" mkdir "%RR_TEST_DIR%" || goto fail
echo [test] inject_state_test.c
cl %CFLAGS% /I. /c inject_state_test.c /Fo:"%RR_TEST_DIR%\inject_state_test.obj" || goto fail
cl %CFLAGS% /I. /c rr_aimlog.c /Fo:"%RR_TEST_DIR%\rr_aimlog_test.obj" || goto fail
link /nologo /MACHINE:X64 /OUT:"%RR_TEST_DIR%\inject_state_test.exe" ^
  "%RR_TEST_DIR%\inject_state_test.obj" "%RR_TEST_DIR%\rr_aimlog_test.obj" ^
  user32.lib advapi32.lib || goto fail
"%RR_TEST_DIR%\inject_state_test.exe" || goto fail

echo [1/9] rr_esp.c
cl %CFLAGS% /c rr_esp.c /Fo:rr_esp.obj || goto fail
echo [2/9] rr_game.c
cl %CFLAGS% /c rr_game.c /Fo:rr_game.obj || goto fail
echo [3/9] rr_mem.c
cl %CFLAGS% /c rr_mem.c /Fo:rr_mem.obj || goto fail
cl %CFLAGS% /c rr_aimlog.c /Fo:rr_aimlog.obj || goto fail
cl %CFLAGS% /c rr_aimbot.c /Fo:rr_aimbot.obj || goto fail
echo [4/9] rr_unity.c
cl %CFLAGS% /c rr_unity.c /Fo:rr_unity.obj || goto fail
echo [5/9] rr_chain.c
cl %CFLAGS% /c rr_chain.c /Fo:rr_chain.obj || goto fail
echo [6/9] rr_draw.c
cl %CFLAGS% /c rr_draw.c /Fo:rr_draw.obj || goto fail
cl %CFLAGS% /c rr_weapon.c /Fo:rr_weapon.obj || goto fail
cl %CXXFLAGS% /c rr_recoil_input.cpp /Fo:rr_recoil_input.obj || goto fail
echo [7/9] ImGui + GPU + Discord framebuffer + menu
set "IMGUI=/I ..\recon\third_party\imgui /I ..\recon\third_party\imgui\backends"
cl %CXXFLAGS% %IMGUI% /c gpu.cpp /Fo:gpu.obj || goto fail
cl %CXXFLAGS% %IMGUI% /c menu_imgui.cpp /Fo:menu_imgui.obj || goto fail
cl %CXXFLAGS% %IMGUI% /c menu_ui.cpp /Fo:menu_ui.obj || goto fail
cl %CXXFLAGS% /I. /c menu_resources.cpp /Fo:menu_resources.obj || goto fail
cl %CXXFLAGS% /I. /c menu_sound.cpp /Fo:menu_sound.obj || goto fail
cl %CXXFLAGS% /c rr_discord_fb.cpp /Fo:rr_discord_fb.obj || goto fail
cl %CXXFLAGS% /c rr_weapon_icons.cpp /Fo:rr_weapon_icons.obj || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\imgui.cpp /Fo:imgui.obj || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\imgui_draw.cpp /Fo:imgui_draw.obj || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\imgui_tables.cpp /Fo:imgui_tables.obj || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\imgui_widgets.cpp /Fo:imgui_widgets.obj || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\backends\imgui_impl_win32.cpp /Fo:imgui_impl_win32.obj || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\backends\imgui_impl_dx11.cpp /Fo:imgui_impl_dx11.obj || goto fail
echo [LOS] rr_los.c rr_los_geom.c rr_los_capture.c rr_los_runtime.c
cl %CFLAGS% /c rr_los_geom.c /Fo:rr_los_geom.obj || goto fail
cl %CFLAGS% /c rr_los_capture.c /Fo:rr_los_capture.obj || goto fail
cl %CFLAGS% /c rr_los_runtime.c /Fo:rr_los_runtime.obj || goto fail
cl %CFLAGS% /c rr_los.c /Fo:rr_los.obj || goto fail
echo [8/9] rr_spawn.c rr_nodescan.c rr_classscan.c + rr_find.c
cl %CFLAGS% /c rr_spawn.c /Fo:rr_spawn.obj || goto fail
cl %CFLAGS% /c rr_nodescan.c /Fo:rr_nodescan.obj || goto fail
cl %CFLAGS% /c rr_classscan.c /Fo:rr_classscan.obj || goto fail
cl %CFLAGS% /c rr_find.c /Fo:rr_find.obj || goto fail
cl %CXXFLAGS% /c protect_ovl.cpp /Fo:protect_ovl.obj || goto fail
echo [9/9] resources + link
rc /nologo /fo app.res app.rc || goto fail
link /nologo /SUBSYSTEM:WINDOWS /MACHINE:X64 /OUT:"%RR_OUTPUT%" ^
  protect_ovl.obj ^
  rr_esp.obj rr_game.obj rr_mem.obj rr_aimlog.obj rr_aimbot.obj rr_unity.obj rr_chain.obj rr_draw.obj ^
  rr_weapon.obj rr_recoil_input.obj ^
  rr_los.obj rr_los_geom.obj rr_los_capture.obj rr_los_runtime.obj ^
  rr_spawn.obj ^
  rr_nodescan.obj rr_classscan.obj rr_find.obj ^
  gpu.obj menu_imgui.obj menu_ui.obj menu_resources.obj menu_sound.obj rr_discord_fb.obj rr_weapon_icons.obj ^
  imgui.obj imgui_draw.obj imgui_tables.obj imgui_widgets.obj ^
  imgui_impl_win32.obj imgui_impl_dx11.obj app.res ^
  kernel32.lib user32.lib gdi32.lib comctl32.lib advapi32.lib ole32.lib oleaut32.lib uuid.lib shell32.lib ^
  d3d11.lib dxgi.lib d2d1.lib dwrite.lib dcomp.lib dwmapi.lib d3dcompiler.lib dbghelp.lib windowscodecs.lib winhttp.lib winmm.lib ^
  || goto fail

echo.
echo BUILD_OK  -^>  %RR_OUTPUT%
exit /b 0

:fail
echo BUILD_FAIL
exit /b 1

:find_vs
set "VSWHERE=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :eof
"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%~dp0.vswhere.tmp" 2>nul
if not exist "%~dp0.vswhere.tmp" goto :eof
for /f "usebackq delims=" %%I in ("%~dp0.vswhere.tmp") do if not defined VS set "VS=%%I"
del "%~dp0.vswhere.tmp" >nul 2>nul
goto :eof
