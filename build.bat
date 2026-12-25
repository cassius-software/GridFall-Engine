@echo off
rem ===========================================================================
rem  GRIDFALL / Scorpion Venom Engine - Windows build
rem
rem  Compiles the deterministic simulation runtime (src\main.cpp) to
rem  build\gridfall_runtime.exe. Works with either toolchain:
rem
rem    * MSVC 2026/2022/2019 (cl.exe, /std:c++20, x64) - auto-located via vswhere
rem    * MinGW-w64 g++ (GCC 11+)             - from PATH or a usual install dir
rem
rem  Usage (from anywhere - the script cds to its own folder, which matters
rem  because the runtime loads content\... relative to the working directory):
rem
rem    build.bat              release runtime exe + boot self-test
rem    build.bat tests        also build tests\gridfall_tests.exe
rem    build.bat debug        -Od / -O0 with debug info
rem    build.bat dist         copy exe + content\ into dist\ with play.bat
rem    build.bat clean        delete build\ first
rem    build.bat noselftest   skip the post-build boot check
rem    build.bat play         build, then OPEN THE 3D GAME in the browser (PLAY LIVE)
rem    build.bat session      build, then run the text session menu (option 8 also opens it)
rem    build.bat diag         print the launch environment (cwd, exe dir, content root)
rem
rem  Double-click / flash fix: the exe loads content\ relative to its working
rem  directory. Launched from Explorer that directory is whatever Explorer chose,
rem  so the runtime now walks up from its own exe path to find content\ and cd's
rem  there itself. With no arguments it starts an interactive session instead of
rem  printing usage and exiting. gridfall_launch.log next to the exe records every
rem  launch and its exit code.
rem
rem  Cross-platform targets (Android, iOS, macOS, all Linux archs, wasm):
rem  those cannot come out of a .bat - the drivers are not on Windows and the
rem  iOS SDK is macOS-only by licence. This script therefore hands the target
rem  matrix to scripts\build_cross.py, which builds every target whose
rem  toolchain is actually installed and names the install for the rest:
rem
rem    build.bat list               target matrix + what this PC can build
rem    build.bat cross --all        build every reachable target into dist\
rem    build.bat cross --target android-arm64-v8a --run-selftest
rem    build.bat cross --explain wasi-wasm32
rem
rem  Compiler flags mirror scripts/build.sh: no exceptions, no RTTI, no
rem  fast-math. /fp:strict (MSVC) and -ffp-contract=off (g++) keep the
rem  floating-point results identical to the Linux build, which the golden
rem  state-hash gate (content\golden\rainline.hash) depends on. 32-bit MinGW
rem  adds -msse2 -mfpmath=sse: detmath.hpp refuses x87 maths at compile time.
rem
rem  MSVC: the runtime is built /EHs-c- /GR- (no EH, no RTTI) with
rem  _HAS_EXCEPTIONS=0, which switches the C++ library's own try/catch off to
rem  match (the MSVC twin of libstdc++ under -fno-exceptions); it is linked
rem  /MT against user32.lib and shell32.lib. The test binary keeps /EHsc
rem  because Catch2 uses exceptions internally.
rem
rem  MSVC builds are always 64-bit (x64). A "Developer Command Prompt for VS"
rem  starts with the 32-bit (x86) cl.exe on PATH; build.bat notices that and
rem  loads the x64 toolset with vcvars64.bat, so any Command Prompt works. MinGW: -fno-exceptions
rem  -fno-rtti for both, exactly as on Linux, plus -static-libgcc -static-libstdc++
rem  so the exe runs without MinGW DLLs next to it.
rem ===========================================================================
setlocal EnableExtensions EnableDelayedExpansion

cd /d "%~dp0"
title GRIDFALL build

set "ROOT=%CD%"
set "BUILD=%ROOT%\build"
set "OBJ=%BUILD%\obj"
set "OUT=%BUILD%\gridfall_runtime.exe"
set "TESTS=%BUILD%\gridfall_tests.exe"
set "WITH_TESTS=0"
set "MAKE_DIST=0"
set "DO_CLEAN=0"
set "CFG=release"
set "RUN_SELFTEST=1"
set "DO_PAUSE=1"
set "CATCH=%ROOT%\third_party\catch2"
set "RUN_PLAY=0"
set "RUN_DIAG=0"
set "OPEN_GAME=0"
set "CL_WAS_X86=0"
rem Python is looked up first because "list" and "cross" jump straight to it.
call :find_python

