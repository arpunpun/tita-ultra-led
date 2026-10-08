@echo off
chcp 65001 >nul
cd /d "%~dp0.."
"C:\Users\Arpun\AppData\Local\Python\bin\python.exe" tools\serial_capture.py COM3 115200
pause
