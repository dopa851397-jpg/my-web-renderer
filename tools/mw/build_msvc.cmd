@echo off
rem ============================================================================
rem MW bootstrap for MSVC (MW-7/MW-8) - builds ONLY the mw host tool itself.
rem
rem Mirrors tools/mw/Makefile exactly: same sources, same C++17 standard.
rem Per BUILD_SYSTEM.md's bootstrap policy this is NOT a second build system:
rem once mw.exe exists, mw.exe build drives everything else.
rem
rem Requirements, see BUILD_SYSTEM.md section "Windows/MSVC path":
rem   * Visual Studio 2022 or Build Tools 2022, MSVC 19.3x or newer
rem   * Windows 10/11 SDK, ucrt + um
rem   * A Developer Command Prompt for VS, or after calling vcvars64.bat, or
rem     after microsoft/setup-msbuild + the msvc dev-cmd action in CI
rem
rem MW-8 hardening after the first CI failure - ". was unexpected at this
rem time." on windows-latest:
rem   * goto/label control flow only - no parenthesized if-blocks at all, so
rem     the cmd.exe block parser cannot mis-parse this file
rem   * no parentheses anywhere in echo text
rem   * CRLF line endings are enforced on checkout by .gitattributes
rem     ("*.cmd text eol=crlf") - LF-only .cmd files are a known source of
rem     cmd.exe parse errors when multi-line constructs span lines
rem
rem Output: tools\mw\mw.exe and tools\mw\mw_test.exe, git-ignored like the
rem Makefile's ./mw.
rem ============================================================================
setlocal
cd /d "%~dp0"

where cl.exe >nul 2>nul
if not errorlevel 1 goto have_cl
echo error: cl.exe not found on PATH.
echo        Run this script from a Developer Command Prompt for VS 2022,
echo        or after calling vcvars64.bat, or after the CI dev-cmd action.
exit /b 1

:have_cl
rem Same language/warning policy as the Makefile: C++17, /W3 approximating
rem -Wall -Wextra, /O2 approximating -O2, plus /EHsc and NDEBUG.
rem _CRT_SECURE_NO_WARNINGS silences SDK deprecation noise for portable
rem host code - no behavior change.
set MWFLAGS=/nologo /std:c++17 /EHsc /O2 /W3 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /Isrc

if not exist obj mkdir obj

set MW_SRC=src\json.cpp src\sha256.cpp src\manifest.cpp src\resolve.cpp src\fingerprint.cpp src\filehash.cpp src\cas.cpp src\process.cpp src\codegen.cpp src\compile.cpp

echo [mw] building mw.exe with MSVC...
cl %MWFLAGS% /Foobj\ %MW_SRC% src\main.cpp /Fe:mw.exe /link /SUBSYSTEM:CONSOLE
if not errorlevel 1 goto mw_ok
echo error: mw.exe build failed - see compiler output above
exit /b 1

:mw_ok
echo [mw] building mw_test.exe with MSVC...
cl %MWFLAGS% /Foobj\ %MW_SRC% tests\test_mw.cpp /Fe:mw_test.exe /link /SUBSYSTEM:CONSOLE
if not errorlevel 1 goto test_ok
echo error: mw_test.exe build failed - see compiler output above
exit /b 1

:test_ok
echo [mw] OK - mw.exe and mw_test.exe built with MSVC
endlocal