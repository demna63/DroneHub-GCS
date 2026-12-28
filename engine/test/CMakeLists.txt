# What pymavlink, an implementation of its own, packs: the decoder must read the same
set(corpus ${CMAKE_CURRENT_BINARY_DIR}/corpus.h)
add_custom_command(OUTPUT ${corpus}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/make_corpus.py ${corpus}
    DEPENDS make_corpus.py VERBATIM)

# Links only the core: it builds and runs without Asio
add_executable(tst_link main.cc tst_Decoder.cc tst_Sequence.cc tst_Engine.cc tst_Transport.cc tst_Peers.cc ${corpus})
target_include_directories(tst_link PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_link PRIVATE dh_link dh_doctest Threads::Threads)
dh_warnings(tst_link)
add_test(NAME tst_link COMMAND tst_link)

add_executable(tst_params main.cc tst_ParamValue.cc tst_Params.cc)
target_link_libraries(tst_params PRIVATE dh_params dh_doctest)
dh_warnings(tst_params)
add_test(NAME tst_params COMMAND tst_params)

# With real sockets and ports
set(transports Udp Tcp)
if(UNIX)
    list(APPEND transports Serial)      # needs a pseudo terminal, which some sandboxes refuse
endif()
foreach(name IN LISTS transports)
    string(TOLOWER tst_${name} test)
    add_executable(${test} main.cc tst_${name}.cc)
    target_link_libraries(${test} PRIVATE dh_transports dh_doctest)
    dh_warnings(${test})
    add_test(NAME ${test} COMMAND ${test})
endforeach()

# The program itself, with a vehicle made of pymavlink
add_test(NAME test_commands COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_commands.py $<TARGET_FILE:dh-engine>)
