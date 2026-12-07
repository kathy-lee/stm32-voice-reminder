cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME firmware)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
    ${CMAKE_SOURCE_DIR}/../codec/pcm_dac.c
    ${CMAKE_SOURCE_DIR}/../codec/ima_adpcm.c
    ${CMAKE_SOURCE_DIR}/../codec/player.c
    ${CMAKE_SOURCE_DIR}/../codec/crc.c
    ${CMAKE_SOURCE_DIR}/../codec/dataset.c
    ${CMAKE_SOURCE_DIR}/../codec/frame.c
    ${CMAKE_SOURCE_DIR}/../codec/updater.c
    ${CMAKE_SOURCE_DIR}/Core/Src/storage.c
)

# Flash sectors 6-7 (0x08040000-0x0807FFFF) hold the uploaded dataset, so the
# firmware must stay in sectors 0-5. CubeMX may rewrite the linker script on
# regeneration; refuse to build if the 256K limit has been lost.
file(READ ${CMAKE_SOURCE_DIR}/STM32F446xx_FLASH.ld LINKER_SCRIPT)
if(NOT LINKER_SCRIPT MATCHES "FLASH \\(rx\\)[ \t]*:[ \t]*ORIGIN[ \t]*=[ \t]*0x8000000,[ \t]*LENGTH[ \t]*=[ \t]*256K")
    message(FATAL_ERROR
        "STM32F446xx_FLASH.ld: FLASH LENGTH must be 256K (dataset in sectors 6-7).\n"
        "Restore it, e.g. with: git checkout -- STM32F446xx_FLASH.ld")
endif()

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
    ${CMAKE_SOURCE_DIR}/../codec
)

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx

    # Add user defined libraries
)