rem ---- toolchain detection ----------------------------------------------
rem The runtime is always built as a 64-bit (x64) program: the golden state
rem hash and every gate are verified on 64-bit builds, and a 32-bit cl.exe
rem would also compile the scalar fallback in core\simd_branchless.hpp instead
rem of the SSE path the 64-bit builds use. A "Developer Command Prompt for VS"
rem opens with the 32-bit (x86) cl.exe on PATH, so a cl.exe that is already on
rem PATH is used only when its banner says it targets x64; otherwise the x64
rem toolset is loaded with vcvars64.bat.
rem
rem VSWHERE and VSPATH can contain parentheses ("Program Files (x86)"), so they
rem are only expanded outside parenthesised blocks, and vswhere's answer comes
rem back through a file instead of for /f, which would hand the quoted path to
rem cmd /c and its quote stripping.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

:parse
if "%~1"=="" goto :parsed
if /i "%~1"=="help"       ( goto :usage )
if /i "%~1"=="-h"         ( goto :usage )
if /i "%~1"=="/?"         ( goto :usage )
if /i "%~1"=="tests"      ( set "WITH_TESTS=1" & shift & goto :parse )
if /i "%~1"=="dist"       ( set "MAKE_DIST=1" & shift & goto :parse )
if /i "%~1"=="clean"      ( set "DO_CLEAN=1" & shift & goto :parse )
if /i "%~1"=="debug"      ( set "CFG=debug" & shift & goto :parse )
if /i "%~1"=="release"    ( set "CFG=release" & shift & goto :parse )
if /i "%~1"=="noselftest" ( set "RUN_SELFTEST=0" & shift & goto :parse )
if /i "%~1"=="nopause"    ( set "DO_PAUSE=0" & shift & goto :parse )
if /i "%~1"=="list"       ( shift & goto :cross_list )
if /i "%~1"=="targets"    ( shift & goto :cross_list )
if /i "%~1"=="cross"      ( shift & goto :cross_args )
if /i "%~1"=="play"       ( set "OPEN_GAME=1" & set "DO_PAUSE=1" & shift & goto :parse )
if /i "%~1"=="game"       ( set "OPEN_GAME=1" & set "DO_PAUSE=1" & shift & goto :parse )
if /i "%~1"=="run"        ( set "OPEN_GAME=1" & set "DO_PAUSE=1" & shift & goto :parse )
if /i "%~1"=="session"    ( set "RUN_PLAY=1" & set "DO_PAUSE=1" & shift & goto :parse )
if /i "%~1"=="diag"       ( set "RUN_DIAG=1" & set "DO_PAUSE=1" & shift & goto :parse )
echo [build] ignoring unknown argument "%~1"
shift
goto :parse
:parsed

if "%DO_CLEAN%"=="1" goto :do_clean
goto :checks

:do_clean
if exist "%BUILD%" (
    echo [build] removing "%BUILD%"
    rmdir /s /q "%BUILD%"
)
goto :checks

rem ---- cross-target delegation (scripts/build_cross.py) ------------------
:cross_list
if not defined PY goto :no_python
call :msvc_x64_env
%PY% scripts\build_cross.py --list
goto :xend

:cross_args
if not defined PY goto :no_python
set "CARGS="
:cross_collect
if "%~1"=="" goto :cross_run
set "CARGS=%CARGS% %1"
shift
goto :cross_collect
:cross_run
call :msvc_x64_env
if not defined CARGS set "CARGS=--all --run-selftest"
%PY% scripts\build_cross.py %CARGS%
:xend
if errorlevel 1 (
    echo [build] cross build reported failures - see the output above.
)
if "%DO_PAUSE%"=="0" goto :xend_silent
echo %CMDCMDLINE% | find /i "%~nx0" >nul
if not errorlevel 1 pause
:xend_silent
endlocal
exit /b 0

