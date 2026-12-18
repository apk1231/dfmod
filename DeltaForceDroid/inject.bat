@echo off
REM =====================================================================
REM  inject.bat — Windows 一键注入
REM  用法:  inject.bat 三角洲.apk
REM         inject.bat 三角洲.apk --install
REM =====================================================================
setlocal enabledelayedexpansion
cd /d "%~dp0"

set APK=%~1
if "%APK%"=="" (
    echo 用法: inject.bat ^<游戏apk^> [--install]
    echo.
    echo 可选参数直接透传给 tools\onekey.py:
    echo   --install     完成后 adb install -r
    echo   --so PATH     指定 libdfmod.so 路径
    echo   --out FILE    指定输出 APK
    echo   --no-sign     跳过签名
    exit /b 1
)

REM ---- 找 python ----
set PY=python
where python >nul 2>nul || (
    where py >nul 2>nul && set PY=py
) || (
    echo [x] 没找到 Python，装一个 3.8+ 的
    exit /b 1
)

REM ---- 找模块 so（没有就现场编译）----
set SO=
for /r %%f in (libdfmod.so) do if exist "%%f" set SO=%%f
if "%SO%"=="" (
    if exist "gradlew.bat" (
        echo [!] 没找到 libdfmod.so，先编译...
        call gradlew.bat assembleRelease
        for /r %%f in (libdfmod.so) do if exist "%%f" set SO=%%f
    )
)
if "%SO%"=="" (
    echo [x] 编译失败或没找到 libdfmod.so
    exit /b 1
)
echo [*] 模块: %SO%

REM ---- 一键注入 ----
%PY% tools\onekey.py "%APK%" --so "%SO%" %2 %3 %4 %5
if errorlevel 1 exit /b 1

echo.
echo [OK] 完成。输出在 out\ 目录。
exit /b 0
