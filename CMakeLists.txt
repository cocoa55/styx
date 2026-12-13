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

# ---- Lean toolchain (build/test time only) --------------------------------
find_program(LAKE lake REQUIRED)
find_program(LEAN lean REQUIRED)
execute_process(COMMAND ${LEAN} --print-prefix OUTPUT_VARIABLE LEAN_PREFIX
                OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(LEAN_LIBDIR ${LEAN_PREFIX}/lib/lean)
find_library(LEAN_SHARED leanshared PATHS ${LEAN_LIBDIR} NO_DEFAULT_PATH REQUIRED)

file(GLOB_RECURSE STYX_LEAN_SRCS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/Styx/*.lean)
set(STYX_IR_DIR ${PROJECT_SOURCE_DIR}/.lake/build/ir)
set(STYX_IR_C
  ${STYX_IR_DIR}/Styx.c
  ${STYX_IR_DIR}/Styx/Lcg.c
  ${STYX_IR_DIR}/Styx/WireCodec.c
  ${STYX_IR_DIR}/Styx/Spec.c
  ${STYX_IR_DIR}/Styx/RingBuffer.c)
add_custom_command(
  OUTPUT ${STYX_IR_C}
  COMMAND ${LAKE} build
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  DEPENDS ${PROJECT_SOURCE_DIR}/Styx.lean ${STYX_LEAN_SRCS}
          ${PROJECT_SOURCE_DIR}/lakefile.toml ${PROJECT_SOURCE_DIR}/lean-toolchain
  COMMENT "lake build (proofs + C emission)"
  VERBATIM)

# ---- Hardening ------------------------------------------------------------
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

# ---- C ABI bridge: Lean-emitted C + styx_ffi_bridge.c -> one shared lib ----
add_library(styx_ffi_bridge SHARED ffi/styx_ffi_bridge.c ${STYX_IR_C})
target_include_directories(styx_ffi_bridge PUBLIC ffi PRIVATE ${LEAN_PREFIX}/include)
target_link_libraries(styx_ffi_bridge PRIVATE styx_hardening ${LEAN_SHARED})
set_source_files_properties(${STYX_IR_C} PROPERTIES
  GENERATED ON
  # Lean's emitted C is not ours to lint; keep its warnings out of -Werror.
  COMPILE_OPTIONS "-w")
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
    # Sanitizer runtimes are only linked into the executable, so shared libs see them as undefined.
    $<$<NOT:$<BOOL:${STYX_SANITIZE}>>:-Wl,--no-undefined> -Wl,--gc-sections
    -Wl,--version-script=${PROJECT_SOURCE_DIR}/ffi/styx_ffi_bridge.map)
  set_property(TARGET styx_ffi_bridge APPEND PROPERTY
    LINK_DEPENDS ${PROJECT_SOURCE_DIR}/ffi/styx_ffi_bridge.map)
endif()

# ---- C++23 consumer (zero Lean headers) -----------------------------------
add_executable(styx_m0 cpp/main.cpp)
target_compile_options(styx_m0 PRIVATE -Wconversion -Wsign-conversion)
target_link_libraries(styx_m0 PRIVATE styx_hardening styx_ffi_bridge)
set_target_properties(styx_m0 PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  INSTALL_RPATH "${STYX_RPATH_BIN}")
if(UNIX AND NOT APPLE)
  target_link_options(styx_m0 PRIVATE -pie)
endif()

# Mutant with a wrong increment: the differential check must reject it.
add_executable(styx_m0_mutant cpp/main.cpp)
target_compile_definitions(styx_m0_mutant PRIVATE STYX_M0_MUTANT)
target_link_libraries(styx_m0_mutant PRIVATE styx_hardening styx_ffi_bridge)

enable_testing()
add_test(NAME m0_differential COMMAND styx_m0)
add_test(NAME m0_mutant_is_caught COMMAND styx_m0_mutant)
set_tests_properties(m0_mutant_is_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "styx m0: [1-9][0-9]* mismatch"
  FAIL_REGULAR_EXPRESSION "AddressSanitizer|UndefinedBehaviorSanitizer")

include(GNUInstallDirs)
install(TARGETS styx_m0 RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS styx_ffi_bridge LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES ${LEAN_SHARED} DESTINATION ${CMAKE_INSTALL_LIBDIR})