:checks
if not exist "src\main.cpp" goto :no_root
if not exist "content\data\gameplay.cfg" echo [build] WARNING: content\data\gameplay.cfg is missing - the exe will fail to boot.
if not exist "content\missions\bin\m1_rainline_infiltration.gmb" echo [build] WARNING: mission bytecode is missing - regenerate it with:
if not exist "content\missions\bin\m1_rainline_infiltration.gmb" echo [build]          python tools\gridc\gridc.py mission --yaml content\missions\m1_rainline_infiltration.yaml --out content\missions\bin\m1_rainline_infiltration.gmb
if not exist "%OBJ%" mkdir "%OBJ%"

rem ---- toolchain detection (MSVC x64 first, then MinGW-w64) ---------------
call :msvc_x64_env
if "%CL_X64%"=="1" goto :have_msvc
goto :try_mingw

:try_mingw
where g++ >nul 2>nul
if not errorlevel 1 goto :have_mingw
if exist "C:\msys64\mingw64\bin\g++.exe" set "PATH=C:\msys64\mingw64\bin;%PATH%"
if exist "C:\mingw64\bin\g++.exe"        set "PATH=C:\mingw64\bin;%PATH%"
if exist "C:\MinGW\bin\g++.exe"          set "PATH=C:\MinGW\bin;%PATH%"
if exist "%LOCALAPPDATA%\Programs\mingw64\bin\g++.exe" set "PATH=%LOCALAPPDATA%\Programs\mingw64\bin;%PATH%"
where g++ >nul 2>nul
if not errorlevel 1 goto :have_mingw
goto :no_compiler

rem ---- MSVC ------------------------------------------------------------
:have_msvc
if /i "%CFG%"=="debug" (
    set "OPT=/Od /Zi /D_DEBUG"
) else (
    set "OPT=/O2 /DNDEBUG"
)
rem /MT links the C runtime statically: an .exe built with the default /MD needs
rem vcruntime140.dll + msvcp140.dll, and on a machine without the VC++ redist a
rem double-clicked exe dies before printing a single line - the classic flash.
rem /SUBSYSTEM:CONSOLE keeps the console window attached so diagnostics survive.
set "COMMON=/nologo /std:c++20 /GR- /fp:strict /W3 /MT /D_CRT_SECURE_NO_WARNINGS /I src"
rem user32.lib holds the Raw Input window and message pump (input\transport_win32.hpp)
rem and shell32.lib holds ShellExecuteA; cl links neither by default. The sources
rem also ask for both with #pragma comment(lib), so other MSVC routes get them too.
set "LINKER=/link /SUBSYSTEM:CONSOLE user32.lib shell32.lib"
echo [build] cl x64 %OPT% (%CFG%) -^> build\gridfall_runtime.exe
rem /EHs-c- turns C++ exception handling off for the shipped runtime (the engine has no
rem throw/catch anywhere) and _HAS_EXCEPTIONS=0 turns the C++ library's own try/catch
rem off to match, which is what keeps <chrono> from raising warning C4530. The test
rem binary below keeps /EHsc because Catch2 needs it.
cl %COMMON% %OPT% /EHs-c- /D_HAS_EXCEPTIONS=0 /Fo"%OBJ%\main.obj" /Fe"%OUT%" src\main.cpp %LINKER%
if errorlevel 1 goto :fail

if "%WITH_TESTS%"=="1" goto :msvc_tests
goto :after_tests

