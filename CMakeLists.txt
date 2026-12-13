cmake_minimum_required(VERSION 4.0)

project(KernelMPC5566 C CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(LIBRARIES_DIR	    ${CMAKE_SOURCE_DIR}/libs)

include(FetchContent)
include(cmake/Runtime.cmake)

FetchContent_Declare(
    EmbeddedIOServices
    GIT_REPOSITORY https://github.com/FL0WL0W/EmbeddedIOServices
    GIT_TAG        main
    GIT_PROGRESS   TRUE
    GIT_SHALLOW    TRUE
    SOURCE_DIR     ${LIBRARIES_DIR}/EmbeddedIOServices
)

FetchContent_MakeAvailable(EmbeddedIOServices)
target_link_libraries(EmbeddedIOServices PUBLIC e200_runtime)

set(EmbeddedIOServicesHardwareAbstraction_Path "${embeddedioservices_SOURCE_DIR}/HardwareAbstractions/MPC5xxx")
include_directories(${EmbeddedIOServicesHardwareAbstraction_Path}/include)
set(EmbeddedIOServiceHardwareAbstraction_SRCS
    ${EmbeddedIOServicesHardwareAbstraction_Path}/src/MPC5xxxSystemClockService.cpp
    ${EmbeddedIOServicesHardwareAbstraction_Path}/src/MPC55xxSystemClockService.cpp
    ${EmbeddedIOServicesHardwareAbstraction_Path}/src/MPC5xxxFlexCAN2Service.cpp
    ${EmbeddedIOServicesHardwareAbstraction_Path}/src/MPC5xxxSPIService.cpp
)

include_directories(${CMAKE_SOURCE_DIR}/include)
file(GLOB_RECURSE SRCS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.cpp)
# Board-specific code must never be linked into the other ECU's image.
list(FILTER SRCS EXCLUDE REGEX "/(WatchdogE78|WatchdogE39|ON20845-007Device)\\.cpp$")

set(KERNEL_VARIANTS "E78;E39" CACHE STRING "Kernel variants: E78, E39 (also E39A)")
set(MPC5566_LINKER_SCRIPT "${CMAKE_SOURCE_DIR}/MPC5566_RAM.ld")
set(selected_variants ${KERNEL_VARIANTS})
list(TRANSFORM selected_variants REPLACE "^E39A$" "E39")
list(REMOVE_DUPLICATES selected_variants)
if(NOT selected_variants)
    message(FATAL_ERROR "KERNEL_VARIANTS must select E78, E39, or both")
endif()
foreach(variant IN LISTS selected_variants)
    if(variant STREQUAL "E78")
        # Preserve the existing E78 target and artifact paths.
        set(kernel_target firmware.elf)
        set(kernel_dir "${CMAKE_CURRENT_BINARY_DIR}")
        set(watchdog_sources src/WatchdogE78.cpp src/ON20845-007Device.cpp)
    elseif(variant STREQUAL "E39")
        set(kernel_target firmware-e39.elf)
        set(kernel_dir "${CMAKE_CURRENT_BINARY_DIR}/E39")
        set(watchdog_sources src/WatchdogE39.cpp)
    else()
        message(FATAL_ERROR "Unknown kernel variant: ${variant}")
    endif()
    file(MAKE_DIRECTORY "${kernel_dir}")
    add_executable(${kernel_target}
        ${EmbeddedIOServiceHardwareAbstraction_SRCS} ${SRCS}
        ${watchdog_sources} startup_mpc5566.S)
    set_target_properties(${kernel_target} PROPERTIES
        LINK_DEPENDS "${MPC5566_LINKER_SCRIPT}"
        RUNTIME_OUTPUT_DIRECTORY "${kernel_dir}"
        OUTPUT_NAME firmware.elf)
    target_compile_definitions(${kernel_target} PRIVATE MPC5566 ECU_${variant})
    target_link_libraries(${kernel_target} EmbeddedIOServices)
    target_link_options(${kernel_target} PRIVATE "-Wl,-Map,${kernel_dir}/firmware.map")
    if(variant STREQUAL "E39")
        target_link_options(${kernel_target} PRIVATE "LINKER:--defsym,E39_RAM_LAYOUT=1")
    endif()

    set(hex_file "${kernel_dir}/Kernel-${variant}.hex")
    set(bin_file "${kernel_dir}/Kernel-${variant}.bin")
    add_custom_command(TARGET ${kernel_target} POST_BUILD
        COMMAND "${CMAKE_OBJCOPY}" -O ihex $<TARGET_FILE:${kernel_target}> "${hex_file}"
        COMMAND "${CMAKE_OBJCOPY}" -O binary $<TARGET_FILE:${kernel_target}> "${bin_file}"
        COMMAND "${CMAKE_SIZE}" $<TARGET_FILE:${kernel_target}>
        BYPRODUCTS "${hex_file}" "${bin_file}"
        VERBATIM)
endforeach()
