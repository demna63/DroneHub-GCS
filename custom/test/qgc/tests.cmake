# Tests that need a whole QGC with a simulated vehicle. Included at the end of the root CMakeLists.txt
# when -DQGC_BUILD_TESTING=ON. Run: DroneHubGCS --unittest:StagedParametersTest
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/StagedParametersTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/StagedParametersTest.h
)
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR})
add_qgc_test(StagedParametersTest LABELS Integration Vehicle SERIAL)
