# ============================================================================
# TagTracker Custom Plugin
# ============================================================================

message(STATUS "QGC: Adding TagTracker Custom Plugin")

# ============================================================================
# Custom Android Package Template
# ============================================================================

if(ANDROID)
    set(CUSTOM_ANDROID_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")
    file(GLOB_RECURSE CUSTOM_ANDROID_FILES
        CONFIGURE_DEPENDS
        LIST_DIRECTORIES FALSE
        "${CUSTOM_ANDROID_DIR}/*"
    )

    # Only overlay when there is something to overlay; otherwise upstream's android/ is used as-is.
    if(CUSTOM_ANDROID_FILES)
        set(DEFAULT_ANDROID_DIR "${CMAKE_SOURCE_DIR}/android")
        set(FINAL_ANDROID_DIR "${CMAKE_BINARY_DIR}/${QGC_CUSTOM_DIR}/android")

        # Recreate the merge so removed source files cannot remain stale.
        file(REMOVE_RECURSE "${FINAL_ANDROID_DIR}")
        file(COPY "${DEFAULT_ANDROID_DIR}/" DESTINATION "${FINAL_ANDROID_DIR}")
        file(COPY "${CUSTOM_ANDROID_DIR}/" DESTINATION "${FINAL_ANDROID_DIR}")

        set(QGC_ANDROID_PACKAGE_SOURCE_DIR "${FINAL_ANDROID_DIR}")
        set(QGC_ANDROID_PACKAGE_SOURCE_DIR "${FINAL_ANDROID_DIR}" PARENT_SCOPE)
    endif()
endif()

# ============================================================================
# QML Resource Overrides
# ============================================================================
# Loaded through CustomOverrideInterceptor: a request for qrc:/qml/<path>
# resolves to :/Custom/qml/<path> when that alias exists.

set(CUSTOM_QML_OVERRIDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ResourceOverrides/FlyView/CustomGuidedActionsController.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ResourceOverrides/FlyView/FlyViewAdditionalCustomActionsList.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ResourceOverrides/FlyView/FlyViewCustomLayer.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ResourceOverrides/FlyView/FlyViewToolStrip.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ResourceOverrides/FlyView/MultiRotorChecklist.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ResourceOverrides/FlyView/PreVehicleChecks.qml"
)
foreach(_override IN LISTS CUSTOM_QML_OVERRIDES)
    get_filename_component(_override_name "${_override}" NAME)
    set_source_files_properties("${_override}"
        PROPERTIES QT_RESOURCE_ALIAS "QGroundControl/FlyView/${_override_name}"
    )
endforeach()

qt_add_resources(${CMAKE_PROJECT_NAME} custom_qml_overrides
    PREFIX "/Custom/qml"
    FILES ${CUSTOM_QML_OVERRIDES}
)

# ============================================================================
# Standalone QML loaded by URL
# ============================================================================

set(CUSTOM_URL_LOADED_QML
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ControllerIndicator.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CustomPulseRoseMapItem.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PulseMapItem.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/TagTrackerSettings.qml"
)
qgc_set_qt_resource_alias(${CUSTOM_URL_LOADED_QML})
qt_add_resources(${CMAKE_PROJECT_NAME} custom_url_loaded_qml
    PREFIX "/qml"
    FILES ${CUSTOM_URL_LOADED_QML}
)

# ============================================================================
# JSON / Text Resources
# ============================================================================

set(CUSTOM_JSON_RESOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Settings/Custom.SettingsGroup.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/TagInfo.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/TagManufacturer.json"
)
qgc_set_qt_resource_alias(${CUSTOM_JSON_RESOURCES})
qt_add_resources(${CMAKE_PROJECT_NAME} custom_json
    PREFIX "/json"
    FILES ${CUSTOM_JSON_RESOURCES}
)

set(CUSTOM_RES_RESOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/TagInfo.txt"
    "${CMAKE_SOURCE_DIR}/resources/action.svg"
)
qgc_set_qt_resource_alias(${CUSTOM_RES_RESOURCES})
qt_add_resources(${CMAKE_PROJECT_NAME} custom_res
    PREFIX "/res"
    FILES ${CUSTOM_RES_RESOURCES}
)

# Replaces upstream branding via CustomOverrideInterceptor (qrc:/res/<name> -> :/Custom/res/<name>).
#   QGCLogoFull/QGCLogoArrow: toolbar logo and map GCS marker (without/with heading).
#   QGCLogoWhite: single-color glyph tinted by the theme (Settings menu and settings page icons).
#   qgroundcontrol.ico: Linux window icon.
set(CUSTOM_BRAND_LOGO "${CMAKE_CURRENT_SOURCE_DIR}/res/icons/tagtracker_logo.svg")
set(CUSTOM_BRAND_LOGO_ARROW "${CMAKE_CURRENT_SOURCE_DIR}/res/icons/tagtracker_logo_arrow.svg")
set(CUSTOM_BRAND_LOGO_MONO "${CMAKE_CURRENT_SOURCE_DIR}/res/icons/tagtracker_logo_mono.svg")
set(CUSTOM_BRAND_WINDOW_ICON "${CMAKE_CURRENT_SOURCE_DIR}/res/icons/tagtracker.ico")
set_source_files_properties("${CUSTOM_BRAND_LOGO}" PROPERTIES QT_RESOURCE_ALIAS "QGCLogoFull.svg")
set_source_files_properties("${CUSTOM_BRAND_LOGO_ARROW}" PROPERTIES QT_RESOURCE_ALIAS "QGCLogoArrow.svg")
set_source_files_properties("${CUSTOM_BRAND_LOGO_MONO}" PROPERTIES QT_RESOURCE_ALIAS "QGCLogoWhite.svg")
set_source_files_properties("${CUSTOM_BRAND_WINDOW_ICON}" PROPERTIES QT_RESOURCE_ALIAS "qgroundcontrol.ico")
qt_add_resources(${CMAKE_PROJECT_NAME} custom_brand
    PREFIX "/Custom/res"
    FILES ${CUSTOM_BRAND_LOGO} ${CUSTOM_BRAND_LOGO_ARROW} ${CUSTOM_BRAND_LOGO_MONO} ${CUSTOM_BRAND_WINDOW_ICON}
)

# ============================================================================
# QGroundControl.CustomControls QML Module
# ============================================================================

qt_add_library(CustomControlsModule STATIC)
qgc_configure_target(CustomControlsModule)

qgc_set_qt_resource_alias(
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomGuidedActionAutoDetection.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomGuidedActionStartRotation.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomGuidedActionStartGrid.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomGuidedActionStartStopDetection.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/RotationRose.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SimpleRotationView.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TagInfoDialog.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TagManufacturersDialog.qml
)

qt_add_qml_module(CustomControlsModule
    URI QGroundControl.CustomControls
    VERSION 1.0
    RESOURCE_PREFIX /qml
    QML_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomGuidedActionAutoDetection.qml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomGuidedActionStartRotation.qml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomGuidedActionStartGrid.qml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomGuidedActionStartStopDetection.qml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/RotationRose.qml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/SimpleRotationView.qml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/TagInfoDialog.qml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/TagManufacturersDialog.qml
    NO_PLUGIN
)

# ============================================================================
# Custom Plugin Sources
# ============================================================================

set(CUSTOM_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AutoGrid/AutoGridPreview.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AutoGrid/AutoGridPreview.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AutoGrid/AutoGridSurveyBuilder.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AutoGrid/AutoGridSurveyBuilder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CompanionLogDownloader.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CompanionLogDownloader.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CSVLogManager.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CSVLogManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomLoggingCategory.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomLoggingCategory.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomOptions.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomOptions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomPlugin.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CustomPlugin.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Settings/CustomSettings.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Settings/CustomSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DetectorInfo.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DetectorInfo.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DetectorList.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/DetectorList.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/OperationProgress.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/OperationProgress.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PulseLogSidecar.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PulseLogSidecar.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PulseMapItem.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PythonDetectorInfo.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PythonDetectorInfo.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PulseRoseMapItem.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/RotationInfo.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/RotationInfo.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SliceInfo.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SliceInfo.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TagDatabase.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TagDatabase.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TunnelProtocolText.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TunnelProtocolText.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TelemetryPairing.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/TelemetryPairing.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UavrtDetectorInfo.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UavrtDetectorInfo.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/AutoGridStateMachine.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/AutoGridStateMachine.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/CustomState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/CustomState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/CustomStateMachine.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/CustomStateMachine.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/ErrorTransition.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/FactWaitForValueTarget.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/FactWaitForValueTarget.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/GuidedModeCancelledTransition.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/HeadingSettleState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/HeadingSettleState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/PythonCaptureAtSliceState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/PythonCaptureAtSliceState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/PythonRotateAndCaptureState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/PythonRotateAndCaptureState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/PythonWaitForDetectionResultState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/PythonWaitForDetectionResultState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/PythonWaitForFinishOutcomeState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/PythonWaitForFinishOutcomeState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/SayState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/SendTagsState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/SendTagsState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/SendTunnelCommandState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/SendTunnelCommandState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/SetFlightModeState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/SetFlightModeState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/StartDetectionState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/StartDetectionState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/StopDetectionState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/StopDetectionState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/TakeoffState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/TakeoffState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/UploadMissionState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/UploadMissionState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/YawSweepState.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine/YawSweepState.h
)

if(QGC_BUILD_TESTING)
    # Tests compile in QGCUnitTests, which carries the test include directories. test/ creates
    # that target after this directory is processed, hence the deferred call. Its arguments are
    # expanded when it runs in the root directory, so CMAKE_CURRENT_SOURCE_DIR cannot be used.
    cmake_language(
        DEFER DIRECTORY "${CMAKE_SOURCE_DIR}"
        CALL target_sources QGCUnitTests PRIVATE
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridAcceptanceTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridAcceptanceTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridEditorUITest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridEditorUITest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridPreviewTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridPreviewTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridSurveyBuilderTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridSurveyBuilderTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/AutoGridTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/CustomStateMachineTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/CustomStateMachineTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/OperationProgressTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/OperationProgressTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/PulseLogFolderTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/PulseLogFolderTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/TagTrackerPulseDisplayTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/TagTrackerPulseDisplayTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/TunnelProtocolTextTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/TunnelProtocolTextTest.h
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/TelemetryPairingTest.cc
        ${CMAKE_SOURCE_DIR}/${QGC_CUSTOM_DIR}/test/TelemetryPairingTest.h
    )

    # Auto Grid reference plans, written from the spec, read by AutoGridAcceptanceTest as :/unittest/autogrid_ref/*.plan
    file(GLOB CUSTOM_AUTOGRID_REF_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test/data/autogrid_ref/*.plan")
    qt_add_resources(${CMAKE_PROJECT_NAME} custom_autogrid_ref
        PREFIX "/unittest/autogrid_ref"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/test/data/autogrid_ref"
        FILES ${CUSTOM_AUTOGRID_REF_FILES}
    )

    include(QGCTest)
    add_qgc_test(AutoGridAcceptanceTest LABELS Unit)
    add_qgc_test(AutoGridEditorUITest LABELS Integration NoSanitizer TIMEOUT 180)
    add_qgc_test(AutoGridPreviewTest LABELS Unit)
    add_qgc_test(AutoGridSurveyBuilderTest LABELS Unit TIMEOUT 180)
    add_qgc_test(AutoGridTest LABELS Unit TIMEOUT 180)
    add_qgc_test(CustomStateMachineTest LABELS Unit)
    add_qgc_test(OperationProgressTest LABELS Unit)
    add_qgc_test(PulseLogFolderTest LABELS Integration Vehicle)
    add_qgc_test(TagTrackerPulseDisplayTest LABELS Unit)
    add_qgc_test(TunnelProtocolTextTest LABELS Unit)
    add_qgc_test(TelemetryPairingTest LABELS Unit)
endif()

set(CUSTOM_SOURCES ${CUSTOM_SOURCES} PARENT_SCOPE)

# ============================================================================
# Tunnel Protocol (shared with the companion computer firmware)
# ============================================================================
# Header-only repo with no CMakeLists, hence DOWNLOAD_ONLY.

CPMAddPackage(
    NAME              TunnelProtocol
    GITHUB_REPOSITORY DonLakeFlyer/TagTrackerTunnelProtocol
    GIT_TAG           66f6d24ea451a200337ec126c45f908b34aeaed3
    DOWNLOAD_ONLY     TRUE
)

# ============================================================================
# Custom Build Configuration
# ============================================================================

set(CUSTOM_LIBRARIES
    CustomControlsModule
    PARENT_SCOPE
)

set(CUSTOM_INCLUDE_DIRECTORIES
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AutoGrid
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Settings
    ${CMAKE_CURRENT_SOURCE_DIR}/src/StateMachine
    ${TunnelProtocol_SOURCE_DIR}
    PARENT_SCOPE
)

set(CUSTOM_DEFINITIONS
    QGC_CUSTOM_BUILD
    CUSTOMHEADER="CustomPlugin.h"
    CUSTOMCLASS=CustomPlugin
    PARENT_SCOPE
)

set(CUSTOM_QT_COMPONENTS
    Core
    StateMachine
    PARENT_SCOPE
)
