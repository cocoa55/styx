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
option(STYX_UPSTREAM "Fetch pinned upstream C++ libraries and check them against their specs" ON)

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
set(STYX_SPECS Styx.RingBuffer Styx.OrderBook Styx.Allocator Styx.Inbox Styx.Upstream.SpscQueue Styx.Upstream.LruCache Styx.Upstream.MpmcQueue Styx.Upstream.ReaderWriterQueue)
set(STYX_GEN_DIR ${CMAKE_BINARY_DIR}/gen)
set(STYX_IR_C)
foreach(mod IN ITEMS Styx Styx.Oracle Styx.Linearize Styx.Explain Styx.Ffi Styx.Lcg Styx.WireCodec Styx.Spec Styx.Stream Styx.Parser ${STYX_SPECS})
  string(REPLACE "." "/" path ${mod})
  list(APPEND STYX_IR_C ${STYX_IR_DIR}/${path}.c)
endforeach()
set(STYX_ORACLES)
set(STYX_GEN_HPP)
set(STYX_CODEGEN_COMMANDS)
foreach(mod IN LISTS STYX_SPECS)
  string(REGEX REPLACE "^.*\\." "" base ${mod})
  string(REGEX REPLACE "([^_])([A-Z])" "\\1_\\2" snake ${base})
  string(REGEX REPLACE "([^_])([A-Z])" "\\1_\\2" snake ${snake})
  string(TOLOWER ${snake} snake)
  list(APPEND STYX_ORACLES ${snake})
  list(APPEND STYX_GEN_HPP ${STYX_GEN_DIR}/${snake}_contract.hpp ${STYX_GEN_DIR}/${snake}_harness.hpp)
  list(APPEND STYX_CODEGEN_COMMANDS COMMAND ${LAKE} exe styx-codegen ${mod}.spec ${STYX_GEN_DIR})
endforeach()
add_custom_command(
  OUTPUT ${STYX_IR_C} ${STYX_GEN_HPP}
  COMMAND ${LAKE} build
  ${STYX_CODEGEN_COMMANDS}
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  DEPENDS ${PROJECT_SOURCE_DIR}/Styx.lean ${STYX_LEAN_SRCS}
          ${PROJECT_SOURCE_DIR}/lakefile.toml ${PROJECT_SOURCE_DIR}/lean-toolchain
  COMMENT "lake build (proofs + C emission) and styx-codegen"
  VERBATIM)

add_library(styx_hardening_nosan INTERFACE)
target_compile_options(styx_hardening_nosan INTERFACE
  -Wall -Wextra -Werror
  -fstack-protector-strong
  -D_GLIBCXX_ASSERTIONS
  -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE
  $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=3 -ftrivial-auto-var-init=zero>)
if(UNIX AND NOT APPLE)
  target_compile_options(styx_hardening_nosan INTERFACE -fstack-clash-protection)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    target_compile_options(styx_hardening_nosan INTERFACE -fcf-protection=full)
  endif()
  target_link_options(styx_hardening_nosan INTERFACE
    -Wl,-z,relro,-z,now,-z,noexecstack -Wl,--as-needed)
