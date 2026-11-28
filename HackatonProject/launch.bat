@echo off
chcp 65001 >nul
setlocal EnableDelayedExpansion
title DualLock Security Harness Launcher

echo ==========================================================================
echo   DualLock Dual-Factor Security Harness
echo   NFC Card (Flipper Zero) + Phone BLE PING/PONG
echo ==========================================================================
echo.

cd /d "%~dp0"

REM ── Detect Python (python or py launcher) ───────────────────────────────────
set "PY_CMD="
python --version >nul 2>&1
if not errorlevel 1 (
    set "PY_CMD=python"
) else (
    py -3 --version >nul 2>&1
    if not errorlevel 1 (
        set "PY_CMD=py -3"
    )
)

if "%PY_CMD%"=="" (
    echo [ERROR] Python 3.9+ not found. Install from https://www.python.org/downloads/
    echo         Make sure to check "Add python.exe to PATH" during install.
    pause
    exit /b 1
)

REM ── Install bleak if missing ────────────────────────────────────────────────
%PY_CMD% -m pip show bleak >nul 2>&1
if errorlevel 1 (
    echo [INFO] Installing bleak (BLE library)...
    %PY_CMD% -m pip install -r requirements.txt
    if errorlevel 1 (
        echo [ERROR] Failed to install bleak. Check internet connection.
        pause
        exit /b 1
    )
)

REM ── Check / rebuild harness.exe if sensors.c is newer and gcc is available ──
set "NEED_BUILD=0"
if not exist harness.exe (
    set "NEED_BUILD=1"
) else (
    powershell -NoProfile -Command "if ((Get-Item 'sensors.c').LastWriteTime -gt (Get-Item 'harness.exe').LastWriteTime) { exit 1 } else { exit 0 }" >nul 2>&1
    if errorlevel 1 set "NEED_BUILD=1"
)

if "%NEED_BUILD%"=="1" (
    where gcc >nul 2>&1
    if not errorlevel 1 (
        echo [INFO] Rebuilding harness.exe from updated C sources...
        gcc -std=c11 -Wall -Wextra -O2 -o harness.exe main.c sensors.c config.c audit.c flipper_serial.c aes_crypt.c -lbthprops -luser32
        if errorlevel 1 (
            echo [ERROR] Build failed! Check compiler output above.
            pause
            exit /b 1
        )
        echo [INFO] harness.exe built successfully.
    ) else if exist harness.exe (
        echo [WARN] harness.exe is older than sensors.c and gcc is not installed here.
        echo [WARN] If harness.exe was not rebuilt via GitHub Actions / MinGW,
        echo [WARN] it will still use the old Classic BT check instead of ble_status.txt!
        echo.
    )
)

REM ── Forward --dry-run to ble_bridge.py if passed to launch.bat ───────────────
set "BLE_ARGS="
echo %* | findstr /i "\-\-dry-run" >nul 2>&1
if not errorlevel 1 set "BLE_ARGS=--dry-run"

REM ── Initialise BLE status to DISCONNECTED ───────────────────────────────────
> ble_status.txt echo DISCONNECTED
echo [INFO] ble_status.txt initialised.

REM ── Start BLE bridge in a separate window ───────────────────────────────────
echo [INFO] Starting BLE bridge (ble_bridge.py %BLE_ARGS%)...
start "DualLock BLE Bridge" cmd /k "cd /d "%~dp0" && %PY_CMD% ble_bridge.py %BLE_ARGS%"

REM ── Wait for bridge to initialise ───────────────────────────────────────────
timeout /t 2 /nobreak >nul

REM ── Start the NFC harness ───────────────────────────────────────────────────
if not exist harness.exe (
    echo [ERROR] harness.exe not found and gcc is not installed to build it.
    echo         Build via GitHub Actions or install MinGW-w64 and run: mingw32-make
    pause
    exit /b 1
)

echo [INFO] Starting NFC harness (harness.exe %*)...
echo.
harness.exe %*

REM ── Cleanup on exit ─────────────────────────────────────────────────────────
> ble_status.txt echo DISCONNECTED
echo.
echo [INFO] Harness stopped. You can close the BLE bridge window.
pause
