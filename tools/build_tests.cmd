@echo off
rem Builds chosen offline tests only, after "build.cmd quick" (which builds the engine they link): the names of build.cmd's
rem test blocks to build, any of shaderwarm cloth grass zoneinject charinject modelactor charsdata charmodel zoneview surroundings actorsdraw motion motionplay ground motionfeed fx engine (the render engine they link). "build.cmd" builds them all; this is for iterating on one.
setlocal
cd /d "%~dp0.."
set "VSDIR="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR exit /b 1
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul 2>&1 || exit /b 1
set "SDK=%~dp0..\..\reshade-worldfx\deps\winsdk"
if exist "%SDK%\microsoft.windows.sdk.cpp\c\Include" (
  for /d %%v in ("%SDK%\microsoft.windows.sdk.cpp\c\Include\10.*") do set "SDKINC=%%v"
)
if defined SDKINC (
  set "INCLUDE=%INCLUDE%;%SDKINC%\ucrt;%SDKINC%\um;%SDKINC%\shared"
  set "LIB=%LIB%;%SDK%\microsoft.windows.sdk.cpp.x86\c\ucrt\x86;%SDK%\microsoft.windows.sdk.cpp.x86\c\um\x86"
)
if not exist build\test mkdir build\test
rem (each test its own objects: several of these may run side by side)
for %%d in (cloth charinject charsdata charmodel zoneview surroundings actorsdraw motion motionplay ground motionfeed) do if not exist build\test\%%d mkdir build\test\%%d
set "PACK_CHARS=src\pack\stream.cpp src\pack\pack.cpp src\pack\validate.cpp src\pack\hash.cpp src\pack\pack_write.cpp src\pack\bc2.cpp src\chars\charpack.cpp"
set "CHARS=src\game\charslot.cpp src\chars\marks.cpp src\game\charmodel.cpp src\chars\charframe.cpp src\chars\cache.cpp src\chars\os2.cpp src\chars\tex.cpp"

rem (the character motion solver, no game or graphics code: docs\character-motion.md)
set "MOTION=src\motion\skeleton.cpp src\motion\bodies.cpp src\motion\solver.cpp src\motion\stance.cpp"
rem (the zone's ground, from the game's files)
set "GROUND=src\motion\ground.cpp src\bake\collision.cpp src\bake\dat.cpp src\bake\dat_core.cpp src\game\game.cpp"

