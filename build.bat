@echo off
rem Build script for xSpec32.
rem Toolchain: MinGW-w64 targeting i686 (32-bit), statically linked.
rem If g++ is not on PATH, set MINGW_BIN to the toolchain's bin folder first, e.g.
rem     set MINGW_BIN=C:\mingw32\bin
rem
rem The 64-bit driver helper (build\xSpec32Drv64.exe) needs an x86_64 MinGW-w64 toolchain:
rem     set MINGW64_BIN=C:\mingw64\bin
rem If MINGW64_BIN isn't set, the helper is skipped with a warning.
rem
rem Mbed TLS (third_party\mbedtls, HTTPS for the Software tab) is compiled once into
rem build\mbedtls\libmbedtls.a; delete that folder to rebuild it.
rem
rem Exit codes: 0 = OK, 1 = build failed, 2 = built but suspicious imports found.

setlocal enabledelayedexpansion
cd /d "%~dp0"

if defined MINGW_BIN set "PATH=%MINGW_BIN%;%PATH%"

set "EXE=xSpec32.exe"

rem --- Toolchain checks -------------------------------------------------------
g++ --version >nul 2>nul
if errorlevel 1 (
    echo ERROR: g++ not found. Add the MinGW-w64 i686 bin folder to PATH or set MINGW_BIN.
    exit /b 1
)

set "TARGET="
for /f %%m in ('g++ -dumpmachine') do set "TARGET=%%m"
rem (%%TARGET%%, not !TARGET!: the left side of a pipe runs without delayed expansion)
echo %TARGET% | findstr /b /c:"i686" >nul
if errorlevel 1 (
    echo ERROR: g++ targets "!TARGET!", but a 32-bit i686 toolchain is required.
    exit /b 1
)

rem --- Flags ------------------------------------------------------------------
rem -march=i686 keeps the output runnable on old non-SSE2 CPUs that XP machines may have.
set "XPDEFS=-march=i686 -mtune=generic -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 -D_WIN32_IE=0x0600"
rem Mbed TLS reads src\sw\sm_mbedtls_config.h (XP-safe entropy and gmtime).
set "MBEDINC=-Ithird_party/mbedtls/include -Isrc/sw -include src/sw/sm_mbedtls_pre.h"
set "CXXFLAGS=-std=gnu++17 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers %XPDEFS% -municode %MBEDINC% -Ithird_party/cjson"
set "CFLAGS=-Os -w %XPDEFS% %MBEDINC%"
rem -s strips debug symbols (much smaller exes, no behaviour change).
set "LDFLAGS=-static -static-libgcc -static-libstdc++ -mwindows -municode -s"
set "LIBS=-lole32 -loleaut32 -lwbemuuid -lcomctl32 -lshlwapi -luuid -lsetupapi -lcomdlg32 -lshell32 -lws2_32 -ladvapi32 -lgdi32 -luser32 -lkernel32"

if not exist build mkdir build
if not exist build\obj mkdir build\obj

rem --- Mbed TLS (once) ----------------------------------------------------------
if not exist build\mbedtls\libmbedtls.a (
    echo Building Mbed TLS ^(first build only, this takes a while^) ...
    if not exist build\mbedtls mkdir build\mbedtls
    for %%f in (third_party\mbedtls\library\*.c) do (
        gcc %CFLAGS% -Ithird_party/mbedtls/library -c %%f -o build\mbedtls\%%~nf.o
        if errorlevel 1 (
            echo ERROR: Mbed TLS failed to compile: %%f
            exit /b 1
        )
    )
    ar rcs build\mbedtls\libmbedtls.a build\mbedtls\*.o
    if errorlevel 1 (
        echo ERROR: couldn't create build\mbedtls\libmbedtls.a
        exit /b 1
    )
)

rem --- C files: cJSON and the XP random/gmtime hooks for Mbed TLS ---------------
gcc %CFLAGS% -c third_party\cjson\cJSON.c -o build\obj\cJSON.o
if errorlevel 1 exit /b 1
gcc %CFLAGS% -c src\sw\random.c -o build\obj\random.o
if errorlevel 1 exit /b 1

set "SRCS="
for %%f in (src\*.cpp src\sw\*.cpp) do set "SRCS=!SRCS! %%f"

rem --- Resources (icon, manifest, dialogs, CA certificates) --------------------
windres --include-dir=src --include-dir=res -O coff -o build\app_res.o res\app.rc
if errorlevel 1 (
    echo ERROR: windres failed to compile res\app.rc.
    exit /b 1
)

rem --- Compile & link ---------------------------------------------------------
echo Building build\%EXE% with !TARGET! ...
g++ %CXXFLAGS% !SRCS! build\obj\cJSON.o build\obj\random.o build\app_res.o build\mbedtls\libmbedtls.a -o build\%EXE% %LDFLAGS% %LIBS%
if errorlevel 1 (
    echo ERROR: build failed.
    exit /b 1
)

rem --- Import check -----------------------------------------------------------
objdump -p build\%EXE% > build\imports.txt
if errorlevel 1 (
    echo WARNING: objdump failed, imports were not checked.
    exit /b 2
)

echo.
echo Imported DLLs:
findstr /c:"DLL Name" build\imports.txt

set "SUSPICIOUS=0"

findstr /i /c:"DLL Name: lib" /c:"DLL Name: api-ms-" /c:"ucrtbase" /c:"vcruntime" /c:"msvcp" /c:"DLL Name: bcrypt" build\imports.txt >nul
if not errorlevel 1 (
    echo.
    echo WARNING: non-system or post-XP DLL imported - the exe is not self-contained / XP-safe:
    findstr /i /c:"DLL Name: lib" /c:"DLL Name: api-ms-" /c:"ucrtbase" /c:"vcruntime" /c:"msvcp" /c:"DLL Name: bcrypt" build\imports.txt
    set "SUSPICIOUS=1"
)

