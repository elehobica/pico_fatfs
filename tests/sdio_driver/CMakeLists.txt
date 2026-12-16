cmake_minimum_required(VERSION 3.13)

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

set(PROJECT_NAME "pico_fatfs_sdio_driver" C CXX ASM)
project(${PROJECT_NAME})
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

add_subdirectory(../.. pico_fatfs)

add_executable(${PROJECT_NAME}
    main.cpp
    fatfs_bench.cpp
)

pico_enable_stdio_usb(${PROJECT_NAME} 1)
pico_enable_stdio_uart(${PROJECT_NAME} 1)

target_link_libraries(${PROJECT_NAME}
    pico_stdlib
    pico_fatfs
    pico_fatfs_sdio
)

target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra)
# vendored FatFs is not modified: ffunicode.c of R0.16 has variables unused with code page 932
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/../../fatfs/ffunicode.c PROPERTIES COMPILE_OPTIONS -Wno-unused-variable)

pico_add_extra_outputs(${PROJECT_NAME})
