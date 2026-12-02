@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "D:\Desktop\qoder\7\touchpad-ink\cpp"
if not exist build_check mkdir build_check
cl /nologo /std:c++20 /utf-8 /EHsc /permissive- /W4 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /I src /Fo:build_check\ /c src\common.cpp src\paths.cpp src\log.cpp src\session.cpp src\pad.cpp src\uia.cpp src\input.cpp src\ink_engine.cpp src\gfx.cpp src\overlay.cpp src\hud.cpp src\typing_view.cpp src\draw_view.cpp src\ppt_view.cpp src\autostart.cpp src\tray.cpp src\host.cpp src\main.cpp
