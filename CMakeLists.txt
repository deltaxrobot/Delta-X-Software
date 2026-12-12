cmake_minimum_required(VERSION 3.21)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION.txt" DELTA_X_VERSION
     LIMIT_COUNT 1)
string(STRIP "${DELTA_X_VERSION}" DELTA_X_VERSION)
if(NOT DELTA_X_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "VERSION.txt must contain one semantic version (x.y.z)")
endif()

project(DeltaXSoftware VERSION "${DELTA_X_VERSION}" LANGUAGES CXX)

set(DELTA_X_SOURCE_REVISION "source-export")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" describe --always --dirty --abbrev=12
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE _deltax_revision
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _deltax_git_result
    )
    if(_deltax_git_result EQUAL 0 AND
       _deltax_revision MATCHES "^[A-Za-z0-9._/-]+$")
        set(DELTA_X_SOURCE_REVISION "${_deltax_revision}")
    endif()
endif()
message(STATUS "Delta X build: ${PROJECT_VERSION} (${DELTA_X_SOURCE_REVISION})")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}/ui")

find_package(Qt6 6.2 REQUIRED COMPONENTS
    Core
    Gui
    Widgets
    SerialPort
    Network
    PrintSupport
    Multimedia
    Svg
    SvgWidgets
    Concurrent
)

include(cmake/DeltaXOpenCV.cmake)

