####################################################################################
## Copyright 2014-2025(c) Analog Devices, Inc. All rights reserved.
##
## An ADI specific BSD license, which can be found in the top level directory
## of this repository (LICENSE.txt), and also on-line at:
## https://github.com/analogdevicesinc/jesd-eye-scan-gtk/blob/main/LICENSE.txt
####################################################################################

cmake_minimum_required(VERSION 3.10)
# Default version
set(DEFAULT_PROJECT_VERSION "0.3.0")
# Use provided version, or default
if(NOT DEFINED PROJECT_VERSION)
    set(PROJECT_VERSION "${DEFAULT_PROJECT_VERSION}" CACHE STRING "Full project version (MAJOR.MINOR.PATCH)")
endif()

# Split into components
string(REPLACE "." ";" VERSION_LIST ${PROJECT_VERSION})

# Extract version components
list(GET VERSION_LIST 0 PROJECT_VERSION_MAJOR)
list(GET VERSION_LIST 1 PROJECT_VERSION_MINOR)
list(GET VERSION_LIST 2 PROJECT_VERSION_PATCH)

set(PROJECT_VERSION_DEB "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}")
message(STATUS "Using Debian compatible version: ${PROJECT_VERSION_DEB}")

project(jesd-eye-scan-gtk LANGUAGES C)

# Set C standard
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Default build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Compiler flags to match Makefile
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g -O2 -Wall")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,--export-dynamic")

# Find required packages
find_package(PkgConfig REQUIRED)

# Find GTK3
option(USE_JESD_EYE_SCAN "Enable jesd_eye_scan support" ON)
if(USE_JESD_EYE_SCAN)
    pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
    set(JESD_EYE_SCAN_TARGET jesd_eye_scan)
endif()

# Find ncurses
option(USE_JESD_STATUS "Enable jesd_status support" ON)
if(USE_JESD_STATUS)
    find_library(NCURSES_LIBRARY ncurses REQUIRED)
    set(JESD_STATUS_TARGET jesd_status)
endif()

# jesd204_topology (no external dependencies)
option(USE_JESD204_TOPOLOGY "Enable jesd204_topology support" ON)
if(USE_JESD204_TOPOLOGY)
    set(JESD204_TOPOLOGY_TARGET jesd204_topology)
endif()

if(NOT USE_JESD_STATUS AND NOT USE_JESD_EYE_SCAN AND NOT USE_JESD204_TOPOLOGY)
	message(SEND_ERROR "Cannot disable all targets!")
endif()

# Optional libiio support
option(USE_LIBIIO "Enable libiio support" OFF)
if(USE_LIBIIO)
    pkg_check_modules(LIBIIO REQUIRED libiio)
    add_definitions(-DUSE_LIBIIO)
endif()

# Include directories
if(USE_JESD_EYE_SCAN)
	include_directories(${GTK3_INCLUDE_DIRS})
endif()

if(USE_LIBIIO)
    include_directories(${LIBIIO_INCLUDE_DIRS})
endif()

# Link directories  
if(USE_JESD_EYE_SCAN)
	link_directories(${GTK3_LIBRARY_DIRS})
endif()

if(USE_LIBIIO)
    link_directories(${LIBIIO_LIBRARY_DIRS})
endif()

# Add compiler flags
if(USE_JESD_EYE_SCAN)
	add_definitions(${GTK3_CFLAGS_OTHER})
endif()

# Common source files
set(COMMON_SOURCES jesd_common.c jesd_common.h)
# Eye scan decoding, BER extrapolation and export (no GTK dependency)
set(EYE_MATH_SOURCES jesd_eye_math.c jesd_eye_math.h)

# jesd_status executable
if(USE_JESD_STATUS)
    add_executable(${JESD_STATUS_TARGET} jesd_status.c ${COMMON_SOURCES})
    target_link_libraries(jesd_status ${NCURSES_LIBRARY})
    if(USE_LIBIIO)
        target_link_libraries(jesd_status ${LIBIIO_LIBRARIES})
    endif()
endif()

