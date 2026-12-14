@echo off
cd /d "%~dp0"
mod_list.exe %1 %2 > mod_list.out.txt 2>&1
exit /b %ERRORLEVEL%
