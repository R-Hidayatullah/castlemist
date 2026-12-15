file(MAKE_DIRECTORY "${DIR}")
set(exe "${DIR}/invalid client.exe")
set(out "${DIR}/existing template.json")
file(WRITE "${exe}" "not an executable")
file(WRITE "${out}" "previous template")

execute_process(COMMAND "${CLI}" gen-template --exe "${exe}"
                RESULT_VARIABLE rc OUTPUT_VARIABLE result)
string(JSON ok GET "${result}" ok)
string(JSON error GET "${result}" error)
if(NOT rc EQUAL 1 OR ok OR NOT error MATCHES "required argument --out")
    message(FATAL_ERROR "gen-template missing --out: exit ${rc}, ${result}")
endif()

execute_process(COMMAND "${CLI}" gen-template --exe "${exe}" --out "${out}"
                RESULT_VARIABLE rc OUTPUT_VARIABLE result)
string(JSON ok GET "${result}" ok)
string(JSON error GET "${result}" error)
file(READ "${out}" contents)
if(NOT rc EQUAL 1 OR ok OR NOT error MATCHES "DOS header" OR
   NOT contents STREQUAL "previous template")
    message(FATAL_ERROR "gen-template invalid executable: exit ${rc}, ${result}")
endif()
