@echo off
chcp 65001 > nul
set "PYTHONUTF8=1"

if "%ZEPHYR_WORKSPACE%"=="" set "ZEPHYR_WORKSPACE=%USERPROFILE%\zephyrproject"
if exist "%ZEPHYR_WORKSPACE%\.venv\Scripts\activate.bat" (
    call "%ZEPHYR_WORKSPACE%\.venv\Scripts\activate.bat"
)

cd /d "%ZEPHYR_WORKSPACE%"
west flash -d build_ek_ra8p1_usb_camera --speed 4000
