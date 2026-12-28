@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
set "CXX=g++ -std=c++17 -Wall -Wextra -static -Iengine -finput-charset=UTF-8 -fexec-charset=UTF-8"
%CXX% -c engine/vm.cpp -o build/vm.o || exit /b 1
%CXX% -c engine/snapshot.cpp -o build/snapshot.o || exit /b 1
%CXX% tests/check.cpp build/vm.o build/snapshot.o -o build/check_vm.exe || exit /b 1
build\check_vm.exe || exit /b 1
gcc -std=c11 -c core.c -o build/original.o || exit /b 1
%CXX% demo.cpp storage.cpp build/original.o -o build/vm.exe || exit /b 1
%CXX% cli.cpp build/vm.o build/snapshot.o -o build/paging.exe || exit /b 1
