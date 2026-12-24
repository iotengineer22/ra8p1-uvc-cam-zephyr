@echo off
chcp 65001 > nul
set "PYTHONUTF8=1"

if "%ZEPHYR_WORKSPACE%"=="" set "ZEPHYR_WORKSPACE=%USERPROFILE%\zephyrproject"
if exist "%ZEPHYR_WORKSPACE%\.venv\Scripts\activate.bat" (
    call "%ZEPHYR_WORKSPACE%\.venv\Scripts\activate.bat"
)

set "PROJ_DIR=%~dp0"
if "%PROJ_DIR:~-1%"=="\" set "PROJ_DIR=%PROJ_DIR:~0,-1%"

cd /d "%ZEPHYR_WORKSPACE%"
west build -b ek_ra8p1/r7ka8p1kflcac/cm85 -s "%PROJ_DIR%" -d "%ZEPHYR_WORKSPACE%\build_dual_camera_mipi_usb" -p auto

if %ERRORLEVEL% equ 0 (
    echo.
    echo ========================================
    echo Build SUCCESS!
    echo Output: %ZEPHYR_WORKSPACE%\build_dual_camera_mipi_usb\zephyr\zephyr.elf
    echo ========================================
)
