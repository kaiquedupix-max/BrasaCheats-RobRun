@echo off
cd /d "%~dp0"
rtcio_aim_probe.exe %1 stress %2 %3 > rtcio_aim_stress.out.txt 2>&1
