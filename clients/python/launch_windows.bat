@echo off
cd /d "%~dp0"
python pocketpad_gui.py
if errorlevel 1 (
    echo.
    echo If PyQt6 is not installed yet, run:
    echo     pip install PyQt6
    echo (For direct DualSense/DS4 Sixaxis gyro on Windows, also run: pip install hidapi)
    pause
)