file(GLOB DELTA_X_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/device/*.cpp"
)
file(GLOB DELTA_X_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/device/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/sdk/*.h"
)
file(GLOB DELTA_X_FORMS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/ui/*.ui"
)

option(DELTA_X_CELL_SCENE_SMOKE "Build an isolated Cell 3D integration test entry point" OFF)
option(DELTA_X_VISION_SOAK "Build the isolated camera and YOLO endurance test entry point" OFF)
if(DELTA_X_CELL_SCENE_SMOKE AND DELTA_X_VISION_SOAK)
    message(FATAL_ERROR "Select one diagnostic entry point per build directory")
endif()
if(DELTA_X_VISION_SOAK)
    list(REMOVE_ITEM DELTA_X_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
    list(APPEND DELTA_X_SOURCES tests/vision_soak/VisionSoak.cpp tests/common/TestIsolation.cpp)
endif()
if(DELTA_X_CELL_SCENE_SMOKE)
    find_package(Qt6 6.2 REQUIRED COMPONENTS Test)
    list(REMOVE_ITEM DELTA_X_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
    list(APPEND DELTA_X_SOURCES tests/cell_scene/CellSceneSmoke.cpp)
endif()

qt_add_executable(DeltaRobotSoftware
    WIN32
    MACOSX_BUNDLE
    MANUAL_FINALIZATION
    ${DELTA_X_SOURCES}
    ${DELTA_X_HEADERS}
    ${DELTA_X_FORMS}
    resource.qrc
)

set(DELTA_X_DETECTOR_SCRIPTS
    script-example/deltax_vision.py
    script-example/receive_image_json.py
    script-example/opencv_detect.py
    script-example/yolov8_detect.py)
set(DELTA_X_YOLO_RUNTIME
    script-example/yolo-runtime/pyproject.toml
    script-example/yolo-runtime/uv.lock
    script-example/yolo-runtime/UV-LICENSE)
find_program(DELTA_X_UV_EXECUTABLE NAMES uv HINTS "$ENV{HOME}/.local/bin")
if(NOT DELTA_X_UV_EXECUTABLE AND APPLE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_yolo_tools "${CMAKE_BINARY_DIR}/yolo-tools")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/stage-yolo-installer.py"
                    "${_yolo_tools}" COMMAND_ERROR_IS_FATAL ANY)
    set(DELTA_X_UV_EXECUTABLE "${_yolo_tools}/uv" CACHE FILEPATH "YOLO runtime installer" FORCE)
endif()
if(DELTA_X_UV_EXECUTABLE)
    list(APPEND DELTA_X_YOLO_RUNTIME "${DELTA_X_UV_EXECUTABLE}")
endif()
if(APPLE)
    set_source_files_properties(${DELTA_X_DETECTOR_SCRIPTS} PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources/script-example")
    set_source_files_properties(${DELTA_X_YOLO_RUNTIME} PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources/script-example/yolo-runtime")
    target_sources(DeltaRobotSoftware PRIVATE ${DELTA_X_DETECTOR_SCRIPTS} ${DELTA_X_YOLO_RUNTIME})
endif()

target_include_directories(DeltaRobotSoftware PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/device"
    "${CMAKE_CURRENT_SOURCE_DIR}/sdk"
)

target_compile_definitions(DeltaRobotSoftware PRIVATE
    DELTA_X_VERSION_STRING="${PROJECT_VERSION}"
    DELTA_X_SOURCE_REVISION="${DELTA_X_SOURCE_REVISION}"
)

target_link_libraries(DeltaRobotSoftware PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::SerialPort
    Qt6::Network
    Qt6::PrintSupport
    Qt6::Multimedia
    Qt6::Svg
    Qt6::SvgWidgets
    Qt6::Concurrent
    DeltaX::OpenCV
)

if(DELTA_X_CELL_SCENE_SMOKE)
    target_link_libraries(DeltaRobotSoftware PRIVATE Qt6::Test)
    set_target_properties(DeltaRobotSoftware PROPERTIES
        OUTPUT_NAME DeltaXCellSceneSmoke
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/diagnostics")
endif()

if(DELTA_X_VISION_SOAK)
    set_target_properties(DeltaRobotSoftware PROPERTIES
        OUTPUT_NAME DeltaXVisionSoak
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/diagnostics")
endif()

if(WIN32)
    target_link_libraries(DeltaRobotSoftware PRIVATE strmiids mfuuid ole32 oleaut32 user32)
    # Give the executable its icon in Explorer and the taskbar.
    set(DELTA_X_WINDOWS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/delta_x_logo_96x96.ico")
    configure_file(resources/windows/DeltaRobotSoftware.rc.in
        "${CMAKE_CURRENT_BINARY_DIR}/DeltaRobotSoftware.rc" @ONLY)
    target_sources(DeltaRobotSoftware PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/DeltaRobotSoftware.rc")
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    # Unused parameters are common in Qt slots and plugin interfaces; the rest
    # of these warnings point at real mistakes, so keep the build free of them.
    target_compile_options(DeltaRobotSoftware PRIVATE
        -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

if(MSVC)
    target_compile_options(DeltaRobotSoftware PRIVATE
        /Zc:__cplusplus
        /permissive-
        /bigobj
        /FS
        $<$<CONFIG:Debug>:/Z7>
    )
endif()

set_target_properties(DeltaRobotSoftware PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME "Delta X Software"
    MACOSX_BUNDLE_GUI_IDENTIFIER "deltaxrobotics.DeltaRobotSoftware"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/Info.plist"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
)

if(APPLE AND DELTA_X_VISION_SOAK)
    set_target_properties(DeltaRobotSoftware PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER "deltaxrobotics.DeltaXVisionSoak"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_ROOT}/Modules/MacOSXBundleInfo.plist.in")
endif()

# On a new Mac build, prefer the single available development identity. Cache
# the choice so subsequent builds never switch teams as keychains change.
if(APPLE AND NOT DEFINED DELTAX_MACOS_CODESIGN_IDENTITY)
    execute_process(COMMAND /usr/bin/security find-identity -v -p codesigning
        OUTPUT_VARIABLE _deltax_identities ERROR_QUIET)
    string(REGEX MATCHALL "[0-9A-Fa-f]+ \"Apple Development: [^\"\n]+\""
        _deltax_developers "${_deltax_identities}")
    list(LENGTH _deltax_developers _deltax_developer_count)
    if(_deltax_developer_count EQUAL 1)
        string(REGEX MATCH "^[0-9A-Fa-f]+" _deltax_default_identity "${_deltax_developers}")
    elseif(_deltax_developer_count GREATER 1)
        message(STATUS "Multiple Apple Development identities; set DELTAX_MACOS_CODESIGN_IDENTITY to select one.")
    endif()
endif()
set(DELTAX_MACOS_CODESIGN_IDENTITY "${_deltax_default_identity}" CACHE STRING
    "macOS code signing identity for the app bundle (empty: ad-hoc)")
if(APPLE AND DELTAX_MACOS_CODESIGN_IDENTITY)
    add_custom_command(TARGET DeltaRobotSoftware POST_BUILD
        COMMAND codesign --force --sign "${DELTAX_MACOS_CODESIGN_IDENTITY}"
                --identifier "$<TARGET_PROPERTY:DeltaRobotSoftware,MACOSX_BUNDLE_GUI_IDENTIFIER>" --timestamp=none
                "$<TARGET_BUNDLE_DIR:DeltaRobotSoftware>"
        COMMAND codesign --verify --strict "$<TARGET_BUNDLE_DIR:DeltaRobotSoftware>"
        COMMENT "Signing DeltaRobotSoftware.app"
        VERBATIM)
endif()

include(GNUInstallDirs)
add_executable(delta-x-cli cli/main.cpp cli/McpStdio.cpp cli/McpStdio.h include/CliProtocol.h)
find_package(Threads REQUIRED)
target_include_directories(delta-x-cli PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(delta-x-cli PRIVATE
    DELTA_X_VERSION_STRING="${PROJECT_VERSION}"
    DELTA_X_SOURCE_REVISION="${DELTA_X_SOURCE_REVISION}")
target_link_libraries(delta-x-cli PRIVATE Qt6::Core Qt6::Network Threads::Threads)
install(TARGETS delta-x-cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(TARGETS DeltaRobotSoftware
    BUNDLE DESTINATION .
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
if(NOT APPLE)
    install(PROGRAMS ${DELTA_X_YOLO_RUNTIME} DESTINATION "${CMAKE_INSTALL_BINDIR}/script-example/yolo-runtime")
    install(FILES ${DELTA_X_DETECTOR_SCRIPTS} DESTINATION "${CMAKE_INSTALL_BINDIR}/script-example")
endif()
install(FILES version.json DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware")
install(FILES
    README.md
    LICENSE
    NOTICE
    THIRD_PARTY_NOTICES.md
    licenses/OpenCV-notice.md
    licenses/Qt-runtime-notice.md
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware"
)
install(DIRECTORY docs/
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware/docs"
    FILES_MATCHING
    PATTERN "*.md"
    PATTERN "*.png"
    PATTERN "*.docx"
)
install(FILES script-example/yolo-training/README.md script-example/yolo-training/train_pose.py
    script-example/yolo-training/requirements.txt
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware/script-example/yolo-training")
install(DIRECTORY script-example/multi-robot-sorting/
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware/examples/multi-robot-sorting"
)
install(FILES script-example/cli-smoke.gcode
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware/examples")
install(DIRECTORY script-example/gscript-command-tour/
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware/examples/gscript-command-tour")
install(DIRECTORY script-example/robot-workshop/
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware/examples/robot-workshop"
    FILES_MATCHING PATTERN "*.gcode")
install(DIRECTORY script-example/drawing/
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware/examples/drawing")
install(DIRECTORY script-example/block-programming/
    DESTINATION "${CMAKE_INSTALL_DATADIR}/DeltaXSoftware/examples/block-programming")

# OpenCV's official Windows package exposes imported libraries but its runtime
# DLL is not copied by windeployqt. CPack artifacts need it next to the app.
# The separately audited public packager still performs its own pinned-runtime
# verification and does not depend on this contributor-package rule.
if(WIN32 AND OpenCV_LIB_PATH)
    file(GLOB DELTA_X_OPENCV_RUNTIME_DLLS CONFIGURE_DEPENDS
        "${OpenCV_LIB_PATH}/../bin/opencv_world*.dll"
    )
    list(FILTER DELTA_X_OPENCV_RUNTIME_DLLS EXCLUDE REGEX "d\\.dll$")
    if(DELTA_X_OPENCV_RUNTIME_DLLS)
        install(FILES ${DELTA_X_OPENCV_RUNTIME_DLLS}
            DESTINATION "${CMAKE_INSTALL_BINDIR}")
    else()
        message(WARNING
            "OpenCV runtime DLL was not found next to ${OpenCV_LIB_PATH}; "
            "the contributor package may require OpenCV on PATH")
    endif()
endif()

if(APPLE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(ARAVIS QUIET IMPORTED_TARGET "aravis-0.8>=0.8.25")
    endif()
endif()
option(DELTA_X_BUILD_INDUSTRIAL_CAMERA_PLUGIN
    "Build the optional Basler/Hikrobot industrial camera plugin" "${ARAVIS_FOUND}")
option(DELTA_X_ALLOW_LEGACY_VENDOR_SDKS
    "Allow camera plugin builds against quarantined vendored SDK snapshots" OFF)
option(DELTA_X_BUILD_REFERENCE_PLUGIN
    "Build the API v3 reference inspection plugin" OFF)
option(DELTA_X_BUILD_BLOCK_PROGRAMMING_PLUGIN
    "Build the native block programming plugin" ON)

if(DELTA_X_BUILD_BLOCK_PROGRAMMING_PLUGIN)
    add_subdirectory(plugin/BlockProgramming)
endif()

if(DELTA_X_BUILD_REFERENCE_PLUGIN)
    add_subdirectory(sdk/examples/inspection-plugin)
endif()

if(DELTA_X_BUILD_INDUSTRIAL_CAMERA_PLUGIN)
    if(NOT (WIN32 OR APPLE))
        message(FATAL_ERROR "The industrial camera plugin supports Windows and macOS")
    endif()
    add_subdirectory(plugin/IndustrialCamera)
endif()

qt_finalize_executable(DeltaRobotSoftware)

# Copy Qt plugins and runtime dependencies into install/package trees when the
# selected shared Qt build supports the deployment API. Distribution-provided
# Qt 6.2 Linux kits remain valid and produce a system-dependent TGZ.
if(COMMAND qt_generate_deploy_app_script)
    qt_generate_deploy_app_script(
        TARGET DeltaRobotSoftware
        OUTPUT_SCRIPT DELTA_X_QT_DEPLOY_SCRIPT
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
    install(SCRIPT "${DELTA_X_QT_DEPLOY_SCRIPT}")
    qt_generate_deploy_app_script(
        TARGET delta-x-cli
        OUTPUT_SCRIPT DELTA_X_CLI_DEPLOY_SCRIPT
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
    install(SCRIPT "${DELTA_X_CLI_DEPLOY_SCRIPT}")
endif()

set(CPACK_PACKAGE_NAME "DeltaXSoftware")
set(CPACK_PACKAGE_VENDOR "Delta X Robotics")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Control and programming platform for Delta robots")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME
    "DeltaXSoftware-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_VERBATIM_VARIABLES YES)
if(WIN32)
    set(CPACK_GENERATOR "ZIP")
elseif(APPLE)
    set(CPACK_GENERATOR "DragNDrop")
    set(CPACK_DMG_VOLUME_NAME "Delta X Software ${PROJECT_VERSION}")
else()
    set(CPACK_GENERATOR "TGZ")
endif()
include(CPack)
