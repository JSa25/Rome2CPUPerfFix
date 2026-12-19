@echo off
rem Builds dinput8.dll with the same commands as build.sh's DLL step, so the same compiler gives the same file
rem (llvm-mingw 20261006, its bin folder on PATH). build.sh also runs every test; those need the game's
rem empire.retail.dll files and run on the author's PC. See README.md.
setlocal
cd /d "%~dp0"
set "BIN="
for %%i in (i686-w64-mingw32-clang.exe) do set "BIN=%%~dp$PATH:i"
if "%BIN%"=="" (echo i686-w64-mingw32-clang is not on PATH & exit /b 1)
set "RT="
for /d %%d in ("%BIN%..\lib\clang\*") do set "RT=%%d\lib\windows\libclang_rt.builtins-i386.a"
set "CFLAGS=-O2 -Wall -Wextra -Werror -Isrc -Ithird_party"
set "CORE=base main frame tilescan round sort fileio strfix attrcache soundguard heap menuver plugins script cull diag memwatch update gfx uicache panel helper motion addon"
if not exist build\obj mkdir build\obj
if not exist build\dll mkdir build\dll
del /q build\obj\*.o 2>nul
for %%f in (%CORE%) do (
    i686-w64-mingw32-clang %CFLAGS% -c -o build/obj/%%f.o src/%%f.c || exit /b 1
)
i686-w64-mingw32-clang++ -std=c++17 -O2 -fno-exceptions -fno-rtti -fno-threadsafe-statics -Wall -Wextra -Werror -Isrc -isystem third_party/reshade -c -o build/obj/reshade.o src/reshade.cpp || exit /b 1
i686-w64-mingw32-windres -Isrc -O coff -o build/obj/dinput8_res.o src/dinput8.rc || exit /b 1
llvm-dlltool -m i386 -d src/ntdll_crt.def -l build/obj/libntdll_crt.a || exit /b 1
pushd build\obj
llvm-ar x "%BIN%..\i686-w64-mingw32\lib\libmingw32.a" lib32_libmingw32_a-tlssup.o || exit /b 1
popd
set "OBJS="
for %%f in (%CORE% reshade) do call set "OBJS=%%OBJS%% build/obj/%%f.o"
rem not stripped, a fixed link time and the PE checksum (-release): the same source gives the same file (Microsoft's cloud ML
rem flagged the same DLL with no timestamp and no checksum)
i686-w64-mingw32-clang -shared -nostdlib -Wl,-e,DllMain@12 -Wl,-Xlink=-timestamp:1797711672 -Wl,-Xlink=-release -o build/dll/dinput8.dll %OBJS% build/obj/lib32_libmingw32_a-tlssup.o build/obj/dinput8_res.o src/dinput8.def build/obj/libntdll_crt.a "%RT%" -lkernel32 -luser32 -ladvapi32 -lgdi32 -ld3d11 -ldxgi -ldxguid || exit /b 1
rem the GitHub workflows read build\dinput8.dll
copy /y build\dll\dinput8.dll build\dinput8.dll >nul
echo built build\dinput8.dll
