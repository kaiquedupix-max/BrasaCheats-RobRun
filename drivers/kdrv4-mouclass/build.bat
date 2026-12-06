@echo off
setlocal EnableExtensions EnableDelayedExpansion

set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo [-] Visual Studio 2022 x64 C++ tools were not found.
  exit /b 1
)
call "%VCVARS%" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if errorlevel 1 exit /b 1

set "WDK_ROOT=%WindowsSdkDir%"
if not defined WDK_ROOT set "WDK_ROOT=%ProgramFiles(x86)%\Windows Kits\10"
if "%WDK_ROOT:~-1%"=="\" set "WDK_ROOT=%WDK_ROOT:~0,-1%"
set "WDK_VERSION=%WindowsSDKVersion%"
if "%WDK_VERSION:~-1%"=="\" set "WDK_VERSION=%WDK_VERSION:~0,-1%"
if defined WDK_VERSION if not exist "%WDK_ROOT%\Include\%WDK_VERSION%\km\ntddk.h" set "WDK_VERSION="
if not defined WDK_VERSION (
  for /f "delims=" %%V in ('dir /b /ad /o-n "%WDK_ROOT%\Include\10.*" 2^>nul') do (
    if not defined WDK_VERSION if exist "%WDK_ROOT%\Include\%%V\km\ntddk.h" set "WDK_VERSION=%%V"
  )
)
if not exist "%WDK_ROOT%\Include\%WDK_VERSION%\km\ntddk.h" (
  echo [-] Matching WDK headers not found under "%WDK_ROOT%\Include\%WDK_VERSION%".
  echo     Install the Windows Driver Kit and use its matching SDK version.
  exit /b 1
)
set "WDK_INC=%WDK_ROOT%\Include\%WDK_VERSION%"
set "WDK_LIB=%WDK_ROOT%\Lib\%WDK_VERSION%\km\x64"
if not exist "%WDK_LIB%\ntoskrnl.lib" (
  echo [-] Matching WDK kernel libraries not found under "%WDK_LIB%".
  exit /b 1
)
set "OUT=x64\Release"

if not exist "%OUT%" mkdir "%OUT%"

cl.exe /c /O2 /Zi /GS- /nologo ^
  /D_AMD64_ /DAMD64 /D_KERNEL_MODE /DNDEBUG ^
  /I"%WDK_INC%\shared" ^
  /I"%WDK_INC%\km" ^
  /Fomc.obj ^
  driver4mc.c
if errorlevel 1 ( echo [-] compile failed & exit /b 1 )

link.exe /SUBSYSTEM:NATIVE /FIXED:NO /DRIVER /ENTRY:DriverEntry ^
  /LIBPATH:"%WDK_LIB%" ^
  /OUT:"%OUT%\kdrv4mc.sys" ^
  /DEBUG /PDB:"%OUT%\kdrv4mc.pdb" ^
  mc.obj ntoskrnl.lib hal.lib ksecdd.lib /NODEFAULTLIB /INTEGRITYCHECK
if errorlevel 1 ( echo [-] link failed & exit /b 1 )

del /q mc.obj 2>nul
echo [+] %OUT%\kdrv4mc.sys
