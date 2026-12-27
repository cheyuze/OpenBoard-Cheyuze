@echo off
setlocal

for %%I in ("%~dp0..\..") do set "PROJECT_ROOT=%%~fI"
set "QT_ROOT=C:\Qt\6.9.3\msvc2022_64"
set "QT_BIN=%QT_ROOT%\bin"
set "QT_DIR=%QT_ROOT%"
if not defined INNO_EXE set "INNO_EXE=C:\Users\cheyu\AppData\Local\Programs\Inno Setup 6\ISCC.exe"
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"

call "%VCVARS%" || exit /b 1
set "PATH=%QT_BIN%;%PATH%"

cd /d "%PROJECT_ROOT%" || exit /b 1
if /I "%~1"=="clean" if exist build\win32\release rmdir /s /q build\win32\release

if /I "%~1"=="public" (
    python -B release_scripts\publish\release.py check --new || exit /b 1
)
"%QT_BIN%\qmake.exe" OpenBoard.pro CONFIG+=release || exit /b 1
"%QT_BIN%\lrelease.exe" OpenBoard.pro || exit /b 1
rem Rebuild both version consumers even when only version.txt changed.
nmake -f Makefile.Release /A build\win32\release\objects\UBApplication.obj build\win32\release\objects\OpenBoard.res || exit /b 1
nmake -f Makefile.Release all || exit /b 1
nmake -f Makefile.Release install || exit /b 1

copy /y thirdparty\ffmpeg\ffmpeg.exe build\win32\release\product\ffmpeg.exe || exit /b 1
"%QT_BIN%\windeployqt.exe" --release --compiler-runtime --no-translations build\win32\release\product\OpenBoard.exe || exit /b 1

set "QT_DIR=%QT_ROOT%"
set "QT_BIN=%QT_BIN%"
if /I "%~1"=="public" (
    if "%~2"=="" (
        python -B release_scripts\publish\release.py bundle --iscc "%INNO_EXE%" || exit /b 1
    ) else (
        python -B release_scripts\publish\release.py bundle --iscc "%INNO_EXE%" --publish-date "%~2" || exit /b 1
    )
) else (
    "%INNO_EXE%" release_scripts\windows\OpenBoard.iss || exit /b 1
)

echo Build complete.
endlocal
