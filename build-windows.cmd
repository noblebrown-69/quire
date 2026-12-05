@echo off
rem Quire Windows build (Windows PC). Toolchain under C:\dev: portable MSVC (msvc\setup_x64.bat),
rem Qt 6.4.2 msvc2019_64 (aqt), vcpkg x64-windows (zlib, minizip, hunspell), CMake + Ninja.
rem PDF helpers for the paperback PDF (poppler pdfinfo/pdfseparate/pdfunite + Ghostscript) are
rem taken from %DEV%\pdftools\poppler\... and %DEV%\pdftools\gs (see README, "Windows").
rem Output: package-win\Quire\ (portable folder) and package-win\Quire-<ver>-windows-x86_64.zip
setlocal
if "%DEV%"=="" set DEV=C:\dev
set QTDIR=%DEV%\Qt\6.4.2\msvc2019_64
set PATH=%DEV%\git\cmd;%DEV%\cmake\bin;%DEV%\ninja;%QTDIR%\bin;%PATH%
call "%DEV%\msvc\setup_x64.bat" || exit /b 1
cd /d "%~dp0"

cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_PREFIX_PATH=%QTDIR% ^
  -DCMAKE_TOOLCHAIN_FILE=%DEV%\vcpkg\scripts\buildsystems\vcpkg.cmake ^
  -DVCPKG_TARGET_TRIPLET=x64-windows || exit /b 1
cmake --build build-win || exit /b 1

for /f "tokens=2" %%v in ('build-win\Quire.exe --version') do set VER=%%v
set OUT=%~dp0package-win\Quire
if exist "%~dp0package-win" rmdir /s /q "%~dp0package-win"
mkdir "%OUT%\qtwebengine_dictionaries" || exit /b 1
mkdir "%OUT%\fonts\gelasio" || exit /b 1
copy /y build-win\Quire.exe "%OUT%\" >nul || exit /b 1
rem vcpkg runtime DLLs (zlib, minizip, hunspell, iconv...)
copy /y "%DEV%\vcpkg\installed\x64-windows\bin\*.dll" "%OUT%\" >nul
copy /y dictionaries\*.bdic "%OUT%\qtwebengine_dictionaries\" >nul
copy /y fonts\gelasio\*.ttf "%OUT%\fonts\gelasio\" >nul
copy /y fonts\gelasio\OFL.txt "%OUT%\fonts\gelasio\" >nul
windeployqt --release --no-compiler-runtime --no-opengl-sw "%OUT%\Quire.exe" || exit /b 1
rem Offscreen platform plugin so --compile / --listen can run headless.
copy /y "%QTDIR%\plugins\platforms\qoffscreen.dll" "%OUT%\platforms\" >nul
rem Bundled PDF helpers (found through %OUT%\tools on PATH at startup).
if exist "%DEV%\pdftools\stage\tools" xcopy /e /i /q /y "%DEV%\pdftools\stage\tools" "%OUT%\tools" >nul
rem App-local MSVC runtime so the folder runs on a PC without the VC++ redistributable.
for %%d in (vcruntime140.dll vcruntime140_1.dll msvcp140.dll msvcp140_1.dll msvcp140_2.dll concrt140.dll) do (
  if exist "%SystemRoot%\System32\%%d" copy /y "%SystemRoot%\System32\%%d" "%OUT%\" >nul
)
powershell -NoProfile -Command "Compress-Archive -Force -Path '%OUT%' -DestinationPath '%~dp0package-win\Quire-%VER%-windows-x86_64.zip'" || exit /b 1
echo BUILT %VER%
