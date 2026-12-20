@echo off
setlocal EnableExtensions
pushd "%~dp0"
if errorlevel 1 exit /b 1

set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=%USERPROFILE%\Downloads\BrasaCheats-Tools\VS2022-BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo [-] Visual Studio 2022 x64 C++ build tools were not found.
    popd
    exit /b 1
)
call "%VCVARS%" >nul
if errorlevel 1 ( popd & exit /b 1 )

set "WDK_INC="
set "WDK_LIB="
set "SDK_INC="
for /d %%d in ("%ProgramFiles(x86)%\Windows Kits\10\Include\10.*") do (
    if exist "%%d\km\ntifs.h" (
        set "WDK_INC=%%d"
        set "WDK_LIB=%ProgramFiles(x86)%\Windows Kits\10\Lib\%%~nxd\km\x64"
        set "SDK_INC=%%d"
        goto :wdk_found
    )
)
for /d %%d in ("%TEMP%\wdk-nuget\Microsoft.Windows.WDK.x64.*") do (
    for /d %%v in ("%%d\c\Include\10.*") do (
        if exist "%%v\km\ntifs.h" (
            set "WDK_INC=%%v"
            set "WDK_LIB=%%d\c\Lib\%%~nxv\km\x64"
            for /d %%s in ("%ProgramFiles(x86)%\Windows Kits\10\Include\10.*") do (
                if exist "%%s\shared\ntdef.h" set "SDK_INC=%%s"
            )
            goto :wdk_found
        )
    )
)
for /d %%d in ("%USERPROFILE%\.nuget\packages\microsoft.windows.wdk.x64\*") do (
    for /d %%v in ("%%d\c\Include\10.*") do (
        if exist "%%v\km\ntifs.h" (
            set "WDK_INC=%%v"
            set "WDK_LIB=%%d\c\Lib\%%~nxv\km\x64"
            for /d %%s in ("%ProgramFiles(x86)%\Windows Kits\10\Include\10.*") do (
                if exist "%%s\shared\ntdef.h" set "SDK_INC=%%s"
            )
            goto :wdk_found
        )
    )
)
echo [-] Windows Driver Kit headers/libraries were not found.
popd
exit /b 1

:wdk_found
if not exist "%WDK_INC%\km\ntifs.h" (
    echo [-] Invalid WDK include path: "%WDK_INC%"
    popd
    exit /b 1
)
if not exist "%WDK_LIB%\ntoskrnl.lib" (
    echo [-] Invalid WDK library path: "%WDK_LIB%"
    popd
    exit /b 1
)
set "SHARED_INC=%WDK_INC%\shared"
if defined SDK_INC set "SHARED_INC=%SDK_INC%\shared"

set "OUT=%RTCIO_OUTPUT_DIR%"
if not defined OUT set "OUT=..\build\unsigned"
for %%I in ("%OUT%") do set "OUT=%%~fI"
if not exist "%OUT%" mkdir "%OUT%"
if errorlevel 1 (
    echo [-] Could not create output directory: "%OUT%"
    popd
    exit /b 1
)
if exist "%OUT%\rtcio.sys" (
    echo [-] Refusing to overwrite existing driver: "%OUT%\rtcio.sys"
    popd
    exit /b 1
)
if exist "%OUT%\rtcio.pdb" (
    echo [-] Refusing to overwrite existing PDB: "%OUT%\rtcio.pdb"
    popd
    exit /b 1
)

cl.exe /c /O2 /Zi /GS- /nologo ^
  /D_AMD64_ /DAMD64 /D_KERNEL_MODE /DNDEBUG ^
  /I"%SHARED_INC%" ^
  /I"%WDK_INC%\km" ^
  /Fortcio.obj ^
  rtcio.c
if errorlevel 1 ( echo [-] compile failed & popd & exit /b 1 )

link.exe /SUBSYSTEM:NATIVE /FIXED:NO /DRIVER /ENTRY:DriverEntry ^
  /LIBPATH:"%WDK_LIB%" ^
  /OUT:"%OUT%\rtcio.sys" ^
  /DEBUG /PDB:"%OUT%\rtcio.pdb" ^
  rtcio.obj ntoskrnl.lib hal.lib ksecdd.lib wdmsec.lib BufferOverflowK.lib /NODEFAULTLIB /INTEGRITYCHECK
if errorlevel 1 ( echo [-] link failed & popd & exit /b 1 )

del /q rtcio.obj 2>nul
echo [+] Built unsigned driver: %OUT%\rtcio.sys
echo [i] Sign the final driver image before embedding/deployment.
popd
exit /b 0
