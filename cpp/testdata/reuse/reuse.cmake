file(REMOVE_RECURSE ${DIR})
file(MAKE_DIRECTORY ${DIR}/first ${DIR}/second ${DIR}/work/gen)
file(WRITE ${DIR}/right.hpp "#pragma once\ninline constexpr unsigned kBias = 0U;\n")
file(WRITE ${DIR}/wrong.hpp "#pragma once\ninline constexpr unsigned kBias = 1U;\n")

function(expect text)
  execute_process(COMMAND ${STYX} check Csv.spec --spec-root ${DATA}/../spec_input --impl ${DATA}/biased.hpp
    --type styx_test::Biased -I ${DIR}/first -I ${DIR}/second -I ${DIR}/work/gen ${ARGN}
    --backend prng --runs 200 --work ${DIR}/work OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT out MATCHES "${text}")
    message(FATAL_ERROR "expected ${text}\n${out}${err}")
  endif()
endfunction()

set(source --source ${DATA}/sum.cpp)
file(RENAME ${DIR}/right.hpp ${DIR}/second/bias.hpp)
expect("4 differential fuzz: ok" ${source})
expect("compile: ok .unchanged.*lint: ok .unchanged.*reusing the driver.*4 differential fuzz: ok" ${source})

file(COPY_FILE ${DIR}/wrong.hpp ${DIR}/first/bias.hpp)
expect("4 differential fuzz: FAILED" ${source})
file(REMOVE ${DIR}/first/bias.hpp)

execute_process(COMMAND ${CXX} -std=c++23 -stdlib=libc++ -I${DIR}/work/gen -c ${DATA}/sum.cpp -o ${DIR}/sum.o
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND ${AR} rcsDT ${DIR}/libthin.a ${DIR}/sum.o COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND ${AR} rcsD ${DIR}/libfull.a ${DIR}/sum.o COMMAND_ERROR_IS_FATAL ANY)
expect("4 differential fuzz: ok" --link ${DIR}/libfull.a)
expect("reusing the driver.*4 differential fuzz: ok" --link ${DIR}/libfull.a)
expect("4 differential fuzz: ok" --link ${DIR}/libthin.a)
execute_process(COMMAND ${CXX} -std=c++23 -stdlib=libc++ -DSUM_START=5U -I${DIR}/work/gen -c ${DATA}/sum.cpp -o ${DIR}/sum.o
  COMMAND_ERROR_IS_FATAL ANY)
expect("4 differential fuzz: FAILED" --link ${DIR}/libthin.a)

execute_process(COMMAND ${CXX} -std=c++23 -stdlib=libc++ -c ${DATA}/start.cpp -o ${DIR}/start.o COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND ${AR} rcsD ${DIR}/libstart.a ${DIR}/start.o COMMAND_ERROR_IS_FATAL ANY)
expect("4 differential fuzz: ok" --source ${DATA}/sum.cpp -D SUM_USES_START --link ${DIR}/libstart.a)

set(linked --link ${DATA}/sum.cpp)
expect("4 differential fuzz: ok" ${linked})
file(RENAME ${DIR}/wrong.hpp ${DIR}/second/bias.hpp)
expect("4 differential fuzz: FAILED" ${linked})
