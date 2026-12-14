@echo off
cd /d "%~dp0"
rtcio_hook_probe.exe %1 %2 %3 > rtcio_hook_dump.out.txt 2>&1
