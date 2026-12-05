@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0serial_exec.ps1" -Commands %*