# jesd_eye_scan executable
if(USE_JESD_EYE_SCAN)
    find_package(Threads REQUIRED)
    add_executable(${JESD_EYE_SCAN_TARGET} jesd_eye_scan.c jesd_eye_scan.h
                   jesd_eye_headless.c ${EYE_MATH_SOURCES} ${COMMON_SOURCES})
    target_link_libraries(jesd_eye_scan ${GTK3_LIBRARIES} m Threads::Threads)
    if(USE_LIBIIO)
        target_link_libraries(jesd_eye_scan ${LIBIIO_LIBRARIES})
    endif()
endif()

# jesd204_topology executable (standalone, no external dependencies)
if(USE_JESD204_TOPOLOGY)
    add_executable(${JESD204_TOPOLOGY_TARGET} jesd204_topology.c)
endif()

# Unit tests (ctest)
option(BUILD_TESTS "Build the unit tests" ON)
if(BUILD_TESTS)
    enable_testing()
    add_executable(test_eye_math tests/test_eye_math.c ${EYE_MATH_SOURCES}
                   ${COMMON_SOURCES})
    target_include_directories(test_eye_math PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_eye_math m)
    if(USE_LIBIIO)
        target_link_libraries(test_eye_math ${LIBIIO_LIBRARIES})
    endif()
    add_test(NAME eye_math COMMAND test_eye_math)

    if(USE_JESD_EYE_SCAN)
        # Headless mode must fail cleanly when the device does not exist
        add_test(NAME headless_missing_device
                 COMMAND jesd_eye_scan -p ${CMAKE_CURRENT_BINARY_DIR}/no-such-root
                         --device none --out ${CMAKE_CURRENT_BINARY_DIR}/none)
        set_tests_properties(headless_missing_device PROPERTIES WILL_FAIL TRUE)

        # End to end capture on a fake sysfs tree (needs gnuplot for the PNG)
        find_program(GNUPLOT_EXECUTABLE gnuplot)
        if(GNUPLOT_EXECUTABLE)
            add_test(NAME headless_fake_sysfs
                     COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/headless_fake_sysfs.sh
                             $<TARGET_FILE:test_eye_math> $<TARGET_FILE:jesd_eye_scan>
                             ${CMAKE_CURRENT_BINARY_DIR}/headless_fake_sysfs)
        endif()
    endif()

    if(USE_JESD_STATUS)
        # Aurora GTM status rendering in a pseudo terminal
        find_program(SCRIPT_EXECUTABLE script)
        find_program(TIMEOUT_EXECUTABLE timeout)
        if(SCRIPT_EXECUTABLE AND TIMEOUT_EXECUTABLE)
            add_test(NAME jesd_status_gtm
                     COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/jesd_status_gtm.sh
                             $<TARGET_FILE:test_eye_math> $<TARGET_FILE:jesd_status>
                             ${CMAKE_CURRENT_BINARY_DIR}/jesd_status_gtm)
        endif()
    endif()
endif()

# Set default install prefix to match Makefile
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "/usr/local" CACHE PATH "Install prefix" FORCE)
endif()

# Install targets
install(TARGETS ${JESD_STATUS_TARGET} ${JESD_EYE_SCAN_TARGET} ${JESD204_TOPOLOGY_TARGET}
    RUNTIME DESTINATION bin
)

if(USE_JESD_EYE_SCAN)
    install(FILES jesd.glade
        DESTINATION share/jesd-eye-scan-gtk/
    )

    install(FILES icons/ADIlogo.png
        DESTINATION share/jesd-eye-scan-gtk/
    )

    # Configure desktop file with correct install prefix
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/jesd_eye_scan.desktop.in"
        "${CMAKE_CURRENT_BINARY_DIR}/jesd_eye_scan.desktop"
        @ONLY
    )

    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/jesd_eye_scan.desktop"
        DESTINATION share/applications/
    )
endif()

# Add custom clean target to match Makefile behavior
add_custom_target(clean-extra
    COMMAND ${CMAKE_COMMAND} -E remove -f *.png *.eye
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Removing additional generated files"
)

option(ENABLE_PACKAGING "Create .deb packages via 'make package'" OFF)
if(ENABLE_PACKAGING)
	if(${CMAKE_SYSTEM_NAME} MATCHES "Linux")
		include(${CMAKE_CURRENT_SOURCE_DIR}/cmake_linux_packaging.cmake)
	endif()
endif()



