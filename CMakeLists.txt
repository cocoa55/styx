cmake_minimum_required(VERSION 3.28)
project(styx LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(STYX_SANITIZE "Build with ASan/UBSan (-fno-sanitize-recover=all)" OFF)

find_program(LAKE lake REQUIRED)
find_program(LEAN lean REQUIRED)
execute_process(COMMAND ${LEAN} --print-prefix OUTPUT_VARIABLE LEAN_PREFIX
                OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(LEAN_LIBDIR ${LEAN_PREFIX}/lib/lean)
find_library(LEAN_SHARED leanshared PATHS ${LEAN_LIBDIR} NO_DEFAULT_PATH REQUIRED)

file(GLOB_RECURSE STYX_LEAN_SRCS CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/Styx/*.lean ${PROJECT_SOURCE_DIR}/StyxTest/*.lean
  ${PROJECT_SOURCE_DIR}/StyxCodegen/*.lean ${PROJECT_SOURCE_DIR}/StyxCodegen/*.hpp)
set(STYX_IR_DIR ${PROJECT_SOURCE_DIR}/.lake/build/ir)
set(STYX_IR_C
  ${STYX_IR_DIR}/Styx.c
  ${STYX_IR_DIR}/Styx/Lcg.c
  ${STYX_IR_DIR}/Styx/WireCodec.c
  ${STYX_IR_DIR}/Styx/Spec.c
  ${STYX_IR_DIR}/Styx/RingBuffer.c)
set(STYX_GEN_DIR ${CMAKE_BINARY_DIR}/gen)
set(STYX_GEN_HPP
  ${STYX_GEN_DIR}/ring_buffer_contract.hpp
  ${STYX_GEN_DIR}/ring_buffer_harness.hpp)
add_custom_command(
  OUTPUT ${STYX_IR_C} ${STYX_GEN_HPP}
  COMMAND ${LAKE} build
  COMMAND ${LAKE} exe styx-codegen Styx.RingBuffer.spec ${STYX_GEN_DIR}
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  DEPENDS ${PROJECT_SOURCE_DIR}/Styx.lean ${STYX_LEAN_SRCS}
          ${PROJECT_SOURCE_DIR}/lakefile.toml ${PROJECT_SOURCE_DIR}/lean-toolchain
  COMMENT "lake build (proofs + C emission) and styx-codegen"
  VERBATIM)

add_library(styx_hardening INTERFACE)
target_compile_options(styx_hardening INTERFACE
  -Wall -Wextra -Werror
  -fstack-protector-strong
  $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=3>)
if(UNIX AND NOT APPLE)
  target_compile_options(styx_hardening INTERFACE -fstack-clash-protection)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    target_compile_options(styx_hardening INTERFACE -fcf-protection=full)
  endif()
  target_link_options(styx_hardening INTERFACE
    -Wl,-z,relro,-z,now,-z,noexecstack -Wl,--as-needed)
endif()
if(STYX_SANITIZE)
  target_compile_options(styx_hardening INTERFACE
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(styx_hardening INTERFACE -fsanitize=address,undefined)
endif()

add_library(styx_ffi_bridge SHARED ffi/styx_ffi_bridge.c ${STYX_IR_C})
target_include_directories(styx_ffi_bridge PUBLIC ffi PRIVATE ${LEAN_PREFIX}/include)
target_link_libraries(styx_ffi_bridge PRIVATE styx_hardening ${LEAN_SHARED})
set_source_files_properties(${STYX_IR_C} PROPERTIES
  GENERATED ON
  COMPILE_OPTIONS "-w;-ffunction-sections;-fdata-sections")
if(APPLE)
  set(STYX_RPATH_LIB "@loader_path")
  set(STYX_RPATH_BIN "@loader_path/../lib")
else()
  set(STYX_RPATH_LIB "$ORIGIN")
  set(STYX_RPATH_BIN "$ORIGIN/../lib")
endif()
set_target_properties(styx_ffi_bridge PROPERTIES
  C_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON
  BUILD_RPATH ${LEAN_LIBDIR}
  INSTALL_RPATH "${STYX_RPATH_LIB}")
if(UNIX AND NOT APPLE)
  target_link_options(styx_ffi_bridge PRIVATE
    $<$<NOT:$<BOOL:${STYX_SANITIZE}>>:-Wl,--no-undefined> -Wl,--gc-sections
    -Wl,--version-script=${PROJECT_SOURCE_DIR}/ffi/styx_ffi_bridge.map)
  set_property(TARGET styx_ffi_bridge APPEND PROPERTY
    LINK_DEPENDS ${PROJECT_SOURCE_DIR}/ffi/styx_ffi_bridge.map)
endif()

add_executable(styx_m0 cpp/main.cpp)
target_compile_options(styx_m0 PRIVATE -Wconversion -Wsign-conversion)
target_link_libraries(styx_m0 PRIVATE styx_hardening styx_ffi_bridge)
set_target_properties(styx_m0 PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  INSTALL_RPATH "${STYX_RPATH_BIN}")
if(UNIX AND NOT APPLE)
  target_link_options(styx_m0 PRIVATE -pie)
endif()

add_executable(styx_m0_mutant cpp/main.cpp)
target_compile_definitions(styx_m0_mutant PRIVATE STYX_M0_MUTANT)
target_link_libraries(styx_m0_mutant PRIVATE styx_hardening styx_ffi_bridge)

enable_testing()
add_test(NAME m0_differential COMMAND styx_m0)
add_test(NAME m0_mutant_is_caught COMMAND styx_m0_mutant)
set_tests_properties(m0_mutant_is_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "styx m0: [1-9][0-9]* mismatch"
  FAIL_REGULAR_EXPRESSION "AddressSanitizer|UndefinedBehaviorSanitizer")

foreach(variant IN ITEMS ring_buffer_test ring_buffer_mutant)
  add_executable(styx_${variant} cpp/ring_buffer_test.cpp ${STYX_GEN_HPP})
  target_include_directories(styx_${variant} PRIVATE cpp ${STYX_GEN_DIR})
  target_compile_options(styx_${variant} PRIVATE -stdlib=libc++ -Wconversion -Wsign-conversion)
  target_link_options(styx_${variant} PRIVATE -stdlib=libc++)
  target_link_libraries(styx_${variant} PRIVATE styx_hardening)
endforeach()
target_compile_definitions(styx_ring_buffer_mutant PRIVATE STYX_M2_MUTANT)

add_test(NAME m2_ring_buffer_conformance COMMAND styx_ring_buffer_test)
add_test(NAME m2_mutant_is_caught COMMAND styx_ring_buffer_mutant)
set_tests_properties(m2_mutant_is_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "styx m2: [1-9][0-9]* mismatch"
  FAIL_REGULAR_EXPRESSION "AddressSanitizer|UndefinedBehaviorSanitizer")

include(GNUInstallDirs)
install(TARGETS styx_m0 RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS styx_ffi_bridge LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES ${LEAN_SHARED} DESTINATION ${CMAKE_INSTALL_LIBDIR})
