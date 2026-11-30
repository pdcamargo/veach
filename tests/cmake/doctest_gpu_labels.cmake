# Runs right after doctest's own discovery script (doctestAddTests.cmake, included first with the same variables, see
# tests/CMakeLists.txt): labels `gpu` every discovered test case in the gpu test suite, so `ctest -L gpu` runs the
# unit tests that need a GPU device and `ctest -LE gpu` the others (ADR 0137). check_repo.py rule 13 keeps the suite
# complete.
execute_process(
    COMMAND ${TEST_EXECUTOR} "${TEST_EXECUTABLE}" --test-suite=gpu --list-test-cases
    OUTPUT_VARIABLE gpu_output
    RESULT_VARIABLE gpu_result
    WORKING_DIRECTORY "${TEST_WORKING_DIR}")
if(NOT gpu_result EQUAL 0)
    message(FATAL_ERROR "Error listing the gpu test suite of '${TEST_EXECUTABLE}': ${gpu_result}\n${gpu_output}")
endif()
string(REPLACE "\n" ";" gpu_output "${gpu_output}")
foreach(line ${gpu_output})
    if(line STREQUAL "===============================================================================" OR line MATCHES [==[^\[doctest\] ]==]
       OR line STREQUAL "")
        continue()
    endif()
    add_command(set_tests_properties "${prefix}${line}${suffix}" PROPERTIES LABELS gpu)
endforeach()
file(WRITE "${CTEST_FILE}" "${script}")
