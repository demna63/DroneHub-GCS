# DroneHub GCS — custom build module (QGC v5.1.x API).
#
# QGC core detects custom/ და აკეთებს add_subdirectory(custom) (CMakeLists.txt:279)
# და include(CustomOverrides) (CMakeLists.txt:53-55 ← custom/cmake/CustomOverrides.cmake).
#
# რეგისტრაცია: CUSTOMHEADER/CUSTOMCLASS compile-defs → core ქმნის CustomPlugin singleton-ს.
# Sources/includes/resources გადაეცემა core target-ს (${CMAKE_PROJECT_NAME}) cache vars-ით
# (იხ. core CMakeLists.txt:526-528, 270/299).

message(STATUS "QGC: Adding DroneHub Custom Plugin")

# ── Pinned app version (portable, engine-git-independent) ───────────────────────
# Core derives the version from `git describe` in qgroundcontrol/cmake/Git.cmake,
# which runs BEFORE project() and falls back to 0.0.0 when the engine repo has no
# v* tag. The qgroundcontrol/ dir is gitignored in this repo, so neither a git tag
# nor a Git.cmake edit survives a fresh clone — the only portable home is custom/.
# This subdirectory is add_subdirectory()'d at core CMakeLists.txt:261, AFTER both
# Git.cmake and project(), but BEFORE every version consumer (macOS bundle plist
# @369-375, the QGC_APP_VERSION_STR compile-def @493, and the digit validation
# @427-434). Re-assigning into PARENT_SCOPE therefore wins for all of them.
set(DRONEHUB_VERSION_MAJOR 1)
set(DRONEHUB_VERSION_MINOR 4)
set(DRONEHUB_VERSION_PATCH 4)
set(DRONEHUB_VERSION "${DRONEHUB_VERSION_MAJOR}.${DRONEHUB_VERSION_MINOR}.${DRONEHUB_VERSION_PATCH}")
set(QGC_APP_VERSION             "${DRONEHUB_VERSION}"   PARENT_SCOPE)
set(QGC_APP_VERSION_STR         "v${DRONEHUB_VERSION}"  PARENT_SCOPE)  # in-app About string
set(CMAKE_PROJECT_VERSION       "${DRONEHUB_VERSION}"   PARENT_SCOPE)
set(CMAKE_PROJECT_VERSION_MAJOR "${DRONEHUB_VERSION_MAJOR}" PARENT_SCOPE)
set(CMAKE_PROJECT_VERSION_MINOR "${DRONEHUB_VERSION_MINOR}" PARENT_SCOPE)
set(CMAKE_PROJECT_VERSION_PATCH "${DRONEHUB_VERSION_PATCH}" PARENT_SCOPE)
# CPack (cmake/install/CPack/CreateCPackCommon.cmake) reads PROJECT_VERSION_* — without these the
# Linux .deb was named after the engine tag (DroneHubGCS_5.1.5-...) instead of our 1.0.0.
set(PROJECT_VERSION             "${DRONEHUB_VERSION}"   PARENT_SCOPE)
set(PROJECT_VERSION_MAJOR       "${DRONEHUB_VERSION_MAJOR}" PARENT_SCOPE)
set(PROJECT_VERSION_MINOR       "${DRONEHUB_VERSION_MINOR}" PARENT_SCOPE)
set(PROJECT_VERSION_PATCH       "${DRONEHUB_VERSION_PATCH}" PARENT_SCOPE)
# QGC 5.1 generates qgc_version.h inside include(Git) — before add_subdirectory(custom) —
# so the PARENT_SCOPE values above come too late for the header. Regenerate it here with the
# pinned version (template vars such as QGC_APP_NAME / QGC_APP_DATE are inherited from root).
set(QGC_APP_VERSION     "${DRONEHUB_VERSION}")
set(QGC_APP_VERSION_STR "v${DRONEHUB_VERSION}")
configure_file("${CMAKE_SOURCE_DIR}/src/qgc_version.h.in" "${CMAKE_BINARY_DIR}/qgc_version.h" @ONLY)
message(STATUS "DroneHub: pinned app version ${DRONEHUB_VERSION}")

