# The engine of DroneHub: the link to the vehicle and MAVLink. No Qt, nothing of QGroundControl.
#
#   cmake -S engine -B engine/build -G Ninja -DPython3_EXECUTABLE=<python with pymavlink 2.4.50>
#   cmake --build engine/build && ctest --test-dir engine/build --output-on-failure
#
# As a part of the app (custom/src/engine/engine.cmake) only the libraries, with the MAVLink headers of the app
cmake_minimum_required(VERSION 3.25)
project(DroneHubEngine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
option(DH_ENGINE_ASAN "AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
if(DH_ENGINE_ASAN)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

include(cmake/Dependencies.cmake)
find_package(Threads REQUIRED)

function(dh_warnings target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
    endif()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # Stays a warning: GCC takes the end of one shared_ptr for the end of another type and is wrong about it
        target_compile_options(${target} PRIVATE -Wno-error=maybe-uninitialized)
    endif()
endfunction()

# The core knows no socket and no serial port, only Transport.h. It must build without Asio: on Android the serial port
# comes from Java
add_library(dh_link STATIC src/Decoder.cc src/Sequence.cc src/Engine.cc src/Identity.cc src/RoundTrip.cc src/Ways.cc)
target_include_directories(dh_link PUBLIC src)
target_link_libraries(dh_link PUBLIC dh_mavlink)
dh_warnings(dh_link)

# The parameters. Like the core: no clock, no thread, no Asio
add_library(dh_params STATIC src/ParamValue.cc src/Params.cc src/ParamCache.cc)
target_link_libraries(dh_params PUBLIC dh_link)
dh_warnings(dh_params)

# The plans: mission, geofence and rally points. Like the parameters
add_library(dh_missions STATIC src/MissionItem.cc src/Missions.cc)
target_link_libraries(dh_missions PUBLIC dh_link)
dh_warnings(dh_missions)

# The commands. Like the parameters
add_library(dh_commands STATIC src/CommandSender.cc src/Commands.cc)
target_link_libraries(dh_commands PUBLIC dh_link dh_modes dh_reasons)
dh_warnings(dh_commands)

# The flight modes: a table
add_library(dh_modes STATIC src/Modes.cc)
target_link_libraries(dh_modes PUBLIC dh_link)
dh_warnings(dh_modes)

# Why a vehicle has refused a command. Like the parameters
add_library(dh_reasons STATIC src/Reasons.cc)
target_link_libraries(dh_reasons PUBLIC dh_link)
dh_warnings(dh_reasons)

add_library(dh_transports STATIC transports/Udp.cc transports/Tcp.cc transports/Serial.cc)
target_include_directories(dh_transports PUBLIC transports)
target_link_libraries(dh_transports PUBLIC dh_link dh_asio Threads::Threads)
dh_warnings(dh_transports)

if(NOT PROJECT_IS_TOP_LEVEL)
    return()
endif()

# What must outlive the program, in files. Not in the app until something there uses it: its build does not fetch the JSON library
add_library(dh_files STATIC files/MarkFiles.cc)
target_include_directories(dh_files PUBLIC files)
target_link_libraries(dh_files PUBLIC dh_missions PRIVATE dh_json)
dh_warnings(dh_files)

add_executable(dh-engine app/main.cc)
target_link_libraries(dh-engine PRIVATE dh_transports dh_params dh_commands dh_files dh_json)
dh_warnings(dh-engine)

enable_testing()
add_subdirectory(test)
