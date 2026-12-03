@echo off
rem ============================================================================
rem MW bootstrap for MSVC (MW-7, Task 4) — builds ONLY the mw host tool itself.
rem
rem Mirrors tools/mw/Makefile exactly (same sources, same C++17 standard).
rem Per BUILD_SYSTEM.md's bootstrap policy this is NOT a second build system:
rem once mw.exe exists, `mw.exe build` drives everything else.
rem
rem Requirements (see BUILD_SYSTEM.md "Windows/MSVC path"):
rem   * Visual Studio 2022 (MSVC 19.3x) or Build Tools 2022
rem   * Windows 10/11 SDK (ucrt + um, any recent 10.0.22xxx)
rem   * Run inside a Developer Command Prompt for VS 2022 (or after
rem     vcvars64.bat / microsoft/setup-msbuild + dev-cmd in CI) so that
rem     cl.exe, lib.exe, link.exe are on PATH with INCLUDE/LIB set.
rem
rem Output: tools\mw\mw.exe and tools\mw\mw_test.exe (git-ignored, like the
rem Makefile's ./mw).
rem ============================================================================
setlocal
cd /d "%~dp0"

where cl.exe >nul 2>nul
if errorlevel 1 (
  echo error: cl.exe not found on PATH.
  echo        Run this script from a "Developer Command Prompt for VS 2022"
  echo        (or after calling vcvars64.bat).
  exit /b 1
)

rem Same language/warning policy as the Makefile: C++17, -Wall -Wextra ~ /W3,
rem -O2 ~ /O2, plus /EHsc (exceptions) and NDEBUG like the Makefile's -O2
rem release builds. _CRT_SECURE_NO_WARNINGS silences SDK deprecation noise
rem for portable host code (no behavior change).
set MWFLAGS=/nologo /std:c++17 /EHsc /O2 /W3 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /Isrc

if not exist obj mkdir obj

set MW_SRC=src\json.cpp src\sha256.cpp src\manifest.cpp src\resolve.cpp src\fingerprint.cpp src\filehash.cpp src\cas.cpp src\process.cpp src\codegen.cpp src\compile.cpp

echo [mw] building mw.exe (MSVC)...
cl %MWFLAGS% /Foobj\ %MW_SRC% src\main.cpp /Fe:mw.exe /link /SUBSYSTEM:CONSOLE
if errorlevel 1 (
  echo error: mw.exe build failed
  exit /b 1
)

echo [mw] building mw_test.exe (MSVC)...
cl %MWFLAGS% /Foobj\ %MW_SRC% tests\test_mw.cpp /Fe:mw_test.exe /link /SUBSYSTEM:CONSOLE
if errorlevel 1 (
  echo error: mw_test.exe build failed
  exit /b 1
)

echo [mw] OK: mw.exe and mw_test.exe built with MSVC.
endlocal