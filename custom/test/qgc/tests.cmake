# Tests that need a whole QGC with a simulated vehicle. Included at the end of the root CMakeLists.txt
# when -DQGC_BUILD_TESTING=ON. Run: DroneHubGCS --unittest:StagedParametersTest (or LostVehiclesTest, GeoFenceUploadTest, VehicleAnswerTest, PlanUploadTest, MapTileReplyTest, PageWidthUITest, HudUnitsUITest, FlyActionsUITest, EarlyParametersTest, ParametersStallTest, VideoStopTest, Px4TakeoffTest, ArmingAnswerTest, ConfigSwitchesUITest, MotorStopUITest)
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/StagedParametersTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/StagedParametersTest.h
    ${CMAKE_CURRENT_LIST_DIR}/LostVehiclesTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/LostVehiclesTest.h
    ${CMAKE_CURRENT_LIST_DIR}/GeoFenceUploadTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/GeoFenceUploadTest.h
    ${CMAKE_CURRENT_LIST_DIR}/VehicleAnswerTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/VehicleAnswerTest.h
    ${CMAKE_CURRENT_LIST_DIR}/PlanUploadTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/PlanUploadTest.h
    ${CMAKE_CURRENT_LIST_DIR}/MapTileReplyTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/MapTileReplyTest.h
    ${CMAKE_CURRENT_LIST_DIR}/PageWidthUITest.cc
    ${CMAKE_CURRENT_LIST_DIR}/PageWidthUITest.h
    ${CMAKE_CURRENT_LIST_DIR}/HudUnitsUITest.cc
    ${CMAKE_CURRENT_LIST_DIR}/HudUnitsUITest.h
    ${CMAKE_CURRENT_LIST_DIR}/FlyActionsUITest.cc
    ${CMAKE_CURRENT_LIST_DIR}/FlyActionsUITest.h
    ${CMAKE_CURRENT_LIST_DIR}/EarlyParametersTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/EarlyParametersTest.h
    ${CMAKE_CURRENT_LIST_DIR}/ParametersStallTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/ParametersStallTest.h
    ${CMAKE_CURRENT_LIST_DIR}/VideoStopTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/VideoStopTest.h
    ${CMAKE_CURRENT_LIST_DIR}/Px4TakeoffTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/Px4TakeoffTest.h
    ${CMAKE_CURRENT_LIST_DIR}/ArmingAnswerTest.cc
    ${CMAKE_CURRENT_LIST_DIR}/ArmingAnswerTest.h
    ${CMAKE_CURRENT_LIST_DIR}/ConfigSwitchesUITest.cc
    ${CMAKE_CURRENT_LIST_DIR}/ConfigSwitchesUITest.h
    ${CMAKE_CURRENT_LIST_DIR}/MotorStopUITest.cc
    ${CMAKE_CURRENT_LIST_DIR}/MotorStopUITest.h
)
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR})
add_qgc_test(StagedParametersTest LABELS Integration Vehicle SERIAL)
add_qgc_test(LostVehiclesTest LABELS Integration Vehicle SERIAL)
add_qgc_test(GeoFenceUploadTest LABELS Integration Vehicle SERIAL)
add_qgc_test(VehicleAnswerTest LABELS Integration Vehicle SERIAL)
add_qgc_test(PlanUploadTest LABELS Integration Vehicle SERIAL)
add_qgc_test(MapTileReplyTest LABELS Unit)
add_qgc_test(PageWidthUITest LABELS Integration SERIAL)
add_qgc_test(HudUnitsUITest LABELS Integration SERIAL)
add_qgc_test(FlyActionsUITest LABELS Integration SERIAL)
add_qgc_test(EarlyParametersTest LABELS Integration Vehicle SERIAL)
add_qgc_test(ParametersStallTest LABELS Integration Vehicle SERIAL)
add_qgc_test(VideoStopTest LABELS Unit)
add_qgc_test(Px4TakeoffTest LABELS Integration Vehicle SERIAL)
add_qgc_test(ArmingAnswerTest LABELS Integration Vehicle SERIAL)
add_qgc_test(ConfigSwitchesUITest LABELS Integration SERIAL)
add_qgc_test(MotorStopUITest LABELS Integration SERIAL)

# The tests of the engine in the app: every <name>Test.cc in engine/, without a line here
if(DRONEHUB_ENGINE)
    file(GLOB _dh_engine_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/engine/*Test.cc")
    foreach(_test IN LISTS _dh_engine_tests)
        cmake_path(GET _test STEM _name)
        target_sources(${CMAKE_PROJECT_NAME} PRIVATE "${_test}" "${CMAKE_CURRENT_LIST_DIR}/engine/${_name}.h")
        _dronehub_sees_engine("${_test}")
        add_qgc_test(${_name} LABELS Integration SERIAL)
    endforeach()
    target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/engine)
endif()
