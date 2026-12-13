if (NOT TARGET pico_fatfs_for_custom)

    add_subdirectory(pio/spi pio_spi)

    # for applications with customized FatFs: everything of pico_fatfs except for FatFs itself
    # the application provides ff.c, ffsystem.c, ffunicode.c, and ff.h, diskio.h, ffconf.h on the include path
    add_library(pico_fatfs_for_custom INTERFACE)

    target_sources(pico_fatfs_for_custom INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/tf_card.c
        ${CMAKE_CURRENT_LIST_DIR}/diskio_dispatch.c
    )

    target_include_directories(pico_fatfs_for_custom INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}
    )

    target_link_libraries(pico_fatfs_for_custom INTERFACE
        pico_stdlib
        hardware_clocks
        hardware_pio
        hardware_spi
        pio_spi
    )

    # for usual applications: FatFs R0.15 included
    add_library(pico_fatfs INTERFACE)

    target_sources(pico_fatfs INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/fatfs/ff.c
        ${CMAKE_CURRENT_LIST_DIR}/fatfs/ffsystem.c
        ${CMAKE_CURRENT_LIST_DIR}/fatfs/ffunicode.c
    )

    target_include_directories(pico_fatfs INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/fatfs
        ${CMAKE_CURRENT_LIST_DIR}/fatfs/conf
    )

    target_link_libraries(pico_fatfs INTERFACE
        pico_fatfs_for_custom
    )

    # SDIO (4-bit SD bus by PIO + DMA), linked in addition to pico_fatfs or pico_fatfs_for_custom
    add_library(pico_fatfs_sdio INTERFACE)

    pico_generate_pio_header(pico_fatfs_sdio ${CMAKE_CURRENT_LIST_DIR}/sdio/sdio.pio)

    target_sources(pico_fatfs_sdio INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/sdio/sdio_card.c
        ${CMAKE_CURRENT_LIST_DIR}/sdio/sdio_diskio.c
    )

    target_include_directories(pico_fatfs_sdio INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/sdio
    )

    target_compile_definitions(pico_fatfs_sdio INTERFACE
        PICO_FATFS_SDIO=1
    )

    target_link_libraries(pico_fatfs_sdio INTERFACE
        pico_fatfs_for_custom
        pico_stdlib
        hardware_clocks
        hardware_dma
        hardware_pio
    )
endif()
