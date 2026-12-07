# Host build: compiles the portable firmware modules for the PC and runs
# their tests. The STM32 firmware itself is built from the CubeMX project.
cmake_minimum_required(VERSION 3.20)
project(voice_reminder_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror)

add_library(ima_adpcm STATIC codec/ima_adpcm.c)
target_include_directories(ima_adpcm PUBLIC codec)

enable_testing()
add_executable(test_ima_adpcm tests/host/test_ima_adpcm.c)
target_link_libraries(test_ima_adpcm PRIVATE ima_adpcm)
target_compile_definitions(test_ima_adpcm PRIVATE
    VECTOR_DIR="${CMAKE_SOURCE_DIR}/tests/vectors")
add_test(NAME ima_adpcm COMMAND test_ima_adpcm)

add_library(pcm_dac STATIC codec/pcm_dac.c)
target_include_directories(pcm_dac PUBLIC codec)

add_executable(test_pcm_dac tests/host/test_pcm_dac.c)
target_link_libraries(test_pcm_dac PRIVATE pcm_dac)
add_test(NAME pcm_dac COMMAND test_pcm_dac)

add_library(player STATIC codec/player.c)
target_include_directories(player PUBLIC codec)
target_link_libraries(player PUBLIC ima_adpcm pcm_dac)

add_executable(test_player tests/host/test_player.c)
target_link_libraries(test_player PRIVATE player)
add_test(NAME player COMMAND test_player)

add_library(crc STATIC codec/crc.c)
target_include_directories(crc PUBLIC codec)

add_executable(test_crc tests/host/test_crc.c)
target_link_libraries(test_crc PRIVATE crc)
add_test(NAME crc COMMAND test_crc)

add_library(dataset STATIC codec/dataset.c)
target_include_directories(dataset PUBLIC codec)
target_link_libraries(dataset PUBLIC crc)

add_executable(test_dataset tests/host/test_dataset.c)
target_link_libraries(test_dataset PRIVATE dataset)
target_compile_definitions(test_dataset PRIVATE
    VECTOR_DIR="${CMAKE_SOURCE_DIR}/tests/vectors")
add_test(NAME dataset COMMAND test_dataset)

add_library(frame STATIC codec/frame.c)
target_include_directories(frame PUBLIC codec)
target_link_libraries(frame PUBLIC crc)

add_executable(test_frame tests/host/test_frame.c)
target_link_libraries(test_frame PRIVATE frame)
add_test(NAME frame COMMAND test_frame)

add_library(updater STATIC codec/updater.c)
target_include_directories(updater PUBLIC codec)
target_link_libraries(updater PUBLIC dataset frame)

add_executable(test_updater tests/host/test_updater.c)
target_link_libraries(test_updater PRIVATE updater)
target_compile_definitions(test_updater PRIVATE
    VECTOR_DIR="${CMAKE_SOURCE_DIR}/tests/vectors")
add_test(NAME updater COMMAND test_updater)
