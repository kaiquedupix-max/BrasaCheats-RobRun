@echo off
cd /d "%~dp0"
rtcio_diag.exe > rtcio_diag.out.txt 2>&1
exit /b %ERRORLEVEL%
