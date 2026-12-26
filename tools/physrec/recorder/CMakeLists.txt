# The physrec recorder for the original THPS3.exe / THPS4.exe: 32-bit (the games are), built on its own -
# tools/physrec/build_recorder.cmd. MSVC (the DLL's guarded reads use __try / __except).
cmake_minimum_required(VERSION 3.24)
project(physrec_recorder CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>") # (no runtime DLLs beside the game)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "physrec recorder: build it 32-bit (the games are 32-bit) - tools/physrec/build_recorder.cmd")
endif()

string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
add_compile_definitions(_CRT_SECURE_NO_WARNINGS)

add_library(physrec_hook SHARED physrec_hook.cpp physrec_fields.cpp twin_side.cpp twin_spots.cpp twin_thug1.cpp twin_thps.cpp)
target_compile_options(physrec_hook PRIVATE /W4 /EHa)
target_include_directories(physrec_hook PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/devtools) # twin_channel.h (shared with the game)
target_link_libraries(physrec_hook PRIVATE winmm shell32 user32 gdi32 ole32 windowscodecs)

add_executable(physrec_inject physrec_inject.cpp)
target_compile_options(physrec_inject PRIVATE /W4 /EHsc)

add_executable(physrec_fields_check physrec_fields_check.cpp physrec_fields.cpp)
target_compile_options(physrec_fields_check PRIVATE /EHsc)

# the field lists beside the DLL
foreach(list thps3.fields thps4.fields thug2.fields thug1.fields)
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/${list} ${CMAKE_CURRENT_BINARY_DIR}/${list} COPYONLY)
endforeach()