:msvc_tests
echo [build] cl -^> build\gridfall_tests.exe (Catch2 + M1/M2 suites)
rem The test binary links with an 8 MB stack: several tests keep an ecs::World
rem (1.5 MB) or two test arenas (3.3 MB) as locals, and cl reserves only 1 MB.
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\catch.obj" /c "%CATCH%\catch_amalgamated.cpp"
if errorlevel 1 goto :fail
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\test_core.obj"     /c tests\test_core.cpp
if errorlevel 1 goto :fail
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\test_systems.obj"  /c tests\test_systems.cpp
if errorlevel 1 goto :fail
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\test_net.obj"      /c tests\test_net.cpp
if errorlevel 1 goto :fail
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\test_m2.obj"       /c tests\test_m2.cpp
if errorlevel 1 goto :fail
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\test_m3.obj"       /c tests\test_m3_input.cpp
if errorlevel 1 goto :fail
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\test_ws4.obj"      /c tests\test_ws4_combat.cpp
if errorlevel 1 goto :fail
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\test_ws6.obj"      /c tests\test_ws6_audio.cpp
if errorlevel 1 goto :fail
cl %COMMON% %OPT% /EHsc /I "%CATCH%" /Fo"%OBJ%\test_ws7.obj"      /c tests\test_ws7_save.cpp
if errorlevel 1 goto :fail
cl /nologo /MT /Fe"%TESTS%" "%OBJ%\catch.obj" "%OBJ%\test_core.obj" "%OBJ%\test_systems.obj" "%OBJ%\test_net.obj" "%OBJ%\test_m2.obj" "%OBJ%\test_m3.obj" "%OBJ%\test_ws4.obj" "%OBJ%\test_ws6.obj" "%OBJ%\test_ws7.obj" %LINKER% /STACK:8388608
if errorlevel 1 goto :fail
goto :after_tests

rem ---- MinGW-w64 -------------------------------------------------------
:have_mingw
for /f "delims=" %%V in ('g++ -dumpversion') do set "GCCVER=%%V"
echo [build] toolchain: MinGW-w64 g++ !GCCVER!
if /i "%CFG%"=="debug" (
    set "OPT=-O0 -g"
) else (
    set "OPT=-O3 -funroll-loops"
)
set "SSEFLAGS="
for /f "delims=" %%M in ('g++ -dumpmachine') do echo %%M | findstr /i /b "i686 i586 i486 i386 mingw32" >nul && set "SSEFLAGS=-msse2 -mfpmath=sse"
set "COMMON=-std=c++20 !OPT! -ffp-contract=off -fno-fast-math -fno-exceptions -fno-rtti -Wall -Wextra -static-libgcc -static-libstdc++ !SSEFLAGS! -I src"
echo [build] g++ !OPT! (%CFG%) -^> build\gridfall_runtime.exe
g++ %COMMON% src\main.cpp -o "%OUT%" -luser32 -lshell32
if errorlevel 1 goto :fail

if "%WITH_TESTS%"=="1" goto :mingw_tests
goto :after_tests

:mingw_tests
echo [build] g++ -^> build\gridfall_tests.exe (Catch2 + M1/M2 suites)
set "TCOMMON=-std=c++20 -O2 -ffp-contract=off -fno-fast-math -fno-exceptions -fno-rtti !SSEFLAGS! -I src -I third_party\catch2"
g++ %TCOMMON% -c third_party\catch2\catch_amalgamated.cpp -o "%OBJ%\catch_main.o"
if errorlevel 1 goto :fail
g++ %TCOMMON% tests\test_core.cpp tests\test_systems.cpp tests\test_net.cpp tests\test_m2.cpp tests\test_m3_input.cpp tests\test_ws4_combat.cpp tests\test_ws6_audio.cpp tests\test_ws7_save.cpp "%OBJ%\catch_main.o" -o "%TESTS%" -Wl,--stack,8388608
if errorlevel 1 goto :fail
goto :after_tests

rem ---- post-build ------------------------------------------------------
:after_tests
if not exist "%OUT%" goto :fail
echo.
echo [build] OK:
for %%F in ("%OUT%") do echo         %%~fF  (%%~zF bytes)
if exist "%TESTS%" for %%F in ("%TESTS%") do echo         %%~fF  (%%~zF bytes)

if "%RUN_DIAG%"=="1" (
echo.
echo [build] launch environment
"%OUT%" --diag
)

if "%RUN_SELFTEST%"=="1" goto :selftest
goto :dist

:selftest
echo.
echo [build] boot self-test (proves the exe finds content\ from this folder)
"%OUT%" --selftest
if errorlevel 1 (
    echo [build] WARNING: the exe built but --selftest failed. See the output above.
) 

:dist
if "%MAKE_DIST%"=="1" goto :make_dist
if "%OPEN_GAME%"=="1" goto :open_game
if "%RUN_PLAY%"=="1" goto :make_play
goto :done

