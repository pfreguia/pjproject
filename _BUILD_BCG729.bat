@echo off

REM Preparazione delle librerie BCG729 per PjSip
REM --------------------------------------------
REM Scaricare il progetto BCG729 più recente in una directory allo stesso
REM livello di PjSip. Esempio:
REM - progetto PjSip in:
REM   Visual Studio 2022\Projects\pjproject-2.17\
REM - progetto BCG729 in:
REM   Visual Studio 2022\Projects\bcg729\
REM Copiare questo file nella directory principale del progetto PjSip.  
REM Aprire un Developer Command Prompt; portarsi nella directory principale di
REM PjSip; eseguire lo script.
REM Lo script prepara tutti i file di BCG729 che sono necessari a PjSip nella
REM directory di PjSip third_party\bcg729.
REM
REM   bcg729\
REM    ├─ decoder.h
REM    ├─ encoder.h
REM    └─ lib\
REM        ├─ Win32\
REM        │   ├─ Debug\
REM        │   │   ├─ bcg729.lib
REM        │   │   └─ bcg729.pdb
REM        │   └─ Debug-Static\
REM        │   │   ├─ bcg729.lib
REM        │   │   └─ bcg729.pdb
REM        │   ├─ Release\
REM        │   │   └─ bcg729.lib
REM        │   └─ Release-Static\
REM        │       └─ bcg729.lib
REM        └─ x64\
REM            ├─ Debug\
REM            │   ├─ bcg729.lib
REM            │   └─ bcg729.pdb
REM            └─ Debug-Static\
REM            │   ├─ bcg729.lib
REM            │   └─ bcg729.pdb
REM            ├─ Release\
REM            │   └─ bcg729.lib
REM            └─ Release-Static\
REM                └─ bcg729.lib
REM 
REM Con tale struttura dei file è abbastanza semplice creare nei progetti di
REM Visual Studio dei riferimenti dinamici con proprietà dell'ambiente stesso;
REM ad esempio: 
REM ..\third_party\bcg729\lib\$(Platform)\$(Configuration)\bcg729.lib

REM ====================================
REM  Creazione delle directory per PjSip
REM ====================================
rmdir /s/q third_party\bcg729
mkdir third_party\bcg729\lib\Win32\Debug
mkdir third_party\bcg729\lib\Win32\Debug-Static
mkdir third_party\bcg729\lib\Win32\Release
mkdir third_party\bcg729\lib\Win32\Release-Static
mkdir third_party\bcg729\lib\x64\Debug
mkdir third_party\bcg729\lib\x64\Debug-Static
mkdir third_party\bcg729\lib\x64\Release
mkdir third_party\bcg729\lib\x64\Release-Static

REM ===================================================
REM  Posizionamento nella directory del progetto BCG729
REM ===================================================
cd ..\bcg729

REM ==========================
REM  Copia dei file di include
REM ==========================
xcopy include\bcg729\decoder.h ..\pjproject-2.17\third_party\bcg729\
xcopy include\bcg729\encoder.h ..\pjproject-2.17\third_party\bcg729\

REM ============================
REM  Win32 Debug  (/MTd)
REM ============================
mkdir build_win32_debug
cd build_win32_debug
cmake -G "Visual Studio 17 2022" -A Win32 ^
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebug ^
  ..
cmake --build . --config Debug
xcopy src\Debug\bcg729.* ..\..\pjproject-2.17\third_party\bcg729\lib\Win32\Debug
xcopy src\Debug\bcg729.* ..\..\pjproject-2.17\third_party\bcg729\lib\Win32\Debug-Static
cd ..

REM ============================
REM  Win32 Release (/MT)
REM ============================
mkdir build_win32_release
cd build_win32_release
cmake -G "Visual Studio 17 2022" -A Win32 ^
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded ^
  ..
cmake --build . --config Release
xcopy src\Release\bcg729.* ..\..\pjproject-2.17\third_party\bcg729\lib\Win32\Release
xcopy src\Release\bcg729.* ..\..\pjproject-2.17\third_party\bcg729\lib\Win32\Release-Static
cd ..

REM ============================
REM  x64 Debug  (/MTd)
REM ============================
mkdir build_x64_debug
cd build_x64_debug
cmake -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebug ^
  ..
cmake --build . --config Debug
xcopy src\Debug\bcg729.* ..\..\pjproject-2.17\third_party\bcg729\lib\x64\Debug
xcopy src\Debug\bcg729.* ..\..\pjproject-2.17\third_party\bcg729\lib\x64\Debug-Static
cd ..

REM ============================
REM  x64 Release (/MT)
REM ============================
mkdir build_x64_release
cd build_x64_release
cmake -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded ^
  ..
cmake --build . --config Release
xcopy src\Release\bcg729.* ..\..\pjproject-2.17\third_party\bcg729\lib\x64\Release
xcopy src\Release\bcg729.* ..\..\pjproject-2.17\third_party\bcg729\lib\x64\Release-Static
cd ..

cd ..\pjproject-2.17