# macOS universal builds (x86_64h;arm64, QGC default): Hardening.cmake passes per-arch flags via
# -Xarch_<arch>, and clang reports the other arch's flag as "argument unused" -> fatal with
# QGC_ENABLE_WERROR. Silence only that diagnostic on the app target, after root creates it.
function(_dronehub_universal_werror_fix)
    list(LENGTH CMAKE_OSX_ARCHITECTURES _dh_n_archs)
    if(APPLE AND _dh_n_archs GREATER 1 AND TARGET ${CMAKE_PROJECT_NAME})
        target_compile_options(${CMAKE_PROJECT_NAME} PRIVATE -Wno-unused-command-line-argument)
    endif()
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _dronehub_universal_werror_fix)

# Finder shows CFBundleShortVersionString; core sets it to MAJOR.MINOR only ("1.1" for every 1.1.x).
function(_dronehub_bundle_short_version)
    if(APPLE AND TARGET ${CMAKE_PROJECT_NAME})
        set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${CMAKE_PROJECT_VERSION}")
    endif()
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _dronehub_bundle_short_version)
# ────────────────────────────────────────────────────────────────────────────────

# ── Android launcher-icon branding (overlay, not full vendor) ───────────────────
# QT_ANDROID_PACKAGE_SOURCE_DIR (core cmake/platform/Android.cmake, fed by
# QGC_ANDROID_PACKAGE_SOURCE_DIR) *replaces* the stock android/ package tree wholesale.
# To brand only the launcher icon without vendoring the whole gradle tree (and taking on
# its upstream-merge burden), assemble a merged tree at configure time: copy the stock
# android/ package, then overlay custom/deploy/android/ (DroneHub @drawable/icon at all
# densities) on top. Upstream android/ changes still flow through automatically — we own
# only the icons. This block runs at add_subdirectory(custom) (core line 261), after
# project() so ANDROID is defined, and before the target property is read at line 464.
if(ANDROID)
    set(_dh_android_pkg "${CMAKE_BINARY_DIR}/dronehub-android")
    file(REMOVE_RECURSE "${_dh_android_pkg}")
    file(COPY "${CMAKE_SOURCE_DIR}/android/" DESTINATION "${_dh_android_pkg}")          # stock base
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/deploy/android/" DESTINATION "${_dh_android_pkg}")  # DroneHub icon overlay
    set(QGC_ANDROID_PACKAGE_SOURCE_DIR "${_dh_android_pkg}" CACHE PATH "Android Package Path" FORCE)
    # QGC 5.1 launcher icon = @mipmap/ic_launcher (adaptive vector on API 26+, PNG mipmaps
    # below). Our overlay ships drawable-*/icon.png, so mirror it into every mipmap density
    # and drop the adaptive XML — otherwise the stock QGC vector icon wins on modern Android.
    foreach(_dh_dpi IN ITEMS ldpi mdpi hdpi xhdpi xxhdpi xxxhdpi)
        set(_dh_icon "${CMAKE_CURRENT_SOURCE_DIR}/deploy/android/res/drawable-${_dh_dpi}/icon.png")
        if(EXISTS "${_dh_icon}")
            file(MAKE_DIRECTORY "${_dh_android_pkg}/res/mipmap-${_dh_dpi}")
            file(COPY_FILE "${_dh_icon}" "${_dh_android_pkg}/res/mipmap-${_dh_dpi}/ic_launcher.png")
            file(COPY_FILE "${_dh_icon}" "${_dh_android_pkg}/res/mipmap-${_dh_dpi}/icon.png")
        endif()
    endforeach()
    file(REMOVE "${_dh_android_pkg}/res/mipmap-anydpi-v26/ic_launcher.xml")
    # Distinct install identity. QGC hardcodes the gradle `namespace`
    # (android/build.gradle:51), so QGC_ANDROID_PACKAGE_NAME / QT_ANDROID_PACKAGE_NAME
    # do NOT change the applicationId — the stock APK ships as org.mavlink.qgroundcontrol.
    # Inject applicationId into the merged build.gradle's defaultConfig: this changes only
    # the install/store id (namespace, and therefore the Java/R package, stays stock, so
    # the fully-qualified QGCActivity/permission refs and R references keep compiling).
    set(_dh_gradle "${_dh_android_pkg}/build.gradle")
    if(EXISTS "${_dh_gradle}")
        file(READ "${_dh_gradle}" _dh_gradle_txt)
        string(REPLACE "defaultConfig {"
                       "defaultConfig {\n        applicationId = \"org.dronehub.gcs\""
                       _dh_gradle_txt "${_dh_gradle_txt}")
        file(WRITE "${_dh_gradle}" "${_dh_gradle_txt}")
    endif()
    message(STATUS "DroneHub: Android package merged (icons + applicationId org.dronehub.gcs) at ${_dh_android_pkg}")
