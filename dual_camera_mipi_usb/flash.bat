@echo off
chcp 65001 > nul
set "PYTHONUTF8=1"

if "%ZEPHYR_WORKSPACE%"=="" set "ZEPHYR_WORKSPACE=%USERPROFILE%\zephyrproject"
if exist "%ZEPHYR_WORKSPACE%\.venv\Scripts\activate.bat" (
    call "%ZEPHYR_WORKSPACE%\.venv\Scripts\activate.bat"
)

cd /d "%ZEPHYR_WORKSPACE%"
west flash -d build_dual_camera_mipi_usb --speed 4000
