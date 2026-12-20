@echo off
setlocal
rem Build the standalone interactive preview of the Brasa Cheats menu.
rem Output: menu_preview.exe in this folder.
cd /d "%~dp0"

set "VS="
for %%P in (
    "C:\Program Files\Microsoft Visual Studio\18\Community"
    "C:\Program Files\Microsoft Visual Studio\18\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Community"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional"
) do if not defined VS if exist "%%~P\VC\Auxiliary\Build\vcvars64.bat" set "VS=%%~P"
if not defined VS set "VS=C:\Users\hook.sys\Downloads\BrasaCheats-Tools\VS2022-BuildTools"
if not exist "%VS%\VC\Auxiliary\Build\vcvars64.bat" (
    echo [ERROR] vcvars64.bat not found.
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 ( echo VCVARS_FAIL & exit /b 1 )

set "OBJ=%LOCALAPPDATA%\Temp\opencode\menu-preview-obj"
if not exist "%OBJ%" mkdir "%OBJ%" || exit /b 1
set "CXXFLAGS=/nologo /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /MT /EHsc /utf-8 /std:c++17"
set "IMGUI=/I ..\recon\third_party\imgui /I ..\recon\third_party\imgui\backends"

echo [1/7] shared menu UI
cl %CXXFLAGS% /I. %IMGUI% /c menu_ui.cpp /Fo:"%OBJ%\menu_ui.obj" || goto fail
cl %CXXFLAGS% /I. /c menu_resources.cpp /Fo:"%OBJ%\menu_resources.obj" || goto fail
cl %CXXFLAGS% /I. /c menu_sound.cpp /Fo:"%OBJ%\menu_sound.obj" || goto fail
echo [2/7] preview host
cl %CXXFLAGS% /I. %IMGUI% /c menu_preview.cpp /Fo:"%OBJ%\menu_preview.obj" || goto fail
echo [3/7] ImGui core
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\imgui.cpp /Fo:"%OBJ%\imgui.obj" || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\imgui_draw.cpp /Fo:"%OBJ%\imgui_draw.obj" || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\imgui_tables.cpp /Fo:"%OBJ%\imgui_tables.obj" || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\imgui_widgets.cpp /Fo:"%OBJ%\imgui_widgets.obj" || goto fail
echo [4/7] ImGui backends
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\backends\imgui_impl_win32.cpp /Fo:"%OBJ%\imgui_impl_win32.obj" || goto fail
cl %CXXFLAGS% %IMGUI% /c ..\recon\third_party\imgui\backends\imgui_impl_dx11.cpp /Fo:"%OBJ%\imgui_impl_dx11.obj" || goto fail
echo [5/7] resources
rc /nologo /fo "%OBJ%\preview.res" app.rc || goto fail
echo [6/7] link
link /nologo /SUBSYSTEM:WINDOWS /MACHINE:X64 /OUT:menu_preview.exe ^
  "%OBJ%\menu_preview.obj" "%OBJ%\menu_ui.obj" "%OBJ%\menu_resources.obj" "%OBJ%\menu_sound.obj" ^
  "%OBJ%\imgui.obj" "%OBJ%\imgui_draw.obj" "%OBJ%\imgui_tables.obj" "%OBJ%\imgui_widgets.obj" ^
  "%OBJ%\imgui_impl_win32.obj" "%OBJ%\imgui_impl_dx11.obj" "%OBJ%\preview.res" ^
  kernel32.lib user32.lib gdi32.lib ole32.lib oleaut32.lib uuid.lib shell32.lib ^
  d3d11.lib dxgi.lib windowscodecs.lib imm32.lib winmm.lib ^
  || goto fail

echo [7/7] BUILD_OK -^> menu_preview.exe
exit /b 0

:fail
echo BUILD_FAIL
exit /b 1
