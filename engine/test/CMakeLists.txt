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

add_executable(tst_udp main.cc tst_Udp.cc)
target_link_libraries(tst_udp PRIVATE dh_transports dh_doctest)
dh_warnings(tst_udp)
add_test(NAME tst_udp COMMAND tst_udp)
