# What pymavlink, an implementation of its own, packs: the decoder must read the same
set(corpus ${CMAKE_CURRENT_BINARY_DIR}/corpus.h)
add_custom_command(OUTPUT ${corpus}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/make_corpus.py ${corpus}
    DEPENDS make_corpus.py VERBATIM)

# Links only the core: it builds and runs without Asio
add_executable(tst_link main.cc tst_Decoder.cc tst_Sequence.cc tst_Engine.cc tst_Transport.cc tst_Peers.cc tst_Ways.cc tst_Paced.cc ${corpus})
target_include_directories(tst_link PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_link PRIVATE dh_link dh_doctest Threads::Threads)
dh_warnings(tst_link)
add_test(NAME tst_link COMMAND tst_link)

add_executable(tst_params main.cc tst_ParamValue.cc tst_Params.cc tst_ParamCache.cc tst_ParamArmCheck.cc)
target_link_libraries(tst_params PRIVATE dh_params dh_doctest)
dh_warnings(tst_params)
add_test(NAME tst_params COMMAND tst_params)

add_executable(tst_missions main.cc tst_MissionItem.cc tst_RoundTrip.cc tst_Missions.cc tst_MissionCount.cc tst_Uploads.cc tst_MissionCauses.cc)
target_link_libraries(tst_missions PRIVATE dh_missions dh_doctest)
dh_warnings(tst_missions)
add_test(NAME tst_missions COMMAND tst_missions)

add_executable(tst_markfiles main.cc tst_MarkFiles.cc)
target_link_libraries(tst_markfiles PRIVATE dh_files dh_doctest)
dh_warnings(tst_markfiles)
add_test(NAME tst_markfiles COMMAND tst_markfiles)

add_executable(tst_commands main.cc tst_CommandSender.cc tst_Commands.cc)
target_link_libraries(tst_commands PRIVATE dh_commands dh_doctest)
dh_warnings(tst_commands)
add_test(NAME tst_commands COMMAND tst_commands)

add_executable(tst_modes main.cc tst_Modes.cc)
target_link_libraries(tst_modes PRIVATE dh_modes dh_doctest)
dh_warnings(tst_modes)
add_test(NAME tst_modes COMMAND tst_modes)

add_executable(tst_reasons main.cc tst_Reasons.cc)
target_link_libraries(tst_reasons PRIVATE dh_reasons dh_doctest)
dh_warnings(tst_reasons)
add_test(NAME tst_reasons COMMAND tst_reasons)

# The queue of a serial port and of TCP, with a port that the test holds back: no socket, no device
add_executable(tst_stream main.cc tst_Stream.cc)
target_link_libraries(tst_stream PRIVATE dh_transports dh_doctest)
dh_warnings(tst_stream)
add_test(NAME tst_stream COMMAND tst_stream)

# With real sockets and ports
# Serial needs a pseudo terminal, which some sandboxes refuse. Windows has none: there the suite "cable" needs a pair of
# virtual ports of com0com, and is run by hand: DH_SERIAL_PAIR=COM10,COM11 tst_serial -ts=cable
foreach(name IN ITEMS Udp Tcp Serial)
    string(TOLOWER tst_${name} test)
    add_executable(${test} main.cc tst_${name}.cc)
    target_link_libraries(${test} PRIVATE dh_transports dh_doctest)
    dh_warnings(${test})
    if(WIN32 AND name STREQUAL "Serial")
        add_test(NAME ${test} COMMAND ${test} -tse=cable)
    else()
        add_test(NAME ${test} COMMAND ${test})
    endif()
endforeach()

# The program itself, with a vehicle made of pymavlink
add_test(NAME test_commands COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_commands.py $<TARGET_FILE:dh-engine>)