:make_play
echo.
echo [build] interactive session - pick a number (8 opens the 3D game), q to quit
"%OUT%"
goto :done

:open_game
rem The 3D game is a WebGL2 page, so "play" means: make sure the packed page
rem exists, then hand it to the default browser. Re-packed every time so the
rem embedded trace/brain always match this build.
set "GAME=%ROOT%\viewer\grided_studio.html"
if not exist "%ROOT%\viewer\studio\index.html" goto :open_game_direct
if not defined PY goto :open_game_unpacked
rem Pack only when the trace exists: the page needs build\trace_rainline.json.
if not exist "%ROOT%\build\trace_rainline.json" ( "%OUT%" --demo >nul & echo [build] generated build\trace_rainline.json for the game )
%PY% scripts\pack_viewer.py --template viewer/studio/index.html --brain content\data\ai_concepts.weights --out viewer\grided_studio.html
if errorlevel 1 goto :open_game_unpacked
:open_game_direct
if not exist "%GAME%" goto :open_game_missing
echo.
echo [build] opening the 3D game: %GAME%
echo         PLAY LIVE is the default mode. WASD move, LMB/RMB dual-wield, V venom, E vehicle.
start "" "%GAME%"
goto :done
:open_game_unpacked
echo [build] Python was not available to pack the page; opening the runtime's own --game path.
"%OUT%" --game
goto :done
:open_game_missing
echo [build] WARNING: viewer\grided_studio.html was not found and could not be packed.
echo         Run: python3 scripts\pack_viewer.py --template viewer/studio/index.html --brain content\data\ai_concepts.weights --out viewer\grided_studio.html
goto :done

:make_dist
echo.
echo [build] staging dist\ (exe + content, runnable on a machine without a compiler)
rem A dist without the mission bytecode cannot boot - fail the build, do not ship it.
if not exist "content\missions\bin\m1_rainline_infiltration.gmb" (
    echo [build] ERROR: mission bytecode content\missions\bin\m1_rainline_infiltration.gmb is missing.
    echo         [build] dist would ship a demo that boots to zero agents - regenerate it with:
    echo           python3 tools\gridc\gridc.py mission --yaml content\missions\m1_rainline_infiltration.yaml --out content\missions\bin\m1_rainline_infiltration.gmb
    echo.
    endlocal
    exit /b 1
)
if exist "dist" rmdir /s /q "dist"
mkdir "dist"
copy /y "%OUT%" "dist\gridfall_runtime.exe" >nul
xcopy /e /i /y "content" "dist\content" >nul
rem Pack the 3D game into the dist so it is playable without a compiler.
rem Same inputs as build.bat play: python3 + a demo trace + art + wasm.
rem Anything missing is reported, never faked - the console demo still ships.
set "STUDIO_DONE=0"
if not defined PY goto :studio_skip
if not exist "viewer\studio\index.html" goto :studio_skip
if not exist "viewer\sim\gridfall_sim.wasm" goto :studio_skip
if not exist "viewer\sim\gridfall_sim.json" goto :studio_skip
if not exist "content\art\art.lock.json" goto :studio_skip
if not exist "build\trace_rainline.json" ( "%OUT%" --demo >nul & echo [build] generated build\trace_rainline.json for the game )
if not exist "dist\viewer" mkdir "dist\viewer"
%PY% scripts\pack_viewer.py --template viewer/studio/index.html --brain content\data\ai_concepts.weights --out dist\viewer\grided_studio.html
if not errorlevel 1 set "STUDIO_DONE=1"
:studio_skip
if "!STUDIO_DONE!"=="1" (
    echo [build] packed 3D game: dist\viewer\grided_studio.html
) else (
    echo [build] NOTE: 3D game not packed into dist - the console demo is still ready
)
> "dist\play.bat" echo @echo off
>> "dist\play.bat" echo cd /d "%%~dp0"
>> "dist\play.bat" echo if not exist "content\data\gameplay.cfg" goto :noconent
>> "dist\play.bat" echo gridfall_runtime.exe --demo --pause
>> "dist\play.bat" echo if errorlevel 1 goto :failed
>> "dist\play.bat" echo goto :end
>> "dist\play.bat" echo :noconent
>> "dist\play.bat" echo echo [play] content\ is missing next to this script - re-run: build.bat dist
>> "dist\play.bat" echo goto :end
>> "dist\play.bat" echo :failed
>> "dist\play.bat" echo echo [play] the runtime exited with an error. Run play_diag.bat for details.
>> "dist\play.bat" echo :end
>> "dist\play.bat" echo pause
> "dist\play_diag.bat" echo @echo off
>> "dist\play_diag.bat" echo cd /d "%%~dp0"
>> "dist\play_diag.bat" echo gridfall_runtime.exe --diag --pause
>> "dist\play_diag.bat" echo pause
rem prove the staged dist boots from its own folder before we hand it over
echo [build] checking the staged dist boots...
pushd dist
gridfall_runtime.exe --selftest
set "DIST_SELFTEST=!errorlevel!"
popd
if not "!DIST_SELFTEST!"=="0" (
    echo [build] ERROR: the staged dist failed its own boot self-test (exit !DIST_SELFTEST!) - it is not ship-ready.
    echo         [build] fix the content above and re-run: build.bat dist
    echo.
    endlocal
    exit /b 1
)
echo [build] dist\gridfall_runtime.exe + dist\content\ ; double-click dist\play.bat to run the demo
if "!STUDIO_DONE!"=="1" echo         3D game: dist\viewer\grided_studio.html
goto :done