endif()
# ────────────────────────────────────────────────────────────────────────────────

# Upstream v5.1.x patches (e.g. macOS Quit null-guard in QGCApplication::event).
# Windows: CMake cannot execute .sh directly — invoke via Git Bash.
set(_dronehub_patch_script "${CMAKE_CURRENT_SOURCE_DIR}/../tools/apply-qgc-patches.sh")
if(NOT EXISTS "${_dronehub_patch_script}")
    set(_dronehub_patch_script "${CMAKE_SOURCE_DIR}/../tools/apply-qgc-patches.sh")
endif()
if(WIN32)
    find_program(DRONEHUB_BASH NAMES bash bash.exe
        PATHS "$ENV{ProgramFiles}/Git/bin" "C:/Program Files/Git/bin"
        NO_DEFAULT_PATH
    )
    if(NOT DRONEHUB_BASH)
        find_program(DRONEHUB_BASH NAMES bash bash.exe)
    endif()
else()
    find_program(DRONEHUB_BASH NAMES bash)
endif()
if(NOT DRONEHUB_BASH)
    message(FATAL_ERROR "DroneHub: bash not found (required for apply-qgc-patches.sh)")
endif()
execute_process(
    COMMAND "${DRONEHUB_BASH}" "${_dronehub_patch_script}" "${CMAKE_SOURCE_DIR}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    RESULT_VARIABLE _dronehub_patch_result
    OUTPUT_VARIABLE _dronehub_patch_output
    ERROR_VARIABLE _dronehub_patch_error
)
if(NOT _dronehub_patch_result EQUAL 0)
    message(FATAL_ERROR "DroneHub: apply-qgc-patches.sh failed (${_dronehub_patch_result}):\n${_dronehub_patch_error}\n${_dronehub_patch_output}")
endif()

# ჩვენი QGCCorePlugin subclass-ის რეგისტრაცია core-ში.
set_property(DIRECTORY ${CMAKE_SOURCE_DIR}
    APPEND PROPERTY COMPILE_DEFINITIONS
        QGC_CUSTOM_BUILD
        CUSTOMHEADER="CustomPlugin.h"
        CUSTOMCLASS=CustomPlugin
)

# custom resources (logo, font, Theme module) → QGC_RESOURCES.
list(APPEND CUSTOM_RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/custom.qrc)

# Claude Desktop extension (.mcpb = zip): packed here, carried in the app, saved from Settings > Claude.
set(_dh_claude_src "${CMAKE_CURRENT_SOURCE_DIR}/res/claude")
set(_dh_claude_dir "${CMAKE_CURRENT_BINARY_DIR}/claude")
set(_dh_claude_files "${_dh_claude_src}/manifest.json.in" "${_dh_claude_src}/tools.json"
                     "${_dh_claude_src}/server/index.js" "${CMAKE_CURRENT_SOURCE_DIR}/res/logo.png")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_dh_claude_files})
