cmake_minimum_required(VERSION 3.16)
project(BenchtopExample LANGUAGES CXX)

option(BUILD_CLIENT "Build the workstation example" ON)
option(BUILD_SERVER "Build the instrument example" ON)
set(BENCHTOP_SDK "" CACHE PATH "Installed benchtop-host 2.0.0 SDK prefix")
if(NOT BUILD_CLIENT AND NOT BUILD_SERVER)
    message(FATAL_ERROR "Enable BUILD_CLIENT or BUILD_SERVER")
endif()

# Keep Qt dependency include guards in one scope (Qt 6.5 MinGW entry point).
macro(add_endpoint target package)
    if(NOT TARGET ${package}::${package})
        if(NOT BENCHTOP_SDK)
            message(FATAL_ERROR "Set -DBENCHTOP_SDK=<SDK prefix> or build the root project with -DBENCHTOP_EXAMPLES=ON")
        endif()
        # Allow a target SDK outside the cross compiler's sysroot, including static dependencies.
        set(InstrumentProtocol_DIR "${BENCHTOP_SDK}/lib/cmake/InstrumentProtocol")
        set(${package}_DIR "${BENCHTOP_SDK}/lib/cmake/${package}")
        find_package(${package} 2.0.0 EXACT CONFIG REQUIRED NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    endif()
    add_executable(${target} ${target}.cpp)
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_link_libraries(${target} PRIVATE ${package}::${package})
    get_target_property(kind ${package}::${package} TYPE)
    if(WIN32 AND kind STREQUAL "SHARED_LIBRARY")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:${package}::${package}>" "$<TARGET_FILE_DIR:${target}>"
            VERBATIM)
    endif()
endmacro()

if(BUILD_CLIENT)
    add_endpoint(client InstrumentClient)
endif()
if(BUILD_SERVER)
    add_endpoint(server InstrumentServer)
endif()

if(BENCHTOP_TESTS AND BUILD_CLIENT AND BUILD_SERVER AND
   CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    set(smoke_options "")
    if(NOT BENCHTOP_ENABLE_SERIAL)
        list(APPEND smoke_options --tcp-only)
    endif()
    add_test(NAME bench_examples COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/smoke.py" $<TARGET_FILE:server> $<TARGET_FILE:client> ${smoke_options})
    set_tests_properties(bench_examples PROPERTIES TIMEOUT 120)
endif()