:done
echo.
echo [build] commands:
echo         build\gridfall_runtime.exe --demo
echo         build\gridfall_runtime.exe --bench 1800
echo         build\gridfall_runtime.exe --selftest
echo         build\gridfall_runtime.exe            (interactive session)
echo         build\gridfall_runtime.exe --diag     (launch environment)
if exist "%TESTS%" echo         build\gridfall_tests.exe
echo.
if "%DO_PAUSE%"=="0" goto :done_silent
rem If this script's name is in the parent cmd's command line it was launched
rem from Explorer, so the console would vanish on exit - wait for a key instead.
echo %CMDCMDLINE% | find /i "%~nx0" >nul
if not errorlevel 1 pause
:done_silent
endlocal
exit /b 0

:usage
echo GRIDFALL build.bat - MSVC or MinGW-w64 g++ -^> build\gridfall_runtime.exe
echo.
echo   build.bat [tests] [dist] [play] [diag] [debug^|release] [clean] [noselftest]
echo.
echo   tests        also build build\gridfall_tests.exe (68 cases, 18,127 assertions)
echo   dist         stage dist\ with the exe + content\ + play.bat + play_diag.bat + the packed 3D game
echo                (viewer\grided_studio.html) when python3 + art + wasm are present; the staged
echo                dist must pass its own boot self-test or the build fails
echo   play         build, then OPEN the 3D game in the browser (PLAY LIVE mode)
echo   session      build, then run the text session menu (option 8 also opens the game)
echo   diag         build, then print cwd / exe dir / content root / missing files
echo   debug        -Od / -O0 with debug info
echo   clean        wipe build\ first
echo   noselftest   skip the post-build boot check
echo   nopause      never wait for a key press at the end
echo.
echo   list                   show every supported target + toolchain status
echo   cross --all            build every target this PC can reach into dist\
echo   cross --explain NAME   exact command line + install steps for one target
echo.
echo Requires: MSVC 2019/2022/2026 with the C++ workload, or MinGW-w64 GCC 11+ on PATH.
endlocal
exit /b 0

:no_python
echo.
echo [build] ERROR: Python 3 was not found on PATH.
echo         scripts\build_cross.py and tools\gridc\gridc.py both need it:
echo           winget install Python.Python.3.12
echo.
endlocal
exit /b 1

:no_compiler
echo.
if "%CL_WAS_X86%"=="1" goto :no_compiler_x86
echo [build] ERROR: no C++ compiler found.
echo         Install one of:
echo           * Visual Studio Build Tools with "Desktop development with C++"
echo             https://visualstudio.microsoft.com/downloads/
echo           * MinGW-w64 (e.g. winlibs.com) and put g++.exe on PATH
echo.
endlocal
exit /b 1

