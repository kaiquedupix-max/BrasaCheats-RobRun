@echo off
cd /d "%~dp0"
rtcio_hook_probe.exe %1 > rtcio_hook_probe.out.txt 2>&1
