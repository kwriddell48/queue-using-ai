@echo off
cls
REM Build script for Windows using Cygwin 64 compiler (gcc)

set BUILD_SUCCESS=0

REM Check for gcc (Cygwin 64)
REM Best general: -O3 -flto -march=native
REM Safer: -O2 -flto
REM GCC/Clang: add -DDEBUG

REM Ensure Cygwin is on PATH
echo %PATH% | find /I "C:\cygwin64\bin" >nul
if %ERRORLEVEL% neq 0 (
    set "PATH=C:\cygwin64\bin;%PATH%"
)

where gcc >nul 2>&1
if %ERRORLEVEL% == 0 (
    echo Removing old object files
    rm -f -v lfqueue.o
    echo Using Cygwin 64 gcc compiler...lfqueue.o
        rem production
        gcc -Wall -Wextra -std=c11 -O0 -latomic -DDEBUG -D_WIN32 -pthread -Iinclude -c src/lfqueue.c -o lfqueue.o
        rem debug   
        rem gcc -Wall -Wextra -std=c11 -O0 -flto -latomic -DDEBUG -D_WIN32 -pthread -Iinclude ^
        REM lign-functions=64 -falign-loops=64 -falign-jumps=64 -o lfqueue.o
        echo Build successful! Binary created: lfqueue.o !!!!!!!!!!!!!!!!!!!!!!!!!!
        set BUILD_SUCCESS=1
    ) else (
        echo Error: Failed to build queue.o
        exit /b 1
    )
 
if %ERRORLEVEL% == 0 (
    echo Removing old object files
    rm -f -v simple_test.o
    rm -f -v simple_test.exe
    echo Using Cygwin 64 gcc compiler...test_simple.exe
        gcc -Wall -Wextra -std=c11 -O2 -DDEBUG -D_WIN32 -pthread -Iinclude -latomic -c src/simple_test.c -o simple_test.o
        echo linking simple_test.exe
        gcc -Wall -Wextra -std=c11 -O2 -DDEBUG -D_WIN32 -pthread -Iinclude simple_test.o lfqueue.o -o simple_test.exe
        echo Build successful! Binary created: simple_test.exe !!!!!!!!!!!!!!!!!!!!!!!!!!
        set BUILD_SUCCESS=1
    ) else (
        echo Error: Failed to build simple_test.o
        exit /b 1
    )
if %ERRORLEVEL% == 0 (
    echo Removing old object files
    rm -f -v demo.o
    rm -f -v demo.exe
    echo Using Cygwin 64 gcc compiler...demo.exe
        gcc -Wall -Wextra -std=c11 -O2 -DDEBUG -D_WIN32 -pthread -Iinclude -latomic -c src/demo.c -o demo.o 
        echo Build successful! Binary created: demo.o !!!!!!!!!!!!!!!!!!!!!!!!!!
        gcc -Wall -Wextra -std=c11 -O2 -DDEBUG -D_WIN32 -pthread -Iinclude demo.o lfqueue.o -o demo.exe
        echo Build successful! Binary created: demo.exe
        set BUILD_SUCCESS=1
    ) else (
        echo Error: Failed to build demo.exe
        exit /b 1
    )        
)
