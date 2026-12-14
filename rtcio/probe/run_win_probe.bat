@echo off
cd /d "%~dp0"
win_probe.exe %1 > win_probe.out.txt 2>&1
exit /b %ERRORLEVEL%
