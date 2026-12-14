@echo off
cd /d "%~dp0"
rtcio_raw_test.exe 0 %1 nonsink > rtcio_raw_nonsink_%1.out.txt 2>&1
exit /b %ERRORLEVEL%