:no_root
echo [build] ERROR: run this from the gridfall-engine folder ^(src\main.cpp not found^).
endlocal
exit /b 1

:fail
echo.
echo [build] FAILED (exit code %errorlevel%). Fix the errors above and re-run.
echo %CMDCMDLINE% | find /i "%~nx0" >nul
if not errorlevel 1 pause
endlocal
exit /b 1

:no_compiler_x86
echo [build] ERROR: only a 32-bit (x86) cl.exe was found, and the 64-bit (x64)
echo         toolset could not be loaded. Open "x64 Native Tools Command Prompt"
echo         from the Start menu, cd to this folder and run build.bat again, or
echo         add "Desktop development with C++" in the Visual Studio Installer.
echo.
endlocal
exit /b 1

rem ---- subroutines (reached only through call) ------------------------------
rem CL_X64=1 when the cl.exe on PATH emits x64 code. Its banner (on stderr)
rem ends in "for x64", "for x86" or "for ARM64"; translated banners keep the
rem name. It goes through a file rather than a pipe: plain redirection is the
rem one form every cmd.exe handles the same way.
:cl_targets_x64
set "CL_X64=0"
if not exist "%BUILD%" mkdir "%BUILD%"
cl > "%BUILD%\cl_banner.txt" 2>&1
findstr /i /c:"x64" "%BUILD%\cl_banner.txt" >nul
if not errorlevel 1 set "CL_X64=1"
del "%BUILD%\cl_banner.txt" >nul 2>nul
exit /b 0

rem CL_X64=1 when an x64 cl.exe is on PATH afterwards: either it already was,
rem or vcvars64.bat from the newest Visual Studio with the C++ tools put it
rem there. A 32-bit (x86) developer prompt is left behind first. Best effort:
rem CL_X64 stays 0 when there is no usable Visual Studio.
:msvc_x64_env
set "CL_X64=0"
where cl >nul 2>nul
if errorlevel 1 goto :msvc_x64_find_vs
call :cl_targets_x64
if "%CL_X64%"=="1" exit /b 0
set "CL_WAS_X86=1"
echo [build] the cl.exe on PATH builds 32-bit programs; switching to the 64-bit (x64) compiler
:msvc_x64_find_vs
if not exist "%VSWHERE%" exit /b 0
if not exist "%BUILD%" mkdir "%BUILD%"
set "VSPATH="
"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%BUILD%\vswhere.txt" 2>nul
set /p VSPATH=<"%BUILD%\vswhere.txt"
if defined VSPATH goto :msvc_x64_have_vs
rem Nothing released has the C++ tools: accept a Preview / Insiders install.
"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%BUILD%\vswhere.txt" 2>nul
set /p VSPATH=<"%BUILD%\vswhere.txt"
:msvc_x64_have_vs
del "%BUILD%\vswhere.txt" >nul 2>nul
if not defined VSPATH exit /b 0
if not exist "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" exit /b 0
echo [build] toolchain: MSVC x64 at "%VSPATH%"
rem Drop the x86 include and library paths so vcvars64 starts clean. PATH is
rem kept as it is (a venv, conda or a tool added in this prompt stays usable):
rem vcvars64 puts the x64 compiler and linker in front of the x86 ones.
set "INCLUDE="
set "LIB="
set "LIBPATH="
set "VSCMD_ARG_TGT_ARCH="
set "VSCMD_ARG_HOST_ARCH="
set "VSCMD_START_DIR=%ROOT%"
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%ROOT%"
where cl >nul 2>nul
if errorlevel 1 exit /b 0
call :cl_targets_x64
exit /b 0

rem PY = how to start Python 3, or undefined. The interpreter is run, not just
rem looked up: Windows puts a Microsoft Store "python.exe" alias on PATH that
rem only prints an install hint (exit 9009), and the py launcher must win then.
:find_python
set "PY="
python -c "import sys" >nul 2>nul
if not errorlevel 1 set "PY=python"
if defined PY exit /b 0
py -3 -c "import sys" >nul 2>nul
if not errorlevel 1 set "PY=py -3"
exit /b 0
