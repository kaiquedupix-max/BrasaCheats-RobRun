@echo off
cd /d "%~dp0"
rtcio_aim_probe.exe %1 > rtcio_aim_probe.out.txt 2>&1
