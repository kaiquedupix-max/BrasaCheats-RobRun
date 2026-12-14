@echo off
cd /d "%~dp0"
rtcio_aim_probe.exe %1 ex %2 %3 %4 %5 %6 %7 %8 > rtcio_aim_probe_ex.out.txt 2>&1
