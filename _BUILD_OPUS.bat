@echo off

REM Preparazione delle librerie OPUS per PjSip
REM ------------------------------------------
REM Scaricare il progetto OPUS più recente in una directory allo stesso livello
REM di PjSip. Esempio:
REM - progetto PjSip in:
REM   Visual Studio 2022\Projects\pjproject-2.17\
REM - progetto OPUS in:
REM   Visual Studio 2022\Projects\opus-1.6.1\
REM Copiare questo file nella directory principale del progetto PjSip.  
REM Aprire un Developer Command Prompt; portarsi nella directory principale di
REM PjSip; eseguire lo script.
REM Lo script prepara tutti i file di OPUS che sono necessari a PjSip nella
REM directory di PjSip third_party\opus.
REM
REM   opus\
REM    ├─ opus.h
REM    ├─ opus_types.h
REM    ├─ opus_defines.h
REM    └─ lib\
REM        ├─ Win32\
REM        │   ├─ Debug\
REM        │   │   ├─ opus.lib
REM        │   │   └─ opus.pdb
REM        │   └─ Debug-Static\
REM        │   │   ├─ opus.lib
REM        │   │   └─ opus.pdb
REM        │   ├─ Release\
REM        │   │   └─ opus.lib
REM        │   └─ Release-Static\
REM        │       └─ opus.lib
REM        └─ x64\
REM            ├─ Debug\
REM            │   ├─ opus.lib
REM            │   └─ opus.pdb
REM            └─ Debug-Static\
REM            │   ├─ opus.lib
REM            │   └─ opus.pdb
REM            ├─ Release\
REM            │   └─ opus.lib
REM            └─ Release-Static\
REM                └─ opus.lib
REM 
REM Con tale struttura dei file è abbastanza semplice creare nei progetti di
REM Visual Studio dei riferimenti dinamici con proprietà dell'ambiente stesso;
REM ad esempio: 
REM ..\third_party\opus\lib\$(Platform)\$(Configuration)\opus.lib

REM ====================================
REM  Creazione delle directory per PjSip
REM ====================================
rmdir /s/q third_party\opus
mkdir third_party\opus\lib\Win32\Debug
mkdir third_party\opus\lib\Win32\Debug-Static
mkdir third_party\opus\lib\Win32\Release
mkdir third_party\opus\lib\Win32\Release-Static
mkdir third_party\opus\lib\x64\Debug
mkdir third_party\opus\lib\x64\Debug-Static
mkdir third_party\opus\lib\x64\Release
mkdir third_party\opus\lib\x64\Release-Static

REM =================================================
REM  Posizionamento nella directory del progetto OPUS
REM =================================================
cd ..\opus-1.6.1

REM ==========================
REM  Copia dei file di include
REM ==========================
xcopy include\opus.h ..\pjproject-2.17\third_party\opus\
xcopy include\opus_types.h ..\pjproject-2.17\third_party\opus\
xcopy include\opus_defines.h ..\pjproject-2.17\third_party\opus\

REM ============================
REM  Win32 Debug  (/MTd)
REM ============================
mkdir build_win32_debug
cd build_win32_debug
cmake -G "Visual Studio 17 2022" -A Win32 ^
  -DOPUS_STATIC_RUNTIME=ON ^
  -DBUILD_SHARED_LIBS=OFF ^
  -DOPUS_BUILD_TESTING=OFF ^
  ..
cmake --build . --config Debug
xcopy Debug\opus.* ..\..\pjproject-2.17\third_party\opus\lib\Win32\Debug
xcopy Debug\opus.* ..\..\pjproject-2.17\third_party\opus\lib\Win32\Debug-Static
cd ..

REM ============================
REM  Win32 Release (/MT)
REM ============================
mkdir build_win32_release
cd build_win32_release
cmake -G "Visual Studio 17 2022" -A Win32 ^
  -DOPUS_STATIC_RUNTIME=ON ^
  -DBUILD_SHARED_LIBS=OFF ^
  -DOPUS_BUILD_TESTING=OFF ^
  ..
cmake --build . --config Release
xcopy Release\opus.* ..\..\pjproject-2.17\third_party\opus\lib\Win32\Release
xcopy Release\opus.* ..\..\pjproject-2.17\third_party\opus\lib\Win32\Release-Static
cd ..

REM ============================
REM  x64 Debug  (/MTd)
REM ============================
mkdir build_x64_debug
cd build_x64_debug
cmake -G "Visual Studio 17 2022" -A x64 ^
  -DOPUS_STATIC_RUNTIME=ON ^
  -DBUILD_SHARED_LIBS=OFF ^
  -DOPUS_BUILD_TESTING=OFF ^
  ..
cmake --build . --config Debug
xcopy Debug\opus.* ..\..\pjproject-2.17\third_party\opus\lib\x64\Debug
xcopy Debug\opus.* ..\..\pjproject-2.17\third_party\opus\lib\x64\Debug-Static
cd ..

REM ============================
REM  x64 Release (/MT)
REM ============================
mkdir build_x64_release
cd build_x64_release
cmake -G "Visual Studio 17 2022" -A x64 ^
  -DOPUS_STATIC_RUNTIME=ON ^
  -DBUILD_SHARED_LIBS=OFF ^
  -DOPUS_BUILD_TESTING=OFF ^
  ..
cmake --build . --config Release
xcopy Release\opus.* ..\..\pjproject-2.17\third_party\opus\lib\x64\Release
xcopy Release\opus.* ..\..\pjproject-2.17\third_party\opus\lib\x64\Release-Static
cd ..

cd ..\pjproject-2.17