file(MAKE_DIRECTORY "${_dh_claude_dir}/bundle/server")
configure_file("${_dh_claude_src}/manifest.json.in" "${_dh_claude_dir}/bundle/manifest.json" @ONLY)
configure_file("${_dh_claude_src}/tools.json" "${_dh_claude_dir}/bundle/tools.json" COPYONLY)
configure_file("${_dh_claude_src}/server/index.js" "${_dh_claude_dir}/bundle/server/index.js" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/res/logo.png" "${_dh_claude_dir}/bundle/icon.png" COPYONLY)
execute_process(
    COMMAND ${CMAKE_COMMAND} -E tar cf "${_dh_claude_dir}/dronehub-gcs.mcpb" --format=zip manifest.json tools.json icon.png server
    WORKING_DIRECTORY "${_dh_claude_dir}/bundle"
    COMMAND_ERROR_IS_FATAL ANY
)
file(CONFIGURE OUTPUT "${_dh_claude_dir}/claude.qrc" CONTENT [=[<RCC>
    <qresource prefix="/custom/claude">
        <file alias="tools.json">bundle/tools.json</file>
        <file alias="dronehub-gcs.mcpb">dronehub-gcs.mcpb</file>
    </qresource>
</RCC>
]=] @ONLY)
list(APPEND CUSTOM_RESOURCES "${_dh_claude_dir}/claude.qrc")
set(QGC_RESOURCES ${QGC_RESOURCES} ${CUSTOM_RESOURCES} CACHE STRING "Paths to .qrc Resources" FORCE)

# custom plugin sources → core target.
set(CUSTOM_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomPlugin.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DailySettingsMigration.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DailySettingsMigration.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GeorgianMetadataMap.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SpeechEnglishFallback.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SpeechEnglishFallback.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SearchMatch.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SearchMatch.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ClaudeSettings.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ClaudeSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpProtocol.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpProtocol.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpServer.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpServer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MissionDraft.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MissionDraft.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlanDraft.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlanDraft.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpTools.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpTools.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/BatteryState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/BatteryState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/BatteryWatch.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/BatteryWatch.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FenceCheck.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FenceCheck.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/LinkLossMonitor.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/LinkLossMonitor.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ExitGuard.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/LinkLossWindow.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/LostVehicles.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/LostVehicles.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FenceGeometry.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FenceGeometry.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlanSafety.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlanSafety.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SrtmTerrain.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SrtmTerrain.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SrtmTile.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SrtmTile.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StagedParameters.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StagedParameters.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CotForwarder.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CotForwarder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ForwarderUtils.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ForwarderUtils.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DhgmSettings.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DhgmSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DroneHubCloudSettings.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DroneHubCloudSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DroneHubCloudForwarder.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DroneHubCloudForwarder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomPlugin.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomOptions.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomOptions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomOsmAutoLoader.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomOsmAutoLoader.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/geo/geo_mag_declination.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/geo/geo_mag_declination.h
    CACHE INTERNAL "" FORCE
)

set(CUSTOM_INCLUDE_DIRECTORIES
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/geo
    CACHE INTERNAL "" FORCE
)
include(${CMAKE_CURRENT_SOURCE_DIR}/src/engine/engine.cmake)       # adds its own files to both lists

# Qt 6 qt_add_qml_module precompiles src/FlyView/FlyViewCustomLayer.qml via qmlcache.
# CustomOverrideInterceptor does not replace module types — copy our layer before each build.
set(DRONEHUB_FLYVIEW_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/FlyView.qml")
set(DRONEHUB_FLYVIEW_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/FlyView.qml")
set(DRONEHUB_FLYVIEW_LAYER_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/FlyViewCustomLayer.qml")
set(DRONEHUB_FLYVIEW_LAYER_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/FlyViewCustomLayer.qml")
set(DRONEHUB_FLYVIEW_WIDGET_LAYER_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/FlyViewWidgetLayer.qml")
set(DRONEHUB_FLYVIEW_WIDGET_LAYER_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/FlyViewWidgetLayer.qml")
set(DRONEHUB_VIDEO_VIEW_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/FlightDisplayViewVideo.qml")
set(DRONEHUB_VIDEO_VIEW_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/FlightDisplayViewVideo.qml")
set(DRONEHUB_FLYVIEW_TOOLBAR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/FlyViewToolBar.qml")
set(DRONEHUB_FLYVIEW_TOOLBAR_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/FlyViewToolBar.qml")
set(DRONEHUB_FLYVIEW_TOOLBAR_INDICATORS_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/FlyViewToolBarIndicators.qml")
set(DRONEHUB_FLYVIEW_TOOLBAR_INDICATORS_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/FlyViewToolBarIndicators.qml")
set(DRONEHUB_RC_RSSI_INDICATOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Toolbar/RCRSSIIndicator.qml")
set(DRONEHUB_RC_RSSI_INDICATOR_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/RCRSSIIndicator.qml")
set(DRONEHUB_VIDEO_STATUS_INDICATOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Toolbar/VideoStatusIndicator.qml")
set(DRONEHUB_VIDEO_STATUS_INDICATOR_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/VideoStatusIndicator.qml")
set(DRONEHUB_VEHICLE_HEALTH_INDICATOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Toolbar/VehicleHealthIndicator.qml")
set(DRONEHUB_VEHICLE_HEALTH_INDICATOR_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/VehicleHealthIndicator.qml")
set(DRONEHUB_FLIGHT_MODE_INDICATOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/FlightModeIndicator.qml")
set(DRONEHUB_FLIGHT_MODE_INDICATOR_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/FlightModeIndicator.qml")
set(DRONEHUB_TOOLSTRIP_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/FlyViewToolStripActionList.qml")
set(DRONEHUB_TOOLSTRIP_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/FlyViewToolStripActionList.qml")
set(DRONEHUB_ADDITIONAL_ACTIONS_BTN_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/FlyViewAdditionalActionsButton.qml")
set(DRONEHUB_ADDITIONAL_ACTIONS_BTN_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/FlyViewAdditionalActionsButton.qml")
set(DRONEHUB_ADDITIONAL_ACTIONS_PANEL_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/FlyViewAdditionalActionsPanel.qml")
set(DRONEHUB_ADDITIONAL_ACTIONS_PANEL_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/FlyViewAdditionalActionsPanel.qml")
set(DRONEHUB_MAVLINK_ACTION_CONFIRM_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/MavlinkActionConfirm.qml")
set(DRONEHUB_MAVLINK_ACTION_CONFIRM_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/MavlinkActionConfirm.qml")
set(DRONEHUB_GUIDED_CONFIRM_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/FlightDisplay/GuidedActionConfirm.qml")
set(DRONEHUB_GUIDED_CONFIRM_DST
    "${CMAKE_SOURCE_DIR}/src/FlyView/GuidedActionConfirm.qml")
set(DRONEHUB_SLIDER_SWITCH_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/SliderSwitch.qml")
set(DRONEHUB_SLIDER_SWITCH_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/SliderSwitch.qml")
set(DRONEHUB_TOOLSTRIP_PANEL_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/ToolStrip.qml")
set(DRONEHUB_TOOLSTRIP_PANEL_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/ToolStrip.qml")
set(DRONEHUB_TOOLSTRIP_BUTTON_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/ToolStripHoverButton.qml")
set(DRONEHUB_TOOLSTRIP_BUTTON_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/ToolStripHoverButton.qml")
set(DRONEHUB_GPS_INDICATOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/GPSIndicator.qml")
set(DRONEHUB_GPS_INDICATOR_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/GPSIndicator.qml")
set(DRONEHUB_BATTERY_INDICATOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/BatteryIndicator.qml")
set(DRONEHUB_BATTERY_INDICATOR_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/BatteryIndicator.qml")
set(DRONEHUB_POPUP_DIALOG_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/QGCPopupDialog.qml")
set(DRONEHUB_POPUP_DIALOG_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/QGCPopupDialog.qml")
set(DRONEHUB_DROP_PANEL_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/DropPanel.qml")
set(DRONEHUB_DROP_PANEL_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/DropPanel.qml")
set(DRONEHUB_SETTINGS_GROUP_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/SettingsGroupLayout.qml")
set(DRONEHUB_SETTINGS_GROUP_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/SettingsGroupLayout.qml")
set(DRONEHUB_TOOLSTRIP_DROP_PANEL_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/ToolStripDropPanel.qml")
set(DRONEHUB_TOOLSTRIP_DROP_PANEL_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/ToolStripDropPanel.qml")
set(DRONEHUB_SETTINGS_PAGE_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/AppSettings/SettingsPage.qml")
set(DRONEHUB_SETTINGS_PAGE_DST
    "${CMAKE_SOURCE_DIR}/src/AppSettings/SettingsPage.qml")
set(DRONEHUB_VEHICLE_SUMMARY_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/VehicleSetup/VehicleSummary.qml")
set(DRONEHUB_VEHICLE_SUMMARY_DST
    "${CMAKE_SOURCE_DIR}/src/Vehicle/VehicleSetup/VehicleSummary.qml")
set(DRONEHUB_DHGM_SETTINGS_GROUP_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/AppSettings/DhgmSettingsGroup.qml")
set(DRONEHUB_DHGM_SETTINGS_GROUP_DST
    "${CMAKE_SOURCE_DIR}/src/AppSettings/DhgmSettingsGroup.qml")
set(DRONEHUB_REMOTEID_MISSING_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/AppSettings/RemoteIDMissing.qml")
set(DRONEHUB_REMOTEID_MISSING_DST
    "${CMAKE_SOURCE_DIR}/src/AppSettings/RemoteIDMissing.qml")
set(DRONEHUB_HELP_SETTINGS_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/AppSettings/HelpSettings.qml")
set(DRONEHUB_HELP_SETTINGS_DST
    "${CMAKE_SOURCE_DIR}/src/AppSettings/HelpSettings.qml")
set(DRONEHUB_CLOUD_SETTINGS_GROUP_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/AppSettings/DroneHubCloudSettingsGroup.qml")
set(DRONEHUB_CLOUD_SETTINGS_GROUP_DST
    "${CMAKE_SOURCE_DIR}/src/AppSettings/DroneHubCloudSettingsGroup.qml")
set(DRONEHUB_CLAUDESETTINGSGROUP_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/AppSettings/ClaudeSettingsGroup.qml")
set(DRONEHUB_CLAUDESETTINGSGROUP_DST
    "${CMAKE_SOURCE_DIR}/src/AppSettings/ClaudeSettingsGroup.qml")
set(DRONEHUB_PLAN_TOOLBAR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/PlanViewToolBar.qml")
set(DRONEHUB_PLAN_TOOLBAR_DST
    "${CMAKE_SOURCE_DIR}/src/Toolbar/PlanViewToolBar.qml")
set(DRONEHUB_MISSION_ITEM_EDITOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/MissionItemEditor.qml")
set(DRONEHUB_MISSION_ITEM_EDITOR_DST
    "${CMAKE_SOURCE_DIR}/src/PlanView/MissionItemEditor.qml")
set(DRONEHUB_SIMPLE_ITEM_EDITOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/SimpleItemEditor.qml")
set(DRONEHUB_SIMPLE_ITEM_EDITOR_DST
    "${CMAKE_SOURCE_DIR}/src/PlanView/SimpleItemEditor.qml")
set(DRONEHUB_MISSION_SETTINGS_EDITOR_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/MissionSettingsEditor.qml")
set(DRONEHUB_MISSION_SETTINGS_EDITOR_DST
    "${CMAKE_SOURCE_DIR}/src/PlanView/MissionSettingsEditor.qml")
set(DRONEHUB_APP_SETTINGS_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/AppSettings.qml")
set(DRONEHUB_APP_SETTINGS_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/AppSettings.qml")
set(DRONEHUB_TOOL_INDICATOR_PAGE_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/Controls/ToolIndicatorPage.qml")
set(DRONEHUB_TOOL_INDICATOR_PAGE_DST
    "${CMAKE_SOURCE_DIR}/src/QmlControls/ToolIndicatorPage.qml")
set(DRONEHUB_MAIN_WINDOW_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/res/Custom/qml/QGroundControl/MainWindow/MainWindow.qml")
set(DRONEHUB_MAIN_WINDOW_DST
    "${CMAKE_SOURCE_DIR}/src/MainWindow/MainWindow.qml")

# Configure-time sync of EVERY override (all DRONEHUB_<KEY>_SRC / _DST pairs).
# custom/ is add_subdirectory()'d (core CMakeLists.txt:279) BEFORE src/ (line 358), so the files
# must already be in place when qt_add_qml_module() inspects its QML_FILES and when qmlcachegen
# runs. A build-time-only copy (DroneHubSyncFlyViewLayer below) loses that race and leaves stale
# core copies (this was the cause of "override changes don't show up" until a second build).
get_cmake_property(_dronehub_all_vars VARIABLES)
list(SORT _dronehub_all_vars)
set(_dronehub_sync_commands "")
set(_dronehub_all_srcs "")
foreach(_dronehub_var IN LISTS _dronehub_all_vars)
    if(_dronehub_var MATCHES "^DRONEHUB_(.+)_SRC$")
        set(_dronehub_key "${CMAKE_MATCH_1}")
        set(_cfg_src "${${_dronehub_var}}")
        set(_cfg_dst "${DRONEHUB_${_dronehub_key}_DST}")
        if(_cfg_dst AND EXISTS "${_cfg_src}")
            execute_process(
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_cfg_src}" "${_cfg_dst}"
                COMMAND_ERROR_IS_FATAL ANY
            )
            list(APPEND _dronehub_all_srcs "${_cfg_src}")
            list(APPEND _dronehub_sync_commands COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_cfg_src}" "${_cfg_dst}")
        endif()
    endif()
endforeach()

add_custom_target(DroneHubSyncFlyViewLayer ALL
    ${_dronehub_sync_commands}
    DEPENDS ${_dronehub_all_srcs}
    COMMENT "Sync DroneHub custom QML into QGC qmlcache sources"
    VERBATIM
)
if(TARGET FlyViewModule)
    add_dependencies(FlyViewModule DroneHubSyncFlyViewLayer)
endif()
if(TARGET QGroundControlControlsModule)
    add_dependencies(QGroundControlControlsModule DroneHubSyncFlyViewLayer)
endif()
if(TARGET ToolbarModule)
    add_dependencies(ToolbarModule DroneHubSyncFlyViewLayer)
endif()
if(TARGET PlanViewModule)
    add_dependencies(PlanViewModule DroneHubSyncFlyViewLayer)
endif()
if(TARGET QGroundControlModule)
    add_dependencies(QGroundControlModule DroneHubSyncFlyViewLayer)
endif()
if(TARGET ${CMAKE_PROJECT_NAME})
    add_dependencies(${CMAKE_PROJECT_NAME} DroneHubSyncFlyViewLayer)
endif()

# macOS: one Finder-visible .app (build/DroneHubGCS.app → Release/DroneHubGCS.app).
# Only in this repository: CI and other clones of QGroundControl have no tools/ beside them.
if(APPLE AND EXISTS "${CMAKE_SOURCE_DIR}/../tools/sync-dhgcs-app.sh")
    add_custom_target(DroneHubSyncAppBundle ALL
        COMMAND "${CMAKE_SOURCE_DIR}/../tools/sync-dhgcs-app.sh" "${CMAKE_BINARY_DIR}"
        COMMENT "Symlink build/DroneHubGCS.app to Release bundle"
        VERBATIM
    )
    if(TARGET ${CMAKE_PROJECT_NAME})
        add_dependencies(DroneHubSyncAppBundle ${CMAKE_PROJECT_NAME})
    endif()
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_dronehub_all_srcs})

# ქართული თარგმანი (qgc_ka.ts) — core ავტომატურად glob-ავს translations/qgc_*.ts-ს
# (core CMakeLists.txt:531). bootstrap.sh symlink-ავს ჩვენს qgc_ka.ts-ს იქ. აქ wiring საჭირო არ არის.

if(APPLE)
    message(STATUS "DroneHub GCS: Removing missing AGL framework from Qt6 targets to prevent link failure on modern macOS SDKs")
    set(qt_targets_to_patch
        Qt6::Gui
        Qt6::OpenGL
        Qt6::Quick
        Qt6::QuickWidgets
        Qt6::QuickControls2
        Qt6::QuickTemplates2
        Qt6::Core
        Qt6::Widgets
        Qt6::Location
        Qt6::Positioning
    )
    foreach(qt_target ${qt_targets_to_patch})
        if(TARGET ${qt_target})
            get_target_property(link_libs ${qt_target} INTERFACE_LINK_LIBRARIES)
            if(link_libs)
                set(new_link_libs "")
                set(patched FALSE)
                foreach(lib ${link_libs})
                    if(lib MATCHES "AGL")
                        set(patched TRUE)
                    else()
                        list(APPEND new_link_libs "${lib}")
                    endif()
                endforeach()
                if(patched)
                    message(STATUS "  Patched ${qt_target} to remove AGL dependency")
                    set_target_properties(${qt_target} PROPERTIES INTERFACE_LINK_LIBRARIES "${new_link_libs}")
                endif()
            endif()
        endif()
    endforeach()
endif()

# Tests with a simulated vehicle; the target exists only after the root file has created it
if(QGC_BUILD_TESTING)
    cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL include [[${CMAKE_CURRENT_SOURCE_DIR}/test/qgc/tests.cmake]])")
endif()

# Remote control of the app for tools/sitl. OFF in everything that is released: whoever can give it commands
# commands the vehicle.
option(DRONEHUB_TEST_DRIVER "Compile the test driver into the app (never for a release)" OFF)
if(DRONEHUB_TEST_DRIVER)
    if(QGC_STABLE_BUILD)
        message(FATAL_ERROR "DroneHub: DRONEHUB_TEST_DRIVER cannot be in a stable build")
    endif()
    if(WIN32 OR ANDROID OR IOS OR EMSCRIPTEN)
        message(FATAL_ERROR "DroneHub: DRONEHUB_TEST_DRIVER is for Linux and macOS")
    endif()
    message(WARNING "DroneHub: TEST build, the app takes commands on stdin. Do not distribute it.")
    cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL include [[${CMAKE_CURRENT_SOURCE_DIR}/test/driver/driver.cmake]])")
endif()
