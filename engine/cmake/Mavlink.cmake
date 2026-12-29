# The headers of MAVLink, generated when the engine is built by itself
FetchContent_MakeAvailable(mavlink_definitions)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(_mavlink_include ${CMAKE_BINARY_DIR}/mavlink)
set(_mavlink_header ${_mavlink_include}/${DH_MAVLINK_DIALECT}/mavlink.h)
if(NOT EXISTS ${_mavlink_header})
    message(STATUS "Generating the MAVLink headers")
    # PYTHONHASHSEED: mavgen writes a salted hash() into the headers
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env PYTHONHASHSEED=0 ${Python3_EXECUTABLE} -m pymavlink.tools.mavgen
            --lang=C --wire-protocol=2.0 --output=${_mavlink_include}
            ${mavlink_definitions_SOURCE_DIR}/message_definitions/v1.0/${DH_MAVLINK_DIALECT}.xml
        RESULT_VARIABLE _result OUTPUT_FILE ${CMAKE_BINARY_DIR}/mavgen.log ERROR_FILE ${CMAKE_BINARY_DIR}/mavgen.log)
    if(NOT _result EQUAL 0 OR NOT EXISTS ${_mavlink_header})
        message(FATAL_ERROR "mavgen has failed, see ${CMAKE_BINARY_DIR}/mavgen.log. It needs a Python with pymavlink 2.4.50 (-DPython3_EXECUTABLE=...)")
    endif()
endif()
target_include_directories(dh_mavlink SYSTEM INTERFACE ${_mavlink_include}/${DH_MAVLINK_DIALECT})
