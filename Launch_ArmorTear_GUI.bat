@echo off
setlocal
cd /d "%~dp0patcher"
set PYTHONPATH=.
start "" pyw -3.12 -m armor_tear_patcher.gui
if errorlevel 1 (
    py -3.12 -m armor_tear_patcher.gui
)
