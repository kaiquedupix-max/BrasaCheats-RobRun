@echo off
cd /d "%~dp0"
rtcio_raw_test.exe %1 %2 > rtcio_raw_test.out.txt 2>&1
exit /b %ERRORLEVEL%
