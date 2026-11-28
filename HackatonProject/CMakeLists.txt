cmake_minimum_required(VERSION 3.15)
project(DualPresenceHarness C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(harness
    main.c
    sensors.c
    config.c
    audit.c
    flipper_serial.c
    aes_crypt.c
)

if(MSVC)
    target_compile_options(harness PRIVATE /W4 /D_CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(harness PRIVATE -Wall -Wextra)
endif()

target_link_libraries(harness PRIVATE bthprops user32)