endif()
add_library(styx_hardening INTERFACE)
target_link_libraries(styx_hardening INTERFACE styx_hardening_nosan)
if(STYX_SANITIZE)
  target_compile_options(styx_hardening INTERFACE
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(styx_hardening INTERFACE -fsanitize=address,undefined)
endif()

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

add_library(styx_ir STATIC ${STYX_IR_C})
target_include_directories(styx_ir PRIVATE ${LEAN_PREFIX}/include)
target_link_libraries(styx_ir PRIVATE styx_hardening_nosan)
set_target_properties(styx_ir PROPERTIES C_VISIBILITY_PRESET hidden POSITION_INDEPENDENT_CODE ON)

function(styx_lean_library name map)
  add_library(${name} SHARED ffi/styx_ffi_bridge.c ${ARGN})
  target_link_libraries(${name} PRIVATE styx_ir)
  target_include_directories(${name} PUBLIC ffi PRIVATE ${LEAN_PREFIX}/include)
  target_link_libraries(${name} PRIVATE styx_hardening_nosan ${LEAN_SHARED})
  set_target_properties(${name} PROPERTIES
    C_VISIBILITY_PRESET hidden
    POSITION_INDEPENDENT_CODE ON
    BUILD_RPATH ${LEAN_LIBDIR}
    INSTALL_RPATH "${STYX_RPATH_LIB}")
  if(UNIX AND NOT APPLE)
    target_link_options(${name} PRIVATE
      $<$<NOT:$<BOOL:${STYX_SANITIZE}>>:-Wl,--no-undefined> -Wl,--gc-sections
      -Wl,--version-script=${PROJECT_SOURCE_DIR}/ffi/${map})
    set_property(TARGET ${name} APPEND PROPERTY LINK_DEPENDS ${PROJECT_SOURCE_DIR}/ffi/${map})
  elseif(APPLE)
    target_link_options(${name} PRIVATE -Wl,-dead_strip -Wl,-undefined,dynamic_lookup)
  endif()
endfunction()

styx_lean_library(styx_ffi_bridge styx_ffi_bridge.map)

foreach(oracle IN LISTS STYX_ORACLES)
  styx_lean_library(styx_oracle_${oracle} styx_oracle.map ffi/styx_oracle.c)
  target_compile_definitions(styx_oracle_${oracle} PRIVATE STYX_ORACLE=${oracle})
endforeach()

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

foreach(variant IN ITEMS order_book_test order_book_mutant)
  add_executable(styx_${variant} cpp/order_book_test.cpp ${STYX_GEN_HPP})
  target_include_directories(styx_${variant} PRIVATE cpp ${STYX_GEN_DIR})
  target_compile_options(styx_${variant} PRIVATE -stdlib=libc++ -Wconversion -Wsign-conversion)
  target_link_options(styx_${variant} PRIVATE -stdlib=libc++)
  target_link_libraries(styx_${variant} PRIVATE styx_hardening)
endforeach()
target_compile_definitions(styx_order_book_mutant PRIVATE STYX_M4_CAPACITY_MUTANT)

foreach(variant IN ITEMS inbox_test inbox_mutant)
  add_executable(styx_${variant} cpp/inbox_test.cpp ${STYX_GEN_HPP})
  target_include_directories(styx_${variant} PRIVATE cpp ${STYX_GEN_DIR})
  target_compile_options(styx_${variant} PRIVATE -stdlib=libc++ -Wconversion -Wsign-conversion)
  target_link_options(styx_${variant} PRIVATE -stdlib=libc++)
  target_link_libraries(styx_${variant} PRIVATE styx_hardening)
endforeach()
target_compile_definitions(styx_inbox_mutant PRIVATE STYX_M5_MUTANT)

add_test(NAME m2_ring_buffer_conformance COMMAND styx_ring_buffer_test)
add_test(NAME m2_mutant_is_caught COMMAND styx_ring_buffer_mutant)
set_tests_properties(m2_mutant_is_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "styx m2: [1-9][0-9]* mismatch"
  FAIL_REGULAR_EXPRESSION "AddressSanitizer|UndefinedBehaviorSanitizer")

find_program(STYX_CLANG_TIDY NAMES clang-tidy-20 clang-tidy REQUIRED)
execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-resource-dir OUTPUT_VARIABLE STYX_CLANG_RESOURCE_DIR
                OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
if(APPLE)
  set(STYX_LIBSTDCXX "")
  set(STYX_FUZZER_RT "${STYX_CLANG_RESOURCE_DIR}/lib/darwin/libclang_rt.fuzzer_osx.a")
  set(STYX_SHLIB_EXT ".dylib")
else()
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=libstdc++.so.6 OUTPUT_VARIABLE STYX_LIBSTDCXX
                  OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  set(STYX_FUZZER_RT "${STYX_CLANG_RESOURCE_DIR}/lib/linux/libclang_rt.fuzzer-x86_64.a")
  set(STYX_SHLIB_EXT ".so")
endif()

add_executable(styx cpp/styx_cli.cpp)
target_compile_options(styx PRIVATE -Wconversion -Wsign-conversion)
target_link_libraries(styx PRIVATE styx_hardening)
target_compile_definitions(styx PRIVATE
  STYX_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  STYX_BUILD_DIR="${CMAKE_BINARY_DIR}"
  STYX_LAKE="${LAKE}"
  STYX_CXX="${CMAKE_CXX_COMPILER}"
  STYX_CC="${CMAKE_C_COMPILER}"
  STYX_LEAN_INCLUDE="${LEAN_PREFIX}/include"
  STYX_IR_LIB="$<TARGET_FILE:styx_ir>"
  STYX_CLANG_TIDY="${STYX_CLANG_TIDY}"
  STYX_LEAN_LIBDIR="${LEAN_LIBDIR}"
  STYX_FUZZER_RT="${STYX_FUZZER_RT}"
  STYX_LIBSTDCXX="${STYX_LIBSTDCXX}"
  STYX_SHLIB_EXT="${STYX_SHLIB_EXT}")
foreach(oracle IN LISTS STYX_ORACLES)
  add_dependencies(styx styx_oracle_${oracle})
endforeach()

add_executable(styx_runtime_ranges_test cpp/runtime_ranges_test.cpp)
target_compile_options(styx_runtime_ranges_test PRIVATE -stdlib=libc++ -Wconversion -Wsign-conversion)
target_link_options(styx_runtime_ranges_test PRIVATE -stdlib=libc++)
add_test(NAME m5_ranges_check_list_elements COMMAND styx_runtime_ranges_test)

add_executable(styx_oracle_abi_test cpp/oracle_abi_test.cpp ${STYX_GEN_HPP})
target_include_directories(styx_oracle_abi_test PRIVATE cpp ${STYX_GEN_DIR})
target_compile_options(styx_oracle_abi_test PRIVATE -stdlib=libc++ -Wconversion -Wsign-conversion)
target_link_options(styx_oracle_abi_test PRIVATE -stdlib=libc++)
target_link_libraries(styx_oracle_abi_test PRIVATE styx_hardening styx_oracle_ring_buffer)

add_executable(styx_allocator_linearize_abi_test cpp/allocator_linearize_abi_test.cpp ${STYX_GEN_HPP})
target_include_directories(styx_allocator_linearize_abi_test PRIVATE cpp ${STYX_GEN_DIR})
target_compile_options(styx_allocator_linearize_abi_test PRIVATE -stdlib=libc++ -Wconversion -Wsign-conversion)
target_link_options(styx_allocator_linearize_abi_test PRIVATE -stdlib=libc++)
target_link_libraries(styx_allocator_linearize_abi_test PRIVATE styx_hardening styx_oracle_allocator)

set(STYX_CHECK_RB check Styx.RingBuffer.spec --impl ${PROJECT_SOURCE_DIR}/cpp/ring_buffer.hpp
    --type styx::ring_buffer::RingBuffer)
add_test(NAME m3_oracle_abi COMMAND styx_oracle_abi_test)
add_test(NAME cli_rejects_out_of_range_runs COMMAND styx check Styx.RingBuffer.spec --impl x.hpp --type T
         --runs 18446744073709551616)
add_test(NAME cli_rejects_signed_seed COMMAND styx check Styx.RingBuffer.spec --impl x.hpp --type T --seed -1)
set_tests_properties(cli_rejects_out_of_range_runs cli_rejects_signed_seed PROPERTIES
  PASS_REGULAR_EXPRESSION "styx check <Spec.decl>")
add_test(NAME m7_allocator_linearize_abi COMMAND styx_allocator_linearize_abi_test)
add_test(NAME m3_check_prng COMMAND styx ${STYX_CHECK_RB} --runs 3000 --work ${CMAKE_BINARY_DIR}/m3/prng)
add_test(NAME m3_check_prng_mutant_shrinks COMMAND styx ${STYX_CHECK_RB} -D STYX_M2_MUTANT
         --runs 3000 --work ${CMAKE_BINARY_DIR}/m3/mutant)
add_test(NAME m3_check_ub_mutant_shrinks COMMAND styx ${STYX_CHECK_RB} -D STYX_M3_UB_MUTANT
         --runs 3000 --work ${CMAKE_BINARY_DIR}/m3/ub)
add_test(NAME m3_check_throw_mutant_explains COMMAND styx ${STYX_CHECK_RB} -D STYX_M3_THROW_MUTANT
         --runs 3000 --work ${CMAKE_BINARY_DIR}/m3/throw)
add_test(NAME m3_oracle_crash_is_reported COMMAND styx check Deep.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/oracle_crash
         --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/oracle_crash/deep.hpp --type styx_test::Deep --backend prng --runs 300
         --max-ops 128 --work ${CMAKE_BINARY_DIR}/m3/oracle_crash)
set_tests_properties(m3_oracle_crash_is_reported PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 80, [0-9]+ ops -> shrunk to 41 op\\(s\\).*the implementation was not at fault")
add_test(NAME m3_impl_segv_keeps_trace COMMAND styx check Deep.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/oracle_crash
         --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/oracle_crash/deep.hpp --type styx_test::Deep -D DEEP_IMPL_SEGV
         --backend prng --runs 300 --max-ops 30 --work ${CMAKE_BINARY_DIR}/m3/impl_segv)
set_tests_properties(m3_impl_segv_keeps_trace PROPERTIES
  PASS_REGULAR_EXPRESSION "SUMMARY: AddressSanitizer: SEGV.*styx shrink: exit 7[78], [0-9]+ ops -> shrunk to 4 op\\(s\\)")
add_test(NAME m3_spec_input_feeds_adapter COMMAND styx check Csv.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input
         --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp --type styx_test::Csv --backend prng --runs 2000
         --work ${CMAKE_BINARY_DIR}/m3/spec_input)
set_tests_properties(m3_spec_input_feeds_adapter PROPERTIES PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok")
add_test(NAME m3_spec_input_explains_mutant COMMAND styx check Csv.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input
         --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp --type styx_test::Csv -D CSV_DROP_LAST_MUTANT
         --backend prng --runs 2000 --work ${CMAKE_BINARY_DIR}/m3/spec_input_mutant)
set_tests_properties(m3_spec_input_explains_mutant PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 1 op\\(s\\).*op 1  \\{ xs := \\[[0-9]+\\] \\}\n      input \"[0-9]+\"\n      spec  [0-9]+.*<-- diverges")
add_test(NAME m3_keep_going_reports_distinct_failures COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv -D CSV_DROP_LAST_MUTANT -D CSV_SEVEN_MUTANT --backend prng --runs 2000 --keep-going 2
         --work ${CMAKE_BINARY_DIR}/m3/keep_going)
set_tests_properties(m3_keep_going_reports_distinct_failures PROPERTIES
  PASS_REGULAR_EXPRESSION "failure group 1: Op: response .*op 1  { xs := \\[7\\] }.*also in group 1, possibly from another cause\n  [0-9]+.trace.min  [0-9]+x  { xs := \\[100\\] }.*styx: 2 distinct minimal failure\\(s\\) in 1 group\\(s\\)"
  FIXTURES_SETUP spec_known)
add_test(NAME m3_keep_going_separates_crash_from_mismatch COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv -D CSV_CRASH_MUTANT -D CSV_SEVEN_MUTANT --backend prng --runs 2000 --keep-going 2
         --work ${CMAKE_BINARY_DIR}/m3/keep_going_crash)
set_tests_properties(m3_keep_going_separates_crash_from_mismatch PROPERTIES
  PASS_REGULAR_EXPRESSION "most frequent first\n.*Op: response\n.*exit 79: crash or uncaught exception.*2 group\\(s\\)|most frequent first\n.*exit 79: crash or uncaught exception.*Op: response\n.*2 group\\(s\\)")
add_test(NAME m3_keep_going_keeps_failure_when_shrinking_crashes COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv -D CSV_DROP_LAST_MUTANT -D CSV_CRASH_ON_SHRINK_MUTANT --backend prng --runs 2000 --keep-going 3
         --work ${CMAKE_BINARY_DIR}/m3/keep_going_shrink_crash)
set_tests_properties(m3_keep_going_keeps_failure_when_shrinking_crashes PROPERTIES
  PASS_REGULAR_EXPRESSION "most frequent first\n.*Op: response\n.*styx: search incomplete")
add_test(NAME m3_keep_going_keeps_failure_when_shrinking_is_killed COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv -D CSV_DROP_LAST_MUTANT -D CSV_KILL_ON_SHRINK_MUTANT --backend prng --runs 2000 --keep-going 3
         --work ${CMAKE_BINARY_DIR}/m3/keep_going_shrink_kill)
set_tests_properties(m3_keep_going_keeps_failure_when_shrinking_is_killed PROPERTIES
  PASS_REGULAR_EXPRESSION "most frequent first\n.*Op: response\n.*styx: search incomplete")
add_test(NAME m3_keep_going_lists_failures_seen_while_shrinking_a_crash COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv -D CSV_ABORT_ABOVE_200_MUTANT --backend prng --runs 20 --keep-going 2
         --work ${CMAKE_BINARY_DIR}/m3/keep_going_side)
set_tests_properties(m3_keep_going_lists_failures_seen_while_shrinking_a_crash PROPERTIES
  PASS_REGULAR_EXPRESSION "exit 79: crash or uncaught exception.*seen only while shrinking.*side-1.trace  Op: response")
add_test(NAME m3_keep_going_groups_by_field_and_action COMMAND styx check Styx.OrderBook.spec --impl ${PROJECT_SOURCE_DIR}/cpp/order_book.hpp
         --type styx::order_book::OrderBook -D STYX_M4_MUTANT --backend prng --runs 2000 --keep-going 50
         --work ${CMAKE_BINARY_DIR}/m3/keep_going_fields)
set_tests_properties(m3_keep_going_groups_by_field_and_action PROPERTIES
  PASS_REGULAR_EXPRESSION "most frequent first\n.*limit: response.*cancel: response.*styx: [1-9][0-9]+ distinct minimal failure\\(s\\) in 11 group\\(s\\).*seen only while shrinking, not counted above.*side-[0-9]+.trace  ")
add_test(NAME m3_known_skips_failures COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv -D CSV_SEVEN_MUTANT --backend prng --runs 2000
         --known ${CMAKE_BINARY_DIR}/m3/keep_going/distinct --work ${CMAKE_BINARY_DIR}/m3/known)
set_tests_properties(m3_known_skips_failures PROPERTIES
  PASS_REGULAR_EXPRESSION "matches the Lean oracle\n.*[1-9][0-9]* traces hit known failures" FIXTURES_REQUIRED spec_known)
add_test(NAME m3_known_skips_failures_whose_shrink_crashes COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv -D CSV_DROP_LAST_MUTANT -D CSV_CRASH_ON_SHRINK_MUTANT --backend prng --runs 2000 --keep-going 3
         --known ${CMAKE_BINARY_DIR}/m3/keep_going/distinct --work ${CMAKE_BINARY_DIR}/m3/known_crash)
set_tests_properties(m3_known_skips_failures_whose_shrink_crashes PROPERTIES
  PASS_REGULAR_EXPRESSION "most frequent first\n  group 1  [0-9]+x  exit 79" FIXTURES_REQUIRED spec_known)
add_test(NAME m3_weight_reaches_long_streak COMMAND styx check Rare.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/generation --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/generation/rare.hpp --type styx_test::Rare --backend prng --runs 2000 -D RARE_STREAK_MUTANT
         --work ${CMAKE_BINARY_DIR}/m3/streak)
set_tests_properties(m3_weight_reaches_long_streak PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 16 op\\(s\\).*failure class fail: response")
add_test(NAME m3_favor_reaches_boundary_value COMMAND styx check Rare.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/generation --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/generation/rare.hpp --type styx_test::Rare --backend prng --runs 2000 -D RARE_BOUNDARY_MUTANT
         --work ${CMAKE_BINARY_DIR}/m3/boundary)
set_tests_properties(m3_favor_reaches_boundary_value PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 1 op\\(s\\).*Op.tap 3000")
add_test(NAME m3_favor_outside_range_is_rejected COMMAND styx check Outside.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/generation --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/generation/rare.hpp --type T
         --work ${CMAKE_BINARY_DIR}/m3/outside)
set_tests_properties(m3_favor_outside_range_is_rejected PROPERTIES
  PASS_REGULAR_EXPRESSION "cpp_favor value 11 of field `ms` is outside its cpp_range \\(0, 10\\)")
add_test(NAME m3_shrinker_picks_simpler_constructor COMMAND styx check Query.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/generation --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/generation/query.hpp
         --type styx_test::Query -D QUERY_NOT_NULL_MUTANT --backend prng --runs 2000 --work ${CMAKE_BINARY_DIR}/m3/simpler)
set_tests_properties(m3_shrinker_picks_simpler_constructor PROPERTIES
  PASS_REGULAR_EXPRESSION "constructor `new` of `Query.Op` is `OpNew_` in C\\+\\+.*op 1  Op.scan \\(Filter.one \\(Cond.isNull true\\)\\)")
add_test(NAME m3_favor_reaches_structure_field COMMAND styx check Query.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/generation --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/generation/query.hpp
         --type styx_test::Query -D QUERY_BOUNDS_MUTANT --backend prng --runs 20 --work ${CMAKE_BINARY_DIR}/m3/favor_field)
set_tests_properties(m3_favor_reaches_structure_field PROPERTIES
  PASS_REGULAR_EXPRESSION "Op.within { low := 0, high := 77 }")
add_test(NAME m3_unboxed_state COMMAND styx check Query.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/generation --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/generation/query.hpp
         --type styx_test::Query --backend prng --runs 2000 --work ${CMAKE_BINARY_DIR}/m3/unboxed)
set_tests_properties(m3_unboxed_state PROPERTIES
  PASS_REGULAR_EXPRESSION "[1-9][0-9]* traces were refused at setup, so none of their actions ran\n.*gate 4/4 differential fuzz: ok")
add_test(NAME m3_leaves_old_trace COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --backend prng --runs 2000 -D CSV_SEVEN_MUTANT --work ${CMAKE_BINARY_DIR}/m3/reuse_old_trace)
set_tests_properties(m3_leaves_old_trace PROPERTIES PASS_REGULAR_EXPRESSION "xs :=" FIXTURES_SETUP old_trace)
add_test(NAME m3_known_class_skips_failures COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --backend prng --runs 2000
         -D CSV_SEVEN_MUTANT --known-class "Op: response" --work ${CMAKE_BINARY_DIR}/m3/known_class)
set_tests_properties(m3_known_class_skips_failures PROPERTIES
  PASS_REGULAR_EXPRESSION "[1-9][0-9]* traces skipped by --known-class: Op: response.*gate 4/4 differential fuzz: ok" FIXTURES_SETUP reuse_first)
add_test(NAME m3_known_class_is_not_a_side_failure COMMAND styx check Limit.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/limit.hpp
         --type styx_test::Limit --backend prng --runs 200 --keep-going 5 -D LIMIT_ZERO_MUTANT -D LIMIT_CORRECT
         --known-class "seek: response (spec true, impl false)" --work ${CMAKE_BINARY_DIR}/m3/known_class_side)
set_tests_properties(m3_known_class_is_not_a_side_failure PROPERTIES
  PASS_REGULAR_EXPRESSION "traces skipped by --known-class" FAIL_REGULAR_EXPRESSION "seen only while shrinking")
add_test(NAME m3_startup_crash_never_shows_old_trace COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --backend prng --runs 2000 -D CSV_STARTUP_MUTANT --work ${CMAKE_BINARY_DIR}/m3/reuse_old_trace)
set_tests_properties(m3_startup_crash_never_shows_old_trace PROPERTIES
  PASS_REGULAR_EXPRESSION "gate 4/4 differential fuzz: FAILED" FAIL_REGULAR_EXPRESSION "xs :=" FIXTURES_REQUIRED old_trace)
add_test(NAME m3_unchanged_check_reuses_build COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --backend prng --runs 2000
         -D CSV_SEVEN_MUTANT --work ${CMAKE_BINARY_DIR}/m3/known_class)
set_tests_properties(m3_unchanged_check_reuses_build PROPERTIES
  PASS_REGULAR_EXPRESSION "compile: ok \\(unchanged since the last run\\).*lint: ok \\(unchanged since the last run\\).*{ xs := \\[7\\] }"
  FIXTURES_REQUIRED reuse_first FIXTURES_SETUP reuse_second)
add_test(NAME m3_changed_check_rebuilds COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --backend prng --runs 2000
         --work ${CMAKE_BINARY_DIR}/m3/known_class)
set_tests_properties(m3_changed_check_rebuilds PROPERTIES
  PASS_REGULAR_EXPRESSION "compile: ok\n.*lint: ok\n.*gate 4/4 differential fuzz: ok" FIXTURES_REQUIRED "reuse_first;reuse_second")
add_test(NAME m3_silent_spec_is_not_a_failure COMMAND styx check Gap.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/gap.hpp --type styx_test::Gap --backend prng --runs 2000
         --work ${CMAKE_BINARY_DIR}/m3/gap)
set_tests_properties(m3_silent_spec_is_not_a_failure PROPERTIES
  PASS_REGULAR_EXPRESSION "1 difference\\(s\\) where the spec says the docs are silent; not failures\n  [1-9][0-9]*x  divide: response\n.*Op.divide 0 0 .*gate 4/4 differential fuzz: ok")
add_test(NAME m3_silent_relational_spec_is_not_a_failure COMMAND styx check GapRel.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/gap.hpp --type styx_test::Gap --backend prng --runs 2000 -D GAP_RELATIONAL
         --work ${CMAKE_BINARY_DIR}/m3/gap_rel)
set_tests_properties(m3_silent_relational_spec_is_not_a_failure PROPERTIES
  PASS_REGULAR_EXPRESSION "[1-9][0-9]*x  divide: response rejected.*gate 4/4 differential fuzz: ok")
add_test(NAME m3_silent_spec_still_catches_documented_bug COMMAND styx check Gap.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/gap.hpp --type styx_test::Gap --backend prng --runs 2000 -D GAP_DIVIDE_MUTANT --keep-going 5
         --work ${CMAKE_BINARY_DIR}/m3/gap_bug)
set_tests_properties(m3_silent_spec_still_catches_documented_bug PROPERTIES
  PASS_REGULAR_EXPRESSION "1 distinct minimal failure\\(s\\) in 1 group.*docs are silent")
add_test(NAME m3_silent_depends_on_state COMMAND styx check Gap.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/gap.hpp --type styx_test::Gap --backend prng --runs 2000 -D GAP_AFTER_RESET_MUTANT
         --work ${CMAKE_BINARY_DIR}/m3/gap_state)
set_tests_properties(m3_silent_depends_on_state PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 2 op\\(s\\).*op 1  Op.reset\n.*op 2  Op.divide 0 0\n")
add_test(NAME m3_diff_ignores_silent_spec COMMAND styx check Gap.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/gap.hpp
         --type styx_test::Gap --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/gap_zero.hpp --type-b styx_test::GapZero
         --runs 200 --work ${CMAKE_BINARY_DIR}/m3/gap_diff)
set_tests_properties(m3_diff_ignores_silent_spec PROPERTIES PASS_REGULAR_EXPRESSION "A breaks the spec, B matches the spec")
add_test(NAME m3_silent_spec_catches_bug_met_while_shrinking COMMAND styx check Limit.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/limit.hpp
         --type styx_test::Limit --backend prng --runs 200 --work ${CMAKE_BINARY_DIR}/m3/silent_limit)
set_tests_properties(m3_silent_spec_catches_bug_met_while_shrinking PROPERTIES
  PASS_REGULAR_EXPRESSION "gate 4/4 differential fuzz: FAILED.*op 1  Op.seek 33554432")
add_test(NAME m3_silent_spec_known_bug COMMAND styx check Limit.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/limit.hpp
         --type styx_test::Limit --backend prng --runs 200 -D LIMIT_ZERO_MUTANT -D LIMIT_CORRECT --keep-going 2
         --work ${CMAKE_BINARY_DIR}/m3/silent_known)
set_tests_properties(m3_silent_spec_known_bug PROPERTIES
  PASS_REGULAR_EXPRESSION "op 1  Op.seek 0.*1 distinct minimal failure" FIXTURES_SETUP silent_known)
add_test(NAME m3_silent_spec_catches_bug_beside_known COMMAND styx check Limit.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/limit.hpp
         --type styx_test::Limit --backend prng --runs 200 -D LIMIT_ZERO_MUTANT -D LIMIT_CORRECT
         -D LIMIT_INVARIANT_MUTANT --known ${CMAKE_BINARY_DIR}/m3/silent_known/distinct --work ${CMAKE_BINARY_DIR}/m3/silent_beside)
set_tests_properties(m3_silent_spec_catches_bug_beside_known PROPERTIES
  PASS_REGULAR_EXPRESSION "gate 4/4 differential fuzz: FAILED.*op 1  Op.seek 33554432" FIXTURES_REQUIRED silent_known)
add_test(NAME m3_silent_spec_catches_first_call_bug COMMAND styx check Limit.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/limit.hpp
         --type styx_test::Limit --backend prng --runs 200 -D LIMIT_FIRST_CALL_MUTANT -D LIMIT_CORRECT
         --work ${CMAKE_BINARY_DIR}/m3/silent_first_call)
set_tests_properties(m3_silent_spec_catches_first_call_bug PROPERTIES
  PASS_REGULAR_EXPRESSION "gate 4/4 differential fuzz: FAILED")
add_test(NAME m3_silent_spec_still_catches_crash COMMAND styx check Gap.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_silent/gap.hpp --type styx_test::Gap --backend prng --runs 2000 -D GAP_CRASH_MUTANT
         --work ${CMAKE_BINARY_DIR}/m3/gap_crash)
set_tests_properties(m3_silent_spec_still_catches_crash PROPERTIES
  PASS_REGULAR_EXPRESSION "exit 79.*Op.divide 0 0   \\(the docs don.t say")
add_test(NAME m3_edited_header_is_never_reused COMMAND ${CMAKE_COMMAND} -DSTYX=$<TARGET_FILE:styx> -DCXX=${CMAKE_CXX_COMPILER} -DAR=${CMAKE_AR}
         -DDATA=${PROJECT_SOURCE_DIR}/cpp/testdata/reuse -DDIR=${CMAKE_BINARY_DIR}/m3/reuse
         -P ${PROJECT_SOURCE_DIR}/cpp/testdata/reuse/reuse.cmake)
add_test(NAME m3_adapter_lint_is_strict_by_default COMMAND styx check Csv.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/adapter/sloppy.hpp --type styx_test::Sloppy --backend prng --runs 500
         --work ${CMAKE_BINARY_DIR}/m3/sloppy_strict)
set_tests_properties(m3_adapter_lint_is_strict_by_default PROPERTIES
  PASS_REGULAR_EXPRESSION "gate 3/4 safe-subset lint: FAILED")
add_test(NAME m3_adapter_flag_relaxes_lint COMMAND styx check Csv.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/adapter/sloppy.hpp --type styx_test::Sloppy --backend prng --runs 500 --adapter
         --work ${CMAKE_BINARY_DIR}/m3/sloppy)
set_tests_properties(m3_adapter_flag_relaxes_lint PROPERTIES
  PASS_REGULAR_EXPRESSION "gate 3/4 safe-subset lint: ok.*gate 4/4 differential fuzz: ok")
if(NOT APPLE)
  add_test(NAME m3_libstdcxx_has_move_only_function COMMAND styx check Csv.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/adapter/sloppy.hpp --type styx_test::Sloppy --fuzz-runs 2000 --runs 500 --adapter --stdlib libstdc++ -D SLOPPY_NEEDS_LIBSTDCXX
           --work ${CMAKE_BINARY_DIR}/m3/libstdcxx)
  set_tests_properties(m3_libstdcxx_has_move_only_function PROPERTIES
    PASS_REGULAR_EXPRESSION "gate 4/4 differential fuzz: ok")
endif()
add_test(NAME m5_out_of_tree_source_check COMMAND styx check Tally.spec --spec-root ${PROJECT_SOURCE_DIR}/examples/tally --impl ${PROJECT_SOURCE_DIR}/examples/tally/tally_linked.hpp
         --type example::LinkedTally --source ${PROJECT_SOURCE_DIR}/examples/tally/tally_c.c --runs 1000 --fuzz-runs 2000
         --work ${CMAKE_BINARY_DIR}/m5/oot_source)
set_tests_properties(m5_out_of_tree_source_check PROPERTIES
  PASS_REGULAR_EXPRESSION "gate 4/4 differential fuzz: ok")
foreach(known "" /distinct /undocumented)
  file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/m3/known_inside${known})
  add_test(NAME cli_rejects_known_inside_work${known} COMMAND styx check Styx.RingBuffer.spec --impl x.hpp --type T --keep-going 2
           --known ${CMAKE_BINARY_DIR}/m3/known_inside${known} --work ${CMAKE_BINARY_DIR}/m3/known_inside)
  set_tests_properties(cli_rejects_known_inside_work${known} PROPERTIES
    PASS_REGULAR_EXPRESSION "would be overwritten by this run")
endforeach()
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/m3/own_files/fuzz)
add_test(NAME cli_never_deletes_own_files COMMAND styx check Styx.RingBuffer.spec --impl x.hpp --type T
         --work ${CMAKE_BINARY_DIR}/m3/own_files)
set_tests_properties(cli_never_deletes_own_files PROPERTIES
  PASS_REGULAR_EXPRESSION "own_files/fuzz was not made by styx")
add_test(NAME cli_rejects_missing_include_dir COMMAND styx check Styx.RingBuffer.spec --impl x.hpp --type T -I no/such/dir
         --work ${CMAKE_BINARY_DIR}/m3/no_dir)
set_tests_properties(cli_rejects_missing_include_dir PROPERTIES
  PASS_REGULAR_EXPRESSION "include directory [^\n]*/no/such/dir not found")
add_test(NAME m3_known_keeps_failure_whose_shrink_is_killed COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv -D CSV_DROP_LAST_MUTANT -D CSV_KILL_ON_SHRINK_MUTANT --backend prng --runs 2000 --keep-going 3
         --known ${CMAKE_BINARY_DIR}/m3/keep_going/distinct --work ${CMAKE_BINARY_DIR}/m3/known_kill)
set_tests_properties(m3_known_keeps_failure_whose_shrink_is_killed PROPERTIES
  PASS_REGULAR_EXPRESSION "exit 137: stopped while shrinking a known failure\n.*styx: search incomplete" FIXTURES_REQUIRED spec_known)
add_test(NAME m3_diff_agreeing_impls COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp --type-b styx_test::Csv
         --runs 2000 --work ${CMAKE_BINARY_DIR}/m3/diff_agree)
set_tests_properties(m3_diff_agreeing_impls PROPERTIES PASS_REGULAR_EXPRESSION "agree" FIXTURES_SETUP diff_agree)
add_test(NAME m3_diff_never_reads_old_recording COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp --type-b styx_test::Csv
         -D CSV_STARTUP_MUTANT --runs 2000 --work ${CMAKE_BINARY_DIR}/m3/diff_agree)
set_tests_properties(m3_diff_never_reads_old_recording PROPERTIES
  PASS_REGULAR_EXPRESSION "A .csv.hpp. stopped before it ran a trace.*gate 4/4 cross-impl differential: FAILED" FIXTURES_REQUIRED diff_agree)
add_test(NAME m3_diff_finds_divergent_impl COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv_variant.hpp
         --type-b styx_test::CsvVariant --runs 2000 --work ${CMAKE_BINARY_DIR}/m3/diff_div)
set_tests_properties(m3_diff_finds_divergent_impl PROPERTIES
  PASS_REGULAR_EXPRESSION "diff shrink: [0-9]+ ops -> shrunk to 1 op\\(s\\).*B breaks the spec")
add_test(NAME m3_diff_keep_going_enumerates COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv_variant.hpp
         --type-b styx_test::CsvVariant --runs 4000 --keep-going 2 --work ${CMAKE_BINARY_DIR}/m3/diff_kg)
set_tests_properties(m3_diff_keep_going_enumerates PROPERTIES
  PASS_REGULAR_EXPRESSION "2 distinct divergence\\(s\\)" FIXTURES_SETUP diff_known)
add_test(NAME m3_diff_flags_shared_spec_break COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp --type-b styx_test::Csv
         -D CSV_SEVEN_MUTANT --runs 2000 --work ${CMAKE_BINARY_DIR}/m3/diff_shared)
set_tests_properties(m3_diff_flags_shared_spec_break PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 1 op\\(s\\).*[1-9][0-9]* traces where A \\(csv.hpp\\) and B \\(csv.hpp\\) agree with each other but both fail the check \\(exit 1\\). check the spec first")
add_test(NAME m3_diff_both_crash_is_reported COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp --type-b styx_test::Csv
         -D CSV_CRASH_MUTANT --runs 2000 --work ${CMAKE_BINARY_DIR}/m3/diff_crash)
set_tests_properties(m3_diff_both_crash_is_reported PROPERTIES
  PASS_REGULAR_EXPRESSION "the recording of both implementations stopped at trace [0-9]+.*both implementations fail on trace [0-9]+ \\(A exit 79, B exit 79\\).*shrunk to 1 op")
add_test(NAME m3_diff_known_skips_classes COMMAND styx check Csv.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv.hpp
         --type styx_test::Csv --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_input/csv_variant.hpp
         --type-b styx_test::CsvVariant --runs 4000 --keep-going 2 --known ${CMAKE_BINARY_DIR}/m3/diff_kg/distinct
         --work ${CMAKE_BINARY_DIR}/m3/diff_known)
set_tests_properties(m3_diff_known_skips_classes PROPERTIES
  PASS_REGULAR_EXPRESSION "[1-9][0-9]* traces hit known divergence classes" FIXTURES_REQUIRED diff_known)
add_test(NAME m1_codegen_recursion_is_summarized COMMAND styx check Recur.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_recursion --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_recursion/recur.hpp
         --type styx_test::Recur --backend prng --runs 50 --work ${CMAKE_BINARY_DIR}/m1/recur)
set_tests_properties(m1_codegen_recursion_is_summarized PROPERTIES
  PASS_REGULAR_EXPRESSION "#1-#[0-9]+ Recur.count \\([0-9]+ frames\\).*innermost function: Recur.count")
add_test(NAME m3_module_init_crash_is_reported COMMAND styx check Hoist.spec
         --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_recursion --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_recursion/hoist.hpp
         --type styx_test::Hoist --backend prng --runs 50 --work ${CMAKE_BINARY_DIR}/m3/hoist)
set_tests_properties(m3_module_init_crash_is_reported PROPERTIES
  PASS_REGULAR_EXPRESSION "crashed while loading the spec module.*exit 80, 0 ops")
add_test(NAME m3_check_libfuzzer COMMAND styx ${STYX_CHECK_RB} --backend libfuzzer --runs 20000
         --work ${CMAKE_BINARY_DIR}/m3/fuzz)
add_test(NAME m3_check_libfuzzer_mutant_shrinks COMMAND styx ${STYX_CHECK_RB} -D STYX_M2_MUTANT
         --backend libfuzzer --runs 200000 --work ${CMAKE_BINARY_DIR}/m3/fuzz_mutant)
set_tests_properties(m3_check_prng m3_check_libfuzzer PROPERTIES
  PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok")
set_tests_properties(m3_check_prng_mutant_shrinks m3_check_libfuzzer_mutant_shrinks PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 2 op\\(s\\).*minimal trace 0100000000000000000000000000000000000000000000000000 ")
set_tests_properties(m3_check_throw_mutant_explains PROPERTIES
  PASS_REGULAR_EXPRESSION "implementation threw std::logic_error: mutant.*exit 79, [0-9]+ ops -> shrunk to 3 op\\(s\\).*op 3  Op.pop\n      spec  Except.ok 0, observe [^\n]*\n      impl  \\(no output: crashed or threw here\\)   <-- diverges")
set_tests_properties(m3_check_ub_mutant_shrinks PROPERTIES
  PASS_REGULAR_EXPRESSION "exit 78, [0-9]+ ops -> shrunk to 1 op\\(s\\).*minimal trace 010000000000000000ffffffffffffff7f ")
set(STYX_CHECK_OB check Styx.OrderBook.spec --impl ${PROJECT_SOURCE_DIR}/cpp/order_book.hpp
    --type styx::order_book::OrderBook)
add_test(NAME m4_order_book_conformance COMMAND styx_order_book_test)
add_test(NAME m4_order_book_mutant_is_caught COMMAND styx_order_book_mutant)
set_tests_properties(m4_order_book_mutant_is_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "styx m4: [1-9][0-9]* mismatch"
  FAIL_REGULAR_EXPRESSION "AddressSanitizer|UndefinedBehaviorSanitizer")
add_test(NAME m4_check_prng COMMAND styx ${STYX_CHECK_OB} --runs 5000 --max-ops 128
         --work ${CMAKE_BINARY_DIR}/m4/prng)
add_test(NAME m4_check_libfuzzer COMMAND styx ${STYX_CHECK_OB} --backend libfuzzer --runs 30000
         --work ${CMAKE_BINARY_DIR}/m4/fuzz)
add_test(NAME m4_check_mutant_shrinks COMMAND styx ${STYX_CHECK_OB} -D STYX_M4_MUTANT --runs 5000
         --work ${CMAKE_BINARY_DIR}/m4/mutant)
set_tests_properties(m4_check_prng m4_check_libfuzzer PROPERTIES
  PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok")
set_tests_properties(m4_check_mutant_shrinks PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 1, [0-9]+ ops -> shrunk to [1-4] op\\(s\\)")
set(STYX_CHECK_INBOX check Styx.Inbox.spec --impl ${PROJECT_SOURCE_DIR}/cpp/inbox.hpp --type styx::inbox::Inbox)
add_test(NAME m5_inbox_conformance COMMAND styx_inbox_test)
add_test(NAME m5_inbox_mutant_is_caught COMMAND styx_inbox_mutant)
set_tests_properties(m5_inbox_mutant_is_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "styx m5: [1-9][0-9]* mismatch"
  FAIL_REGULAR_EXPRESSION "AddressSanitizer|UndefinedBehaviorSanitizer")
add_test(NAME m5_check_prng COMMAND styx ${STYX_CHECK_INBOX} --runs 5000 --work ${CMAKE_BINARY_DIR}/m5/prng)
add_test(NAME m5_check_libfuzzer COMMAND styx ${STYX_CHECK_INBOX} --backend libfuzzer --runs 30000
         --work ${CMAKE_BINARY_DIR}/m5/fuzz)
add_test(NAME m5_check_mutant_shrinks COMMAND styx ${STYX_CHECK_INBOX} -D STYX_M5_MUTANT --runs 5000
         --work ${CMAKE_BINARY_DIR}/m5/mutant)
add_test(NAME m5_check_hardening_mutant_shrinks COMMAND styx ${STYX_CHECK_INBOX} -D STYX_M5_OOB_MUTANT --runs 5000
         --work ${CMAKE_BINARY_DIR}/m5/oob)
set_tests_properties(m5_check_hardening_mutant_shrinks PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 79, [0-9]+ ops -> shrunk to [1-9] op\\(s\\)")
set_tests_properties(m5_check_prng m5_check_libfuzzer PROPERTIES
  PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok")
set_tests_properties(m5_check_mutant_shrinks PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 1, [0-9]+ ops -> shrunk to [1-3] op\\(s\\)")
set(STYX_CHECK_OOT check Tally.spec --spec-root ${PROJECT_SOURCE_DIR}/examples/tally
    --impl ${PROJECT_SOURCE_DIR}/examples/tally/tally.hpp --type example::Tally)
add_test(NAME m5_out_of_tree_check COMMAND styx ${STYX_CHECK_OOT} --runs 3000 --work ${CMAKE_BINARY_DIR}/m5/oot)
add_test(NAME m5_out_of_tree_mutant_shrinks COMMAND styx ${STYX_CHECK_OOT} -D TALLY_MUTANT --runs 3000
         --work ${CMAKE_BINARY_DIR}/m5/oot_mutant)
add_test(NAME m5_shrink_removes_list_elements COMMAND styx ${STYX_CHECK_OOT} -D TALLY_BATCH_MUTANT --runs 3000
         --work ${CMAKE_BINARY_DIR}/m5/oot_batch)
set_tests_properties(m5_shrink_removes_list_elements PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 1 op\\(s\\).*Op.addAll \\{ items := \\[[0-9]+\\] \\}")
add_test(NAME m5_cpp_range_bounds_list_length COMMAND styx ${STYX_CHECK_OOT} -D TALLY_BATCH_PROBE --runs 3000
         --work ${CMAKE_BINARY_DIR}/m5/oot_len)
add_library(styx_tally_c STATIC examples/tally/tally_c.c)
target_compile_options(styx_tally_c PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
add_test(NAME m5_out_of_tree_link_check COMMAND styx check Tally.spec --spec-root ${PROJECT_SOURCE_DIR}/examples/tally
         --impl ${PROJECT_SOURCE_DIR}/examples/tally/tally_linked.hpp --type example::LinkedTally
         --link $<TARGET_FILE:styx_tally_c> --runs 3000 --work ${CMAKE_BINARY_DIR}/m5/oot_link)
add_test(NAME m5_cpp_range_bounds_ctor_field COMMAND styx ${STYX_CHECK_OOT} -D TALLY_ADD_PROBE --runs 3000
         --work ${CMAKE_BINARY_DIR}/m5/oot_ctor)
set_tests_properties(m5_out_of_tree_check m5_out_of_tree_link_check m5_cpp_range_bounds_list_length
  m5_cpp_range_bounds_ctor_field PROPERTIES PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok")
set_tests_properties(m5_out_of_tree_mutant_shrinks PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 1, [0-9]+ ops -> shrunk to [1-2] op\\(s\\).*Op.add")
set(STYX_CHECK_ALLOC check Styx.Allocator.spec --impl ${PROJECT_SOURCE_DIR}/cpp/allocator.hpp --type styx::allocator::Allocator)
add_test(NAME m6_allocator_hybrid_forbid_allocs COMMAND styx ${STYX_CHECK_ALLOC} --forbid-allocs --runs 5000 --fuzz-runs 50000
         --work ${CMAKE_BINARY_DIR}/m6/alloc)
add_test(NAME m6_allocator_overlap_mutant COMMAND styx ${STYX_CHECK_ALLOC} -D STYX_ALLOC_OVERLAP_MUTANT --forbid-allocs --runs 5000 --fuzz-runs 50000
         --work ${CMAKE_BINARY_DIR}/m6/overlap)
add_test(NAME m6_allocator_invariant_mutant COMMAND styx ${STYX_CHECK_ALLOC} -D STYX_ALLOC_INV_MUTANT --forbid-allocs --runs 5000 --fuzz-runs 50000
         --work ${CMAKE_BINARY_DIR}/m6/inv)
add_test(NAME m6_allocator_heap_mutant COMMAND styx ${STYX_CHECK_ALLOC} -D STYX_ALLOC_HEAP_MUTANT --forbid-allocs --runs 5000 --fuzz-runs 50000
         --work ${CMAKE_BINARY_DIR}/m6/heap)
set_tests_properties(m6_allocator_hybrid_forbid_allocs PROPERTIES
  PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok")
set_tests_properties(m6_allocator_overlap_mutant PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 1, [0-9]+ ops -> shrunk to [1-4] op\\(s\\).*REJECTED response")
set_tests_properties(m6_allocator_invariant_mutant PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 4, [0-9]+ ops -> shrunk to [1-4] op\\(s\\)")
set_tests_properties(m6_allocator_heap_mutant PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 5, [0-9]+ ops -> shrunk to 1 op\\(s\\)")
set(STYX_CHECK_CHUNKED check Chunked.spec --spec-root ${PROJECT_SOURCE_DIR}/examples/chunked
    --impl ${PROJECT_SOURCE_DIR}/examples/chunked/chunked.hpp --type chunked_example::Decoder)
add_test(NAME kit_parser_check COMMAND styx ${STYX_CHECK_CHUNKED} --runs 5000 --work ${CMAKE_BINARY_DIR}/kit/chunked)
add_test(NAME kit_parser_bare_lf_mutant COMMAND styx ${STYX_CHECK_CHUNKED} -D CHUNKED_BARE_LF_MUTANT --runs 5000
         --work ${CMAKE_BINARY_DIR}/kit/bare_lf)
add_test(NAME kit_parser_ctl_mutant COMMAND styx ${STYX_CHECK_CHUNKED} -D CHUNKED_CTL_MUTANT --runs 5000
         --work ${CMAKE_BINARY_DIR}/kit/ctl)
set_tests_properties(kit_parser_check PROPERTIES PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok")
set_tests_properties(kit_parser_bare_lf_mutant PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 1 op\\(s\\).*Op.decode.*\n      input \"[^\n]*\".*<-- diverges")
set_tests_properties(kit_parser_ctl_mutant PROPERTIES
  PASS_REGULAR_EXPRESSION "shrunk to 1 op\\(s\\).*\n      input \"[^\n]*\\\\x00[^\n]*\".*<-- diverges")
set(STYX_DIFF_PICK check Pick.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_breaks
    --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_breaks/pick.hpp --type styx_test::PickLow
    --impl-b ${PROJECT_SOURCE_DIR}/cpp/testdata/spec_breaks/pick.hpp --runs 2000 --max-ops 4)
add_test(NAME m3_diff_both_allowed_diverges COMMAND styx ${STYX_DIFF_PICK} --type-b styx_test::PickHigh
         --work ${CMAKE_BINARY_DIR}/m3/pick)
set_tests_properties(m3_diff_both_allowed_diverges PROPERTIES
  PASS_REGULAR_EXPRESSION "diverge on trace [0-9]+ \\(A matches the spec, B matches the spec\\)")
add_test(NAME m3_diff_spec_breaks_skips_allowed COMMAND styx ${STYX_DIFF_PICK} --type-b styx_test::PickHigh --spec-breaks
         --work ${CMAKE_BINARY_DIR}/m3/pick_breaks)
set_tests_properties(m3_diff_spec_breaks_skips_allowed PROPERTIES
  PASS_REGULAR_EXPRESSION "[1-9][0-9]* divergent traces skipped because the spec accepts both sides.*no divergence between A \\(pick.hpp\\) and B \\(pick.hpp\\) that the spec rejects")
add_test(NAME m3_diff_spec_breaks_reports_break COMMAND styx ${STYX_DIFF_PICK} --type-b styx_test::PickBroken --spec-breaks
         --work ${CMAKE_BINARY_DIR}/m3/pick_broken)
set_tests_properties(m3_diff_spec_breaks_reports_break PROPERTIES
  PASS_REGULAR_EXPRESSION "[1-9][0-9]* divergent traces skipped because the spec accepts both sides.*diverge on trace [0-9]+ \\(A matches the spec, B breaks the spec\\)")
foreach(kind IN ITEMS parser machine)
  set(dir ${CMAKE_BINARY_DIR}/kit/new_${kind})
  add_test(NAME kit_new_${kind}_checks COMMAND sh -c
           "rm -rf ${dir} && $<TARGET_FILE:styx> new ${kind} Scaffold${kind} --dir ${dir} && $<TARGET_FILE:styx> check Scaffold${kind}.spec --spec-root ${dir} --impl ${dir}/scaffold${kind}.hpp --type scaffold${kind}_adapter::Adapter --runs 1000 --work ${dir}/work")
  set_tests_properties(kit_new_${kind}_checks PROPERTIES PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok")
endforeach()
set_tests_properties(m3_check_prng m3_check_prng_mutant_shrinks m3_check_ub_mutant_shrinks m3_check_throw_mutant_explains
  m3_check_libfuzzer m3_check_libfuzzer_mutant_shrinks m4_check_prng m4_check_libfuzzer
  m4_check_mutant_shrinks m5_check_prng m5_check_libfuzzer m5_check_mutant_shrinks m5_check_hardening_mutant_shrinks m5_out_of_tree_check m5_out_of_tree_link_check
  m5_out_of_tree_mutant_shrinks m6_allocator_hybrid_forbid_allocs m6_allocator_overlap_mutant m6_allocator_invariant_mutant m6_allocator_heap_mutant
  kit_parser_check kit_parser_bare_lf_mutant kit_parser_ctl_mutant kit_new_parser_checks kit_new_machine_checks
  m3_diff_both_allowed_diverges m3_diff_spec_breaks_skips_allowed m3_diff_spec_breaks_reports_break
  PROPERTIES TIMEOUT 600)

if(STYX_UPSTREAM)
  set(STYX_UPSTREAM_INC ${CMAKE_BINARY_DIR}/upstream/include)
  set(STYX_RAW https://raw.githubusercontent.com)
  file(DOWNLOAD ${STYX_RAW}/rigtorp/SPSCQueue/cd49c7cb430fbb298d981c1793c0d46348c4c9d5/include/rigtorp/SPSCQueue.h
       ${STYX_UPSTREAM_INC}/rigtorp/SPSCQueue.h
       EXPECTED_HASH SHA256=206b58bf70d62da689a8dcd0063a3f64e09548d8357d2189e34cde6c1c1b3b2d TLS_VERIFY ON)
  file(DOWNLOAD ${STYX_RAW}/lamerman/cpp-lru-cache/de1c4a03569bf3bd540e7f55ab5c2961411dbe22/include/lrucache.hpp
       ${STYX_UPSTREAM_INC}/lrucache.hpp
       EXPECTED_HASH SHA256=86b63f472c09150e80306a9e8a74310a085f4c086e9a9ccf1ffb1e3658ca53d8 TLS_VERIFY ON)
  file(DOWNLOAD ${STYX_RAW}/rigtorp/MPMCQueue/62f249d170330c7f66557c4b4539fb98c78ad1ab/include/rigtorp/MPMCQueue.h
       ${STYX_UPSTREAM_INC}/rigtorp/MPMCQueue.h
       EXPECTED_HASH SHA256=20486399e74a65d434c7f57b38a9a9844754427e6a385dbd3ee36255a09e3485 TLS_VERIFY ON)
  file(DOWNLOAD ${STYX_RAW}/cameron314/readerwriterqueue/07abad57d6dfb95926f29498318d566161603278/readerwriterqueue.h
       ${STYX_UPSTREAM_INC}/readerwriterqueue/readerwriterqueue.h
       EXPECTED_HASH SHA256=8b4f27749562752772b2495024baf2414417305d199fad00b24a9aeb0b1442fc TLS_VERIFY ON)
  file(DOWNLOAD ${STYX_RAW}/cameron314/readerwriterqueue/07abad57d6dfb95926f29498318d566161603278/atomicops.h
       ${STYX_UPSTREAM_INC}/readerwriterqueue/atomicops.h
       EXPECTED_HASH SHA256=5a4338aff1fbb662eca7f86ae367e5e7a002e48218618f7333c471a686e5edc3 TLS_VERIFY ON)
  add_test(NAME upstream_spsc_queue_check COMMAND styx check Styx.Upstream.SpscQueue.spec
           --impl ${PROJECT_SOURCE_DIR}/cpp/upstream/spsc_queue_adapter.hpp
           --type styx::upstream::spsc_queue::Adapter -I ${STYX_UPSTREAM_INC} --runs 5000
           --work ${CMAKE_BINARY_DIR}/upstream/spsc)
  add_test(NAME upstream_spsc_queue_concurrent_check COMMAND styx check Styx.Upstream.SpscQueue.spec
           --impl ${PROJECT_SOURCE_DIR}/cpp/upstream/spsc_queue_adapter.hpp
           --type styx::upstream::spsc_queue::Adapter -I ${STYX_UPSTREAM_INC} --threads 2 --runs 2000
           --work ${CMAKE_BINARY_DIR}/upstream/spsc_conc)
  add_test(NAME upstream_lru_cache_check COMMAND styx check Styx.Upstream.LruCache.spec
           --impl ${PROJECT_SOURCE_DIR}/cpp/upstream/lru_cache_adapter.hpp
           --type styx::upstream::lru_cache::Adapter -I ${STYX_UPSTREAM_INC} --runs 5000
           --work ${CMAKE_BINARY_DIR}/upstream/lru)
  set(STYX_UPSTREAM_MPMC check Styx.Upstream.MpmcQueue.spec
      --impl ${PROJECT_SOURCE_DIR}/cpp/upstream/mpmc_queue_adapter.hpp
      --type styx::upstream::mpmc_queue::Adapter -I ${STYX_UPSTREAM_INC})
  add_test(NAME upstream_mpmc_queue_spsc_concurrent_check COMMAND styx ${STYX_UPSTREAM_MPMC}
           -D STYX_MPMC_SPSC --threads 2 --runs 1000 --forbid-allocs
           --work ${CMAKE_BINARY_DIR}/upstream/mpmc_spsc_conc)
  add_test(NAME upstream_mpmc_queue_mpmc_nonlin_caught COMMAND styx ${STYX_UPSTREAM_MPMC}
           --threads 4 --runs 2000 --sched portfolio
           --work ${CMAKE_BINARY_DIR}/upstream/mpmc_nonlin)
  add_test(NAME upstream_mpmc_queue_blocking_deadlock_caught COMMAND styx ${STYX_UPSTREAM_MPMC}
           -D STYX_MPMC_BLOCKING_DEADLOCK --threads 4 --runs 100 --max-ops 12 --deadlock-timeout 60
           --work ${CMAKE_BINARY_DIR}/upstream/mpmc_deadlock)
  set(STYX_UPSTREAM_RWQ check Styx.Upstream.ReaderWriterQueue.spec
      --impl ${PROJECT_SOURCE_DIR}/cpp/upstream/reader_writer_queue_adapter.hpp
      --type styx::upstream::reader_writer_queue::Adapter -I ${STYX_UPSTREAM_INC})
  add_test(NAME upstream_rwq_concurrent_check COMMAND styx ${STYX_UPSTREAM_RWQ}
           --threads 2 --runs 1000 --work ${CMAKE_BINARY_DIR}/upstream/rwq_conc)
  add_test(NAME upstream_rwq_multi_consumer_race_caught COMMAND styx ${STYX_UPSTREAM_RWQ}
           -D STYX_RWQ_MULTI_CONSUMER_RACE --threads 3 --runs 500 --max-ops 16
           --work ${CMAKE_BINARY_DIR}/upstream/rwq_race)
  set_tests_properties(upstream_spsc_queue_check upstream_lru_cache_check PROPERTIES
    PASS_REGULAR_EXPRESSION "styx gate 4/4 differential fuzz: ok" TIMEOUT 600)
  set_tests_properties(upstream_spsc_queue_concurrent_check upstream_rwq_concurrent_check PROPERTIES
    PASS_REGULAR_EXPRESSION "styx gate 4/4 concurrent check: ok" RUN_SERIAL ON TIMEOUT 600)
  set_tests_properties(upstream_mpmc_queue_spsc_concurrent_check PROPERTIES
    PASS_REGULAR_EXPRESSION "styx gate 4/4 concurrent check: ok"
    FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
    RUN_SERIAL ON TIMEOUT 600)
  set_tests_properties(upstream_mpmc_queue_mpmc_nonlin_caught PROPERTIES
    PASS_REGULAR_EXPRESSION "styx shrink: exit 1, [0-9]+ ops -> shrunk to [0-9]+ op\\(s\\) across [2-4] thread\\(s\\).*verdict: NOT linearizable"
    FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
    RUN_SERIAL ON TIMEOUT 600)
  set_tests_properties(upstream_mpmc_queue_blocking_deadlock_caught PROPERTIES
    PASS_REGULAR_EXPRESSION "styx deadlock watchdog:.*styx shrink: exit 6, [0-9]+ ops -> shrunk to 1 op\\(s\\) across 1 thread\\(s\\).*styx: concurrent pass \\((tsan|asan\\+ubsan)\\) failed with exit 6.*styx: concurrent pass detected a deadlock or hang \\(exit 6\\); raise --deadlock-timeout"
    FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
    RUN_SERIAL ON TIMEOUT 600)
  set_tests_properties(upstream_rwq_multi_consumer_race_caught PROPERTIES
    PASS_REGULAR_EXPRESSION "(ThreadSanitizer: data race.*styx shrink: exit 76, [0-9]+ ops -> shrunk to [0-9]+ op\\(s\\)|styx shrink: exit 1, [0-9]+ ops -> shrunk to [0-9]+ op\\(s\\).*verdict: NOT linearizable)"
    FAIL_REGULAR_EXPRESSION "AddressSanitizer|UndefinedBehaviorSanitizer"
    RUN_SERIAL ON TIMEOUT 600)
endif()

set(STYX_CONC_SPSC check Styx.Upstream.SpscQueue.spec
    --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/concurrent/lockfree_spsc.hpp --type styx_test::LockFreeSpsc)
add_test(NAME m7_spsc_lockfree_ok COMMAND styx ${STYX_CONC_SPSC} --threads 2 --runs 2000 --forbid-allocs
         --work ${CMAKE_BINARY_DIR}/m7/spsc_ok)
add_test(NAME m7_spsc_relaxed_race_caught COMMAND styx ${STYX_CONC_SPSC} -D STYX_RACE_RELAXED --threads 2 --runs 2000
         --work ${CMAKE_BINARY_DIR}/m7/spsc_relaxed)
add_test(NAME m7_spsc_publish_early_race_caught COMMAND styx ${STYX_CONC_SPSC} -D STYX_RACE_PUBLISH_EARLY --threads 2 --runs 2000
         --work ${CMAKE_BINARY_DIR}/m7/spsc_publish_early)
set(STYX_CONC_MPMC check Styx.RingBuffer.spec
    --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/concurrent/mpmc_ring_buffer.hpp --type styx_test::MpmcRingBuffer)
add_test(NAME m7_mpmc_ring_buffer_ok COMMAND styx ${STYX_CONC_MPMC} --threads 4 --runs 1000
         --work ${CMAKE_BINARY_DIR}/m7/mpmc_ok)
add_test(NAME m7_mpmc_dup_pop_race_caught COMMAND styx ${STYX_CONC_MPMC} -D STYX_MPMC_RACE_DUP_POP --threads 4 --runs 1000
         --work ${CMAKE_BINARY_DIR}/m7/mpmc_dup_pop)
set_tests_properties(m7_spsc_lockfree_ok m7_mpmc_ring_buffer_ok PROPERTIES
  PASS_REGULAR_EXPRESSION "styx gate 4/4 concurrent check: ok" RUN_SERIAL ON TIMEOUT 600)
set_tests_properties(m7_spsc_relaxed_race_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "ThreadSanitizer: data race.*styx shrink: exit 76, [0-9]+ ops -> shrunk to [0-9]+ op\\(s\\)"
  FAIL_REGULAR_EXPRESSION "AddressSanitizer|UndefinedBehaviorSanitizer" RUN_SERIAL ON TIMEOUT 600)
set_tests_properties(m7_spsc_publish_early_race_caught m7_mpmc_dup_pop_race_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 1, [0-9]+ ops -> shrunk to [1-6] op\\(s\\) across [1-4] thread\\(s\\).*verdict: NOT linearizable.*(<-- blocks linearization|quiescent observe mismatch:.*<-- diverges)"
  FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer" RUN_SERIAL ON TIMEOUT 600)

set(STYX_M8_NOEQ check NoEqQueue.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/unmemoized
    --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/unmemoized/no_eq_queue.hpp --type styx_test::NoEqQueue)
add_test(NAME m8_unmemoized_unknown_explains COMMAND styx ${STYX_M8_NOEQ} --threads 4 --linearize-steps 16
         --runs 40 --max-ops 24 --work ${CMAKE_BINARY_DIR}/m8/no_eq_unknown)
set_tests_properties(m8_unmemoized_unknown_explains PROPERTIES
  PASS_REGULAR_EXPRESSION "styx warning: no_eq_queue State lacks BEq and Hashable.*styx check: unknown detail: 16/16 step\\(s\\) executed, 0 state\\(s\\) visited, deepest prefix [0-9]+/[0-9]+ op\\(s\\): (T[0-9]+#[0-9]+( -> T[0-9]+#[0-9]+)*|\\(empty\\)), memoization: DISABLED \\(State lacks BEq\\; linearizability search is unmemoized — add deriving BEq, Hashable to State\\).*styx: concurrent pass \\(tsan\\) failed with exit 7.*styx: concurrent pass exhausted the linearizability step budget \\(exit 7\\).*verdict: unknown \\(step budget 16 exhausted\\).*memoization: DISABLED \\(State lacks BEq\\; linearizability search is unmemoized — add deriving BEq, Hashable to State\\).*deepest valid prefix \\([0-9]+/[0-9]+ op\\(s\\)\\):"
  FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer" RUN_SERIAL ON TIMEOUT 600)
add_test(NAME m8_unmemoized_warns_when_passing COMMAND styx ${STYX_M8_NOEQ} --threads 4 --runs 100 --max-ops 6
         --work ${CMAKE_BINARY_DIR}/m8/no_eq_pass)
set_tests_properties(m8_unmemoized_warns_when_passing PROPERTIES
  PASS_REGULAR_EXPRESSION "styx warning: no_eq_queue State lacks BEq and Hashable.*styx gate 4/4 concurrent check: ok"
  FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer" RUN_SERIAL ON TIMEOUT 600)
set(STYX_M8_EQONLY check EqOnlyQueue.spec --spec-root ${PROJECT_SOURCE_DIR}/cpp/testdata/unmemoized
    --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/unmemoized/eq_only_queue.hpp --type styx_test::EqOnlyQueue)
add_test(NAME m8_weak_hash_unknown_explains COMMAND styx ${STYX_M8_EQONLY} --threads 4 --linearize-steps 16
         --runs 40 --max-ops 24 --work ${CMAKE_BINARY_DIR}/m8/eq_only_unknown)
set_tests_properties(m8_weak_hash_unknown_explains PROPERTIES
  PASS_REGULAR_EXPRESSION "styx warning: eq_only_queue State has BEq but lacks Hashable\\; falling back to observe\\(\\) hash.*styx check: unknown detail: 16/16 step\\(s\\) executed, [0-9]+ state\\(s\\) visited, deepest prefix [0-9]+/[0-9]+ op\\(s\\): (T[0-9]+#[0-9]+( -> T[0-9]+#[0-9]+)*|\\(empty\\)), memoization: WEAK HASH \\(State has BEq but lacks Hashable — falling back to observe\\(\\) hash\\; add deriving Hashable to State\\) \\([0-9]+ distinct \\(pos, state\\) state\\(s\\) visited\\).*styx: concurrent pass \\(tsan\\) failed with exit 7.*styx: concurrent pass exhausted the linearizability step budget \\(exit 7\\).*verdict: unknown \\(step budget 16 exhausted\\).*memoization: WEAK HASH \\(State has BEq but lacks Hashable — falling back to observe\\(\\) hash\\; add deriving Hashable to State\\) \\([0-9]+ distinct \\(pos, state\\) state\\(s\\) visited\\).*deepest valid prefix \\([0-9]+/[0-9]+ op\\(s\\)\\):"
  FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer" RUN_SERIAL ON TIMEOUT 600)

add_test(NAME cli_rejects_deadlock_timeout_single_thread COMMAND styx check Styx.RingBuffer.spec --impl x.hpp --type T
         --deadlock-timeout 100)
set_tests_properties(cli_rejects_deadlock_timeout_single_thread PROPERTIES
  PASS_REGULAR_EXPRESSION "--deadlock-timeout requires --threads > 1")
set(STYX_M8_HANG check Styx.RingBuffer.spec
    --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/concurrent/hang_queue.hpp --type styx_test::HangQueue)
add_test(NAME m8_slow_progress_no_false_deadlock COMMAND styx ${STYX_M8_HANG} -D STYX_HANG_SLOW_PROGRESS_OK
         --threads 4 --runs 10 --max-ops 24 --deadlock-timeout 60 --work ${CMAKE_BINARY_DIR}/m8/hang_slow_ok)
set_tests_properties(m8_slow_progress_no_false_deadlock PROPERTIES
  PASS_REGULAR_EXPRESSION "styx gate 4/4 concurrent check: ok"
  FAIL_REGULAR_EXPRESSION "styx deadlock watchdog|ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
  RUN_SERIAL ON TIMEOUT 600)
add_test(NAME m8_deadlock_mutant_caught_and_shrinks COMMAND styx ${STYX_M8_HANG} -D STYX_HANG_DEADLOCK_MUTANT
         --threads 4 --runs 200 --max-ops 12 --deadlock-timeout 60 --work ${CMAKE_BINARY_DIR}/m8/hang_deadlock)
set_tests_properties(m8_deadlock_mutant_caught_and_shrinks PROPERTIES
  PASS_REGULAR_EXPRESSION "styx deadlock watchdog:.*styx shrink: exit 6, [0-9]+ ops -> shrunk to 2 op\\(s\\) across 2 thread\\(s\\).*styx: concurrent pass \\(tsan\\) failed with exit 6.*styx: concurrent pass detected a deadlock or hang \\(exit 6\\); raise --deadlock-timeout"
  FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
  RUN_SERIAL ON TIMEOUT 600)
add_test(NAME m8_livelock_mutant_caught_and_shrinks COMMAND styx ${STYX_M8_HANG} -D STYX_HANG_LIVELOCK_MUTANT
         --threads 4 --runs 200 --max-ops 12 --deadlock-timeout 60 --work ${CMAKE_BINARY_DIR}/m8/hang_livelock)
set_tests_properties(m8_livelock_mutant_caught_and_shrinks PROPERTIES
  PASS_REGULAR_EXPRESSION "styx deadlock watchdog:.*styx shrink: exit 6, [0-9]+ ops -> shrunk to 1 op\\(s\\) across 1 thread\\(s\\).*styx: concurrent pass \\(tsan\\) failed with exit 6.*styx: concurrent pass detected a deadlock or hang \\(exit 6\\); raise --deadlock-timeout"
  FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
  RUN_SERIAL ON TIMEOUT 600)

add_test(NAME m8_hanging_shrink_candidate_keeps_mismatch COMMAND styx ${STYX_M8_HANG} -D STYX_HANG_SHRINK_MUTANT
         --threads 4 --runs 200 --max-ops 12 --deadlock-timeout 60 --work ${CMAKE_BINARY_DIR}/m8/hang_shrink)
set_tests_properties(m8_hanging_shrink_candidate_keeps_mismatch PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: a shrink candidate hung; finishing the shrink out of process.*styx shrink: exit 1, [0-9]+ ops -> shrunk to [1-3] op\\(s\\).*styx: concurrent pass \\(tsan\\) failed with exit 1.*styx: minimal concurrent counterexample.*verdict: NOT linearizable"
  FAIL_REGULAR_EXPRESSION "detected a deadlock or hang|ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
  RUN_SERIAL ON TIMEOUT 600)

add_test(NAME cli_rejects_sched_single_thread COMMAND styx check Styx.RingBuffer.spec --impl x.hpp --type T
         --threads 1 --sched pct)
set_tests_properties(cli_rejects_sched_single_thread PROPERTIES
  PASS_REGULAR_EXPRESSION "--sched requires --threads > 1")
add_test(NAME cli_rejects_pct_depth_single_thread COMMAND styx check Styx.RingBuffer.spec --impl x.hpp --type T
         --threads 1 --pct-depth 2)
set_tests_properties(cli_rejects_pct_depth_single_thread PROPERTIES
  PASS_REGULAR_EXPRESSION "--pct-depth requires --threads > 1")
set(STYX_M8_PCT check Styx.RingBuffer.spec
    --impl ${PROJECT_SOURCE_DIR}/cpp/testdata/concurrent/pct_race_queue.hpp --type styx_test::PctRaceQueue)
add_test(NAME m8_pct_queue_ok COMMAND styx ${STYX_M8_PCT} --threads 3 --runs 300 --sched portfolio
         --work ${CMAKE_BINARY_DIR}/m8/pct_ok)
set_tests_properties(m8_pct_queue_ok PROPERTIES
  PASS_REGULAR_EXPRESSION "styx gate 4/4 concurrent check: ok"
  FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
  RUN_SERIAL ON TIMEOUT 600)
add_test(NAME m8_pct_rare_interleaving_caught_and_shrinks COMMAND styx ${STYX_M8_PCT} -D STYX_PCT_RARE_RACE
         --threads 3 --runs 200 --max-ops 12 --sched pct --work ${CMAKE_BINARY_DIR}/m8/pct_rare)
add_test(NAME m8_pct_portfolio_rare_interleaving_caught COMMAND styx ${STYX_M8_PCT} -D STYX_PCT_RARE_RACE
         --threads 3 --runs 400 --max-ops 12 --sched portfolio --work ${CMAKE_BINARY_DIR}/m8/pct_portfolio_rare)
set_tests_properties(m8_pct_rare_interleaving_caught_and_shrinks m8_pct_portfolio_rare_interleaving_caught PROPERTIES
  PASS_REGULAR_EXPRESSION "styx shrink: exit 1, [0-9]+ ops -> shrunk to [2-5] op\\(s\\) across [2-3] thread\\(s\\).*styx: concurrent pass \\((tsan|asan\\+ubsan)\\) failed with exit 1.*verdict: NOT linearizable.*(<-- blocks linearization|quiescent observe mismatch:.*<-- diverges)"
  FAIL_REGULAR_EXPRESSION "ThreadSanitizer: data race|AddressSanitizer|UndefinedBehaviorSanitizer"
  RUN_SERIAL ON TIMEOUT 600)

include(GNUInstallDirs)
install(TARGETS styx_m0 RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS styx_ffi_bridge LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES ${LEAN_SHARED} DESTINATION ${CMAKE_INSTALL_LIBDIR})
