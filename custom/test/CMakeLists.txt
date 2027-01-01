# DroneHub GCS — standalone unit tests for custom/ helpers that have no QGC dependency.
# Not part of the QGC build (custom/CMakeLists.txt does not add this directory).
#
#   cmake -S custom/test -B build-tests -G Ninja -DCMAKE_PREFIX_PATH=<Qt>/<ver>/<arch>
#   cmake --build build-tests && ctest --test-dir build-tests --output-on-failure
cmake_minimum_required(VERSION 3.25)
project(DroneHubCustomTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Network Test)

enable_testing()

qt_add_executable(tst_ForwarderUtils
    tst_ForwarderUtils.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ForwarderUtils.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ForwarderUtils.h
)
target_include_directories(tst_ForwarderUtils PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_ForwarderUtils PRIVATE Qt6::Core Qt6::Network Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_ForwarderUtils PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_ForwarderUtils COMMAND tst_ForwarderUtils)

qt_add_executable(tst_DailySettingsMigration
    tst_DailySettingsMigration.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/DailySettingsMigration.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/DailySettingsMigration.h
)
target_include_directories(tst_DailySettingsMigration PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_DailySettingsMigration PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_DailySettingsMigration PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_DailySettingsMigration COMMAND tst_DailySettingsMigration)

qt_add_executable(tst_SpeechEnglishFallback
    tst_SpeechEnglishFallback.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SpeechEnglishFallback.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SpeechEnglishFallback.h
)
target_include_directories(tst_SpeechEnglishFallback PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_compile_definitions(tst_SpeechEnglishFallback PRIVATE
    DRONEHUB_KA_TS="${CMAKE_CURRENT_SOURCE_DIR}/../../translations/qgc_ka.ts")
target_link_libraries(tst_SpeechEnglishFallback PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_SpeechEnglishFallback PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_SpeechEnglishFallback COMMAND tst_SpeechEnglishFallback)

qt_add_executable(tst_SearchMatch
    tst_SearchMatch.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SearchMatch.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SearchMatch.h
)
target_include_directories(tst_SearchMatch PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_SearchMatch PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_SearchMatch PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_SearchMatch COMMAND tst_SearchMatch)

qt_add_executable(tst_McpProtocol
    tst_McpProtocol.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/McpProtocol.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/McpProtocol.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/McpServer.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/McpServer.h
)
target_include_directories(tst_McpProtocol PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_compile_definitions(tst_McpProtocol PRIVATE
    DRONEHUB_CLAUDE_TOOLS="${CMAKE_CURRENT_SOURCE_DIR}/../res/claude/tools.json")
target_link_libraries(tst_McpProtocol PRIVATE Qt6::Core Qt6::Network Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_McpProtocol PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_McpProtocol COMMAND tst_McpProtocol)

qt_add_executable(tst_MissionDraft
    tst_MissionDraft.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/MissionDraft.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/MissionDraft.h
)
target_include_directories(tst_MissionDraft PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_MissionDraft PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_MissionDraft PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_MissionDraft COMMAND tst_MissionDraft)

qt_add_executable(tst_SrtmTile
    tst_SrtmTile.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SrtmTile.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SrtmTile.h
)
target_include_directories(tst_SrtmTile PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_SrtmTile PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_SrtmTile PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_SrtmTile COMMAND tst_SrtmTile)

qt_add_executable(tst_BatteryState
    tst_BatteryState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/BatteryState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/BatteryState.h
)
target_include_directories(tst_BatteryState PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_BatteryState PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_BatteryState PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_BatteryState COMMAND tst_BatteryState)

qt_add_executable(tst_FenceGeometry
    tst_FenceGeometry.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FenceGeometry.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FenceGeometry.h
)
target_include_directories(tst_FenceGeometry PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_FenceGeometry PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_FenceGeometry PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_FenceGeometry COMMAND tst_FenceGeometry)

qt_add_executable(tst_LinkLossWindow
    tst_LinkLossWindow.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/LinkLossWindow.h
)
target_include_directories(tst_LinkLossWindow PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_LinkLossWindow PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_LinkLossWindow PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_LinkLossWindow COMMAND tst_LinkLossWindow)

qt_add_executable(tst_ExitGuard
    tst_ExitGuard.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ExitGuard.h
)
target_include_directories(tst_ExitGuard PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(tst_ExitGuard PRIVATE Qt6::Core Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tst_ExitGuard PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME tst_ExitGuard COMMAND tst_ExitGuard)
