# The engine of DroneHub (engine/ of this repository) inside the app: its libraries, and every .cc and .h of this folder.
# A new file here needs no line anywhere, and neither does a test in custom/test/qgc/engine.
#
# The .cc files here, and only they, see the headers of the engine. They come before those of Qt (`emit` is a macro there, and a
# function in Asio), and MAVLinkLib.h of QGC, where it is needed, before both. The .h files name nothing of the engine: moc
# and the rest of the app compile them without its folders.

option(DRONEHUB_ENGINE "Compile the engine of DroneHub into the app; it runs only when it is switched on" ON)
if(EMSCRIPTEN)
    set(DRONEHUB_ENGINE OFF)            # no sockets and no threads there
endif()
if(NOT DRONEHUB_ENGINE)
    message(STATUS "DroneHub: without the engine")
    return()
endif()

# custom/ is a link in a checkout and a copy in CI, where engine/ is copied beside it
file(REAL_PATH "${CMAKE_CURRENT_SOURCE_DIR}" _dh_engine)
cmake_path(REPLACE_FILENAME _dh_engine engine)
set(DRONEHUB_ENGINE_DIR "${_dh_engine}" CACHE INTERNAL "")          # also for the tests, which are added from another folder
if(NOT EXISTS "${_dh_engine}/CMakeLists.txt")
    message(FATAL_ERROR "DroneHub: engine/ has to be beside custom/, and is not at ${_dh_engine}")
endif()

function(_dronehub_add_engine)
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTOUIC OFF)
    set(CMAKE_AUTORCC OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    # The headers that QGC generates, from src/MAVLink. That folder comes later: its place is known only when all is read
    set(DH_MAVLINK_INCLUDE "$<TARGET_PROPERTY:mavlink,BINARY_DIR>/include/mavlink/${QGC_MAVLINK_DIALECT}")
    set(DH_MAVLINK_INCLUDE_COMMIT "${QGC_MAVLINK_GIT_TAG}")
    set(DH_MAVLINK_INCLUDE_DIALECT "${QGC_MAVLINK_DIALECT}")
    # The same as the app: a std::vector from one to the other would look like an error to ASan
    if(QGC_ENABLE_ASAN)
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    endif()
    if(QGC_ENABLE_TSAN)
        add_compile_options(-fsanitize=thread)
    endif()
    add_subdirectory("${_dh_engine}" "${CMAKE_BINARY_DIR}/dronehub-engine" EXCLUDE_FROM_ALL)
    foreach(_lib IN ITEMS dh_link dh_params dh_missions dh_files dh_modes dh_commands dh_reasons dh_transports)
        add_dependencies(${_lib} mavlink)
    endforeach()
endfunction()
_dronehub_add_engine()

file(GLOB _dh_engine_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/*.cc" "${CMAKE_CURRENT_LIST_DIR}/*.h")
list(APPEND CUSTOM_SOURCES ${_dh_engine_sources})
list(APPEND CUSTOM_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}")
set(CUSTOM_SOURCES ${CUSTOM_SOURCES} CACHE INTERNAL "" FORCE)
set(CUSTOM_INCLUDE_DIRECTORIES ${CUSTOM_INCLUDE_DIRECTORIES} CACHE INTERNAL "" FORCE)

# For these files alone. Were it for the whole app, Params.h, Serial.h and the others could be found instead of its own, and
# all of its MAVLink code would be compiled another way
function(_dronehub_sees_engine)
    # Asio and MAVLink are system headers here as in the engine: GCC warns of MAVLink's own code when the fields are not aligned
    set(_system "$<IF:$<CXX_COMPILER_ID:MSVC>,/external:I,-isystem>")
    set_source_files_properties(${ARGN} DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON      # Qt would come first
        INCLUDE_DIRECTORIES "${DRONEHUB_ENGINE_DIR}/src;${DRONEHUB_ENGINE_DIR}/files;${DRONEHUB_ENGINE_DIR}/transports"
        COMPILE_DEFINITIONS "$<TARGET_PROPERTY:dh_mavlink,INTERFACE_COMPILE_DEFINITIONS>;$<TARGET_PROPERTY:dh_asio,INTERFACE_COMPILE_DEFINITIONS>"
        COMPILE_OPTIONS "${_system};$<TARGET_PROPERTY:dh_asio,INTERFACE_INCLUDE_DIRECTORIES>;${_system};$<TARGET_PROPERTY:dh_mavlink,INTERFACE_INCLUDE_DIRECTORIES>")
endfunction()
set(_dh_engine_cc ${_dh_engine_sources})
list(FILTER _dh_engine_cc INCLUDE REGEX "\\.cc$")
_dronehub_sees_engine(${_dh_engine_cc})
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/CustomPlugin.cc" "${CMAKE_CURRENT_SOURCE_DIR}/test/driver/TestDriver.cc"
    DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTIES COMPILE_DEFINITIONS DRONEHUB_ENGINE)

# Only the libraries, none of their flags and folders: with MAVLINK_ALIGNED_FIELDS=0 in all of the app QGC reads a message that
# it has made itself wrongly (the checksum in place of the zeros at the end). LINK_ONLY stands in an interface library: directly
# at the app it depends on the policy CMP0131 of the place that creates the app, and with CMake 3.31 on Linux all came in
add_library(dronehub_engine_link INTERFACE)
target_link_libraries(dronehub_engine_link INTERFACE
    $<LINK_ONLY:dh_transports> $<LINK_ONLY:dh_commands> $<LINK_ONLY:dh_params> $<LINK_ONLY:dh_files> $<LINK_ONLY:dh_missions> $<LINK_ONLY:dh_link>)
# The app exists only after the root file has created it
function(_dronehub_link_engine)
    target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE dronehub_engine_link)
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _dronehub_link_engine)
