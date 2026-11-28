@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "run_tests="
set "run_shader_tests="

:parse_args
if "%~1"=="" goto build
if /i "%~1"=="--test" goto enable_tests
if /i "%~1"=="-Test" goto enable_tests
if /i "%~1"=="--test-shaders" goto enable_shader_tests
if /i "%~1"=="-TestShaders" goto enable_shader_tests
if /i "%~1"=="--help" goto usage
if "%~1"=="/?" goto usage
echo Invalid build option. Run build.bat --help for usage.>&2
exit /b 2

:enable_tests
set "run_tests=1"
shift /1
goto parse_args

:enable_shader_tests
set "run_shader_tests=1"
shift /1
goto parse_args

:usage
echo build.bat [--test] [--test-shaders]
echo   --test           Run the Meson test suite.
echo   --test-shaders   Run OpenGL and Vulkan shader tests with librashader.dll in build.
exit /b 0

:build
pushd "%~dp0" || exit /b 1
set "msys2_bin=%SystemDrive%\msys64\ucrt64\bin"
where /q meson
if errorlevel 1 if exist "%msys2_bin%\meson.exe" set "PATH=%msys2_bin%;%PATH%"
where /q meson || (
    echo Meson was not found. Add Meson and the Windows x64 toolchain to PATH.>&2
    goto failed
)
if not exist "build\meson-private\coredata.dat" (
    if not defined CC set "CC=gcc"
    if not defined CXX set "CXX=g++"
    call meson setup build || goto failed
)
call meson compile -C build || goto failed
if defined run_tests (
    call meson test -C build --no-rebuild --print-errorlogs --num-processes 1 || goto failed
)
if defined run_shader_tests (
    ".\build\shader-tests.exe" ".\build\shader-gpu-test" ".\tests\shader_fixture.slang" gpu || goto failed
    ".\build\einweggerat.exe" --context vulkan --core ".\build\tests\fixture-core.dll" --hidden --frames 120 --shader ".\tests\shader_fixture.slang" --verify-video || goto failed
)
popd
exit /b 0

:failed
popd
exit /b 1
