@echo off
rem MD Editor for Windows — build with the Visual Studio 2022 (Build Tools) C/C++ compiler.
rem
rem   win\build.bat          build build\win\MDEditor\MDEditor.exe
rem   win\build.bat run      build and start it
rem   win\build.bat test     the Markdown renderer, translation and regex tests
rem   win\build.bat dist     build and zip it as build\win\MDEditor-windows-x64.zip
rem
rem The WebView2 SDK (headers and the static loader) is downloaded from nuget.org
rem the first time. Running the app needs the Microsoft Edge WebView2 Runtime,
rem which Windows 11 (and up-to-date Windows 10) already has.
setlocal
cd /d "%~dp0.."

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto novs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

set OUT=build\win
set APP=%OUT%\MDEditor
set WV2VER=1.0.3912.50
set WV2=%OUT%\webview2\%WV2VER%
set SHARED=shared\src
set CORE=%SHARED%\buf.c %SHARED%\markdown.c %SHARED%\texmath.c
set CFLAGS=/nologo /O2 /utf-8 /W3 /MT /EHsc /Iwin\compat /FIcompat.h /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /DUNICODE /D_UNICODE
if not exist %OUT%\obj mkdir %OUT%\obj

if "%1"=="test" goto test

if not exist "%WV2%\build\native\include\WebView2.h" (
    echo Fetching the WebView2 SDK %WV2VER% from nuget.org...
    if not exist "%WV2%" mkdir "%WV2%"
    curl -sSfL -o "%WV2%\webview2.zip" "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/%WV2VER%" || exit /b 1
    "%SystemRoot%\System32\tar.exe" -xf "%WV2%\webview2.zip" -C "%WV2%" build/native/include build/native/x64 || exit /b 1
)

if not exist %APP%\resources mkdir %APP%\resources
rc /nologo /i win\resources /i win /fo %OUT%\obj\app.res win\app.rc || exit /b 1
cl %CFLAGS% /std:c++17 /c /Fo%OUT%\obj\regex.obj win\regex.cpp || exit /b 1
cl %CFLAGS% /std:c17 /I"%WV2%\build\native\include" /Fo%OUT%\obj\ /Fe%APP%\MDEditor.exe ^
    %CORE% %SHARED%\highlight.c %SHARED%\i18n.c %SHARED%\page_zoom.c ^
    win\main.c win\editor.c win\files.c win\find.c win\webview.c %OUT%\obj\regex.obj %OUT%\obj\app.res ^
    /link /SUBSYSTEM:WINDOWS "%WV2%\build\native\x64\WebView2LoaderStatic.lib" ^
    user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib shlwapi.lib ole32.lib oleaut32.lib uuid.lib ^
    dwmapi.lib uxtheme.lib winhttp.lib gdiplus.lib advapi32.lib version.lib || exit /b 1
for %%f in (preview.css preview.js sample.md sample.zh-Hant.md sample.ja.md sample.en.md) do (
    copy /y shared\resources\%%f %APP%\resources\ >nul || exit /b 1
)
echo Built %APP%\MDEditor.exe

if "%1"=="run" start "" "%APP%\MDEditor.exe"
if "%1"=="dist" (
    "%SystemRoot%\System32\tar.exe" -a -cf "%OUT%\MDEditor-windows-x64.tmp.zip" -C "%OUT%" MDEditor || exit /b 1
    move /y "%OUT%\MDEditor-windows-x64.tmp.zip" "%OUT%\MDEditor-windows-x64.zip" >nul || exit /b 1
    echo Packed %OUT%\MDEditor-windows-x64.zip
)
exit /b 0

:test
cl %CFLAGS% /std:c17 /Fo%OUT%\obj\ /Fe%OUT%\test_md.exe %CORE% shared\tests\test_md.c || exit /b 1
cl %CFLAGS% /std:c17 /Fo%OUT%\obj\ /Fe%OUT%\test_i18n.exe %SHARED%\i18n.c shared\tests\test_i18n.c || exit /b 1
cl %CFLAGS% /std:c++17 /Fo%OUT%\obj\ /Fe%OUT%\test_regex.exe win\regex.cpp win\tests\test_regex.cpp || exit /b 1
%OUT%\test_regex.exe || exit /b 1
%OUT%\test_md.exe || exit /b 1
%OUT%\test_i18n.exe win/main.c win/editor.c win/files.c win/find.c || exit /b 1
exit /b 0

:novs
echo The Visual Studio 2022 C++ build tools were not found.
echo Install "Build Tools for Visual Studio 2022" with the "Desktop development with C++" workload.
exit /b 1
