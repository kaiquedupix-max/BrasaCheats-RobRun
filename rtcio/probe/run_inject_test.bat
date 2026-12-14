@echo off
cd /d "%~dp0"
rtcio_inject_test.exe %1 > rtcio_inject_test.out.txt 2>&1
exit /b %ERRORLEVEL%