:next
if "%~1"=="" exit /b 0
if /i "%~1"=="shaderwarm" (
  if not exist build\test\shaderwarm mkdir build\test\shaderwarm
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG /I src\render ^
    tests\shaderwarm_test.cpp src\zone\draw.cpp src\zone\frame.cpp src\zone\zone_gpu.cpp src\zone\zoneshadow.cpp src\render\surroundings.cpp src\bake\zonemesh.cpp src\bake\dat.cpp src\bake\dat_core.cpp ^
    src\game\game.cpp src\pack\memwatch.cpp src\chars\chardraw.cpp src\chars\charinject.cpp src\chars\cache.cpp src\chars\charframe.cpp src\chars\os2.cpp src\chars\tex.cpp ^
    %PACK_CHARS% build\engine\worldfx_engine.lib /Fo"build\test\shaderwarm\\" /Fe"build\shaderwarm_test.exe" /link /NOLOGO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\shaderwarm_test.exe
)
if /i "%~1"=="grass" (
  cl /nologo /std:c++17 /O2 /MT /EHsc /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG /I src\render ^
    tests\grass_test.cpp build\engine\worldfx_engine.lib /Fo"build\test\\" /Fe"build\grass_test.exe" /link /NOLOGO || exit /b 1
  echo Built build\grass_test.exe
)
if /i "%~1"=="zoneinject" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG /I src\render ^
    tests\zoneinject_test.cpp src\zone\inject.cpp src\zone\zoneshadow.cpp src\zone\draw.cpp src\zone\frame.cpp src\zone\zone_gpu.cpp src\bake\zonemesh.cpp src\bake\dat.cpp src\bake\dat_core.cpp ^
    src\game\game.cpp build\engine\worldfx_engine.lib /Fo"build\test\\" /Fe"build\zoneinject_test.exe" /link /NOLOGO /DYNAMICBASE:NO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\zoneinject_test.exe
)
if /i "%~1"=="charinject" (
  if not exist build\test\chars_pose.bin python tests\chars_pose.py build\test\chars_pose.bin || exit /b 1
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I src\render ^
    tests\charinject_test.cpp src\chars\chardraw.cpp src\chars\charinject.cpp src\chars\cache.cpp src\chars\charframe.cpp src\chars\os2.cpp src\chars\tex.cpp %PACK_CHARS% build\engine\worldfx_engine.lib ^
    /Fo"build\test\charinject\\" /Fe"build\charinject_test.exe" /link /NOLOGO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\charinject_test.exe
)
if /i "%~1"=="fx" (
  if not exist build\test\fx mkdir build\test\fx
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\fx_test.cpp src\game\fxdraw.cpp src\fx\fxframe.cpp src\fx\fxgeo.cpp src\fx\fxtextures.cpp src\chars\tex.cpp src\bake\dat.cpp src\bake\dat_core.cpp src\game\game.cpp ^
    src\game\gamewater.cpp src\zone\zone_gpu.cpp src\bake\zonemesh.cpp /Fo"build\test\fx\\" /Fe"build\fx_test.exe" /link /NOLOGO /DYNAMICBASE:NO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\fx_test.exe
)
if /i "%~1"=="modelactor" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\modelactor_test.cpp src\game\modelactor.cpp src\zone\actordata.cpp src\zone\draw.cpp src\zone\frame.cpp src\zone\zone_gpu.cpp src\bake\zonemesh.cpp ^
    src\bake\dat.cpp src\bake\dat_core.cpp src\game\game.cpp /Fo"build\test\\" /Fe"build\modelactor_test.exe" /link /NOLOGO /DYNAMICBASE:NO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\modelactor_test.exe
)
if /i "%~1"=="engine" call .\build_engine.cmd build\engine || exit /b 1
if /i "%~1"=="charsdata" (
  cl /nologo /O2 /MT /EHsc /std:c++17 /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG tests\chars_data_test.cpp src\chars\os2.cpp src\chars\tex.cpp ^
    /Fo"build\test\charsdata\\" /Fe"build\chars_data_test.exe" /link /NOLOGO || exit /b 1
  echo Built build\chars_data_test.exe
)
if /i "%~1"=="charmodel" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\charmodel_test.cpp %CHARS% src\game\motionfeed.cpp %MOTION% %GROUND% /Fo"build\test\charmodel\\" /Fe"build\charmodel_test.exe" /link /NOLOGO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\charmodel_test.exe
)
if /i "%~1"=="cloth" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\cloth_test.cpp %CHARS% src\game\motionfeed.cpp %MOTION% %GROUND% /Fo"build\test\cloth\\" /Fe"build\cloth_test.exe" /link /NOLOGO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\cloth_test.exe
)
if /i "%~1"=="surroundings" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\surroundings_test.cpp src\render\surroundings.cpp src\zone\zoneshadow.cpp src\zone\zone_gpu.cpp src\bake\zonemesh.cpp src\bake\dat.cpp src\bake\dat_core.cpp src\game\game.cpp ^
    /Fo"build\test\surroundings\\" /Fe"build\surroundings_test.exe" /link /NOLOGO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\surroundings_test.exe
)
if /i "%~1"=="motion" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHsc /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\motion_test.cpp %MOTION% src\bake\dat_core.cpp /Fo"build\test\motion\\" /Fe"build\motion_test.exe" /link /NOLOGO || exit /b 1
  echo Built build\motion_test.exe
)
if /i "%~1"=="ground" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\ground_test.cpp %GROUND% /Fo"build\test\ground\\" /Fe"build\ground_test.exe" /link /NOLOGO user32.lib || exit /b 1
  echo Built build\ground_test.exe
)
if /i "%~1"=="motionplay" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\motion_play.cpp %MOTION% %GROUND% /Fo"build\test\motionplay\\" /Fe"build\motion_play.exe" /link /NOLOGO user32.lib || exit /b 1
  echo Built build\motion_play.exe
)
if /i "%~1"=="motionfeed" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG ^
    tests\motionfeed_test.cpp src\game\motionfeed.cpp %MOTION% %GROUND% /Fo"build\test\motionfeed\\" /Fe"build\motionfeed_test.exe" /link /NOLOGO user32.lib || exit /b 1
  echo Built build\motionfeed_test.exe
)
if /i "%~1"=="actorsdraw" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I src\render ^
    tests\actors_draw_test.cpp src\chars\chardraw.cpp src\chars\charinject.cpp src\chars\cache.cpp src\chars\charframe.cpp src\chars\os2.cpp src\chars\tex.cpp %PACK_CHARS% ^
    build\engine\worldfx_engine.lib /Fo"build\test\actorsdraw\\" /Fe"build\actors_draw_test.exe" /link /NOLOGO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\actors_draw_test.exe
)
if /i "%~1"=="zoneview" (
  cl /nologo /MP /std:c++20 /O2 /MT /EHa /W4 /permissive- /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I src\render ^
    tests\zone_view.cpp src\zone\draw.cpp src\zone\frame.cpp src\zone\zone_gpu.cpp src\zone\zoneshadow.cpp src\render\surroundings.cpp src\bake\zonemesh.cpp src\bake\dat.cpp src\bake\dat_core.cpp ^
    src\game\game.cpp src\pack\memwatch.cpp src\chars\chardraw.cpp src\chars\charinject.cpp src\chars\cache.cpp src\chars\charframe.cpp src\chars\os2.cpp src\chars\tex.cpp ^
    %PACK_CHARS% build\engine\worldfx_engine.lib /Fo"build\test\zoneview\\" /Fe"build\zone_view.exe" /link /NOLOGO /DYNAMICBASE:NO user32.lib d3d12.lib dxgi.lib || exit /b 1
  echo Built build\zone_view.exe
)
shift
goto next
