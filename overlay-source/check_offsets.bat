@echo off
setlocal
cd /d "%~dp0"

rem Compile-time offset assertions. No target process is touched.
set "VS="
for %%P in (
    "C:\Program Files\Microsoft Visual Studio\18\Community"
    "C:\Program Files\Microsoft Visual Studio\18\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Community"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional"
) do if not defined VS if exist "%%~P\VC\Auxiliary\Build\vcvars64.bat" set "VS=%%~P"
if not defined VS call :find_vs
if not defined VS ( echo VCVARS_NOT_FOUND & exit /b 1 )
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

for %%T in (offsets_test target_state_test documented_links_test inject_state_test) do (
    if /I "%%T"=="inject_state_test" (
        cl /nologo /std:c11 /W3 /O2 /MT inject_state_test.c rr_aimlog.c user32.lib advapi32.lib /Fe:inject_state_test.exe >nul || exit /b 1
    ) else (
        cl /nologo /std:c11 /W3 /O2 /MT %%T.c /Fe:%%T.exe >nul || exit /b 1
    )
    %%T.exe
    if errorlevel 1 exit /b 1
)
exit /b 0

:find_vs
set "VSWHERE=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :eof
"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%~dp0.vswhere.tmp" 2>nul
if not exist "%~dp0.vswhere.tmp" goto :eof
for /f "usebackq delims=" %%I in ("%~dp0.vswhere.tmp") do if not defined VS set "VS=%%I"
del "%~dp0.vswhere.tmp" >nul 2>nul
goto :eof