findstr /l /g:tools\post_xp_imports.txt build\imports.txt >nul
if not errorlevel 1 (
    echo.
    echo WARNING: functions that do not exist on XP SP3 are imported:
    findstr /l /g:tools\post_xp_imports.txt build\imports.txt
    set "SUSPICIOUS=1"
)

rem --- Launcher: the top-level xSpec32.exe of the portable folder ------------
echo.
echo Building build\xSpec32Launcher.exe ...
windres --include-dir=src --include-dir=res -O coff -o build\launcher_res.o res\launcher.rc
if errorlevel 1 (
    echo ERROR: windres failed to compile res\launcher.rc.
    exit /b 1
)
g++ -std=c++11 -O2 -Wall %XPDEFS% -municode launcher\launcher.cpp build\launcher_res.o -o build\xSpec32Launcher.exe %LDFLAGS%
if errorlevel 1 (
    echo ERROR: launcher build failed.
    exit /b 1
)
objdump -p build\xSpec32Launcher.exe > build\imports_launcher.txt
echo Launcher imported DLLs:
findstr /c:"DLL Name" build\imports_launcher.txt
findstr /i /c:"DLL Name: lib" /c:"DLL Name: api-ms-" /c:"ucrtbase" /c:"vcruntime" /c:"msvcp" build\imports_launcher.txt >nul
if not errorlevel 1 (
    echo WARNING: the launcher imports a non-system DLL.
    set "SUSPICIOUS=1"
)
findstr /l /g:tools\post_xp_imports.txt build\imports_launcher.txt >nul
if not errorlevel 1 (
    echo WARNING: the launcher imports functions that do not exist on XP SP3.
    set "SUSPICIOUS=1"
)

rem --- 64-bit driver helper (EXPERIMENTAL) ---------------------------------------
rem Targets 0x0502 = XP x64 / Server 2003, the oldest 64-bit Windows.
set "HELPER=xSpec32Drv64.exe"
echo.
if not defined MINGW64_BIN (
    echo WARNING: MINGW64_BIN not set - build\%HELPER% was not built. Driver installs on 64-bit Windows
    echo          will fall back to pnputil ^(Vista+^) or fail ^(XP x64^).
    goto summary
)
rem Its bin folder must come first on PATH, or its compiler stages can't find their DLLs.
set "PATH=%MINGW64_BIN%;%PATH%"
"%MINGW64_BIN%\g++.exe" -dumpmachine | findstr /b /c:"x86_64" >nul
if errorlevel 1 (
    echo ERROR: MINGW64_BIN does not point at an x86_64 toolchain.
    exit /b 1
)
echo Building build\%HELPER% ...
rem (windres by name, not by full path: it can't start its preprocessor from a path with spaces)
windres --include-dir=src -O coff -o build\helper_res.o res\helper.rc
if errorlevel 1 (
    echo ERROR: windres failed to compile res\helper.rc.
    exit /b 1
)
"%MINGW64_BIN%\g++.exe" -std=c++11 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0502 -DWINVER=0x0502 -municode helper\xspec32drv64.cpp src\driver_install_core.cpp build\helper_res.o -o build\%HELPER% -static -static-libgcc -static-libstdc++ -mwindows -municode -s -lshell32 -lsetupapi
if errorlevel 1 (
    echo ERROR: helper build failed.
    exit /b 1
)
"%MINGW64_BIN%\objdump.exe" -p build\%HELPER% > build\imports64.txt
echo Helper imported DLLs:
findstr /c:"DLL Name" build\imports64.txt
findstr /i /c:"DLL Name: lib" /c:"DLL Name: api-ms-" /c:"ucrtbase" /c:"vcruntime" /c:"msvcp" build\imports64.txt >nul
if not errorlevel 1 (
    echo WARNING: the helper imports a non-system DLL.
    set "SUSPICIOUS=1"
)
findstr /l /g:tools\post_xp_imports.txt build\imports64.txt >nul
if not errorlevel 1 (
    echo WARNING: the helper imports functions that do not exist on XP x64:
    findstr /l /g:tools\post_xp_imports.txt build\imports64.txt
    set "SUSPICIOUS=1"
)

:summary
rem --- Portable folder: build\xSpec32\ (zip this folder for a release) -----------
rem   xSpec32.exe (launcher), App\ (program files), Drivers\, Device List\
rem Files are added/overwritten only, never deleted, so test data saved there survives.
set "PKG=build\xSpec32"
if not exist "%PKG%\App" mkdir "%PKG%\App"
if not exist "%PKG%\Drivers" mkdir "%PKG%\Drivers"
if not exist "%PKG%\Device List" mkdir "%PKG%\Device List"
copy /y build\xSpec32Launcher.exe "%PKG%\xSpec32.exe" >nul
copy /y build\%EXE% "%PKG%\App\xSpec32.exe" >nul
if exist build\%HELPER% copy /y build\%HELPER% "%PKG%\App\%HELPER%" >nul
copy /y LICENSE "%PKG%\App\LICENSE.txt" >nul
copy /y release\package\Drivers\README.txt "%PKG%\Drivers\README.txt" >nul
echo.
echo Portable folder assembled: %PKG%\

echo.
if "!SUSPICIOUS!"=="1" (
    echo Built, but the import check FAILED. Import lists: build\imports.txt, build\imports64.txt
    exit /b 2
)
echo OK: build\%EXE% built, import check passed. Full import list: build\imports.txt
exit /b 0
