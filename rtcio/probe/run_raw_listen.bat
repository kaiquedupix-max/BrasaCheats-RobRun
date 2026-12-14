@echo off
cd /d "%~dp0"
rtcio_raw_test.exe 0 listen %1 > rtcio_raw_listen.out.txt 2>&1
