# Pinned by commit and checksum: a new version arrives as a change of this file.
# Archives, not clones: a clone writes .git/hooks, which a sandbox may refuse.
include(FetchContent)

# The commit that QGC v5.1.5 pins (cmake/CustomOptions.cmake there), and its dialect: both must read the same messages
set(DH_MAVLINK_COMMIT c409cf690454db6d3e004bd14173bc6c7ff1e0ff)
set(DH_MAVLINK_DIALECT all)

# What is built around this may have generated the headers already. Two copies of them in one program would have to stay the
# same for ever, so it gives its own: DH_MAVLINK_INCLUDE, and from which commit and dialect they are
if(DH_MAVLINK_INCLUDE)
    if(NOT "${DH_MAVLINK_INCLUDE_COMMIT}" STREQUAL "${DH_MAVLINK_COMMIT}" OR NOT "${DH_MAVLINK_INCLUDE_DIALECT}" STREQUAL "${DH_MAVLINK_DIALECT}")
        message(FATAL_ERROR "The engine reads MAVLink ${DH_MAVLINK_COMMIT}, dialect ${DH_MAVLINK_DIALECT}, and the program around it "
                            "${DH_MAVLINK_INCLUDE_COMMIT}, dialect ${DH_MAVLINK_INCLUDE_DIALECT}. Change both together.")
    endif()
endif()

FetchContent_Declare(mavlink_definitions
    URL https://github.com/mavlink/mavlink/archive/${DH_MAVLINK_COMMIT}.tar.gz
    URL_HASH SHA256=6f3b554954d8f3ca30922c1f8ae8a3a263a5f87be15fe99e4036d998a086f9d4
    SOURCE_SUBDIR only-the-files        # no such folder: its own CMakeLists.txt would install packages with pip
)
FetchContent_Declare(asio
    URL https://github.com/chriskohlhoff/asio/archive/231cb29bab30f82712fcd54faaea42424cc6e710.tar.gz        # 1.36.0
    URL_HASH SHA256=5def09efbd4be199dd6ddca53a2c99b9eef696f6b430910d896594b04ff59108
    SOURCE_SUBDIR only-the-files
)
FetchContent_Declare(doctest
    URL https://github.com/doctest/doctest/archive/1da23a3e8119ec5cce4f9388e91b065e20bf06f5.tar.gz        # 2.4.12
    URL_HASH SHA256=3ffeeefdd63fa4978a9a835b6007dcbe8d28de45411665285516b3490ca253df
    SOURCE_SUBDIR only-the-files
)
FetchContent_Declare(json
    URL https://github.com/nlohmann/json/archive/refs/tags/v3.12.0.tar.gz
    URL_HASH SHA256=4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187
    SOURCE_SUBDIR only-the-files
)
FetchContent_MakeAvailable(asio json)
if(PROJECT_IS_TOP_LEVEL)
    FetchContent_MakeAvailable(doctest)
endif()

add_library(dh_mavlink INTERFACE)
# mavlink_message_t is packed and can lie at any address. The default reads its numbers as if they were aligned: undefined,
# and a crash on some 32 bit ARM
target_compile_definitions(dh_mavlink INTERFACE MAVLINK_ALIGNED_FIELDS=0)
if(DH_MAVLINK_INCLUDE)
    target_include_directories(dh_mavlink SYSTEM INTERFACE ${DH_MAVLINK_INCLUDE})
else()
    include(${CMAKE_CURRENT_LIST_DIR}/Mavlink.cmake)
endif()

add_library(dh_asio INTERFACE)
target_include_directories(dh_asio SYSTEM INTERFACE ${asio_SOURCE_DIR}/asio/include)
target_compile_definitions(dh_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED)

# Only for dh_files and for dh-engine, the program of the tests
add_library(dh_json INTERFACE)
target_include_directories(dh_json SYSTEM INTERFACE ${json_SOURCE_DIR}/single_include)

if(NOT PROJECT_IS_TOP_LEVEL)
    return()
endif()

add_library(dh_doctest INTERFACE)
target_include_directories(dh_doctest SYSTEM INTERFACE ${doctest_SOURCE_DIR}/doctest)
