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

    echo Using Cygwin 64 gcc compiler...
        gcc -Wall -Wextra -std=c11 -O2 -DDEBUG -D_WIN32 -pthread -Iinclude -c src/lfqueue.c -o lfqueue.o
        echo Build successful! Binary created: lfqueue.o
        set BUILD_SUCCESS=1
    ) else (
        echo Error: Failed to build queue.o
        exit /b 1
    )
)
