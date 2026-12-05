if(APPLE)
    if(NOT TARGET PkgConfig::ARAVIS)
        message(FATAL_ERROR "Install Aravis 0.8 (brew install aravis) and reconfigure.")
    endif()
    set(_camera_backend_sources xcamaravis.cpp)
else()
    include("${CMAKE_CURRENT_SOURCE_DIR}/WindowsCameraSDKs.cmake")
    set(_camera_backend_sources xcambasler.cpp xcamhik.cpp)
endif()

set(_deltax_plugin_sources
    CameraReader.cpp
    IndustrialCameraPlugin.cpp
    form.cpp
    xcam.cpp
    ${_camera_backend_sources}
    xcammanager.cpp
    CameraReader.h
    ImageUnity.h
    IndustrialCameraPlugin.h
    form.h
    xcam.h
    xcammanager.h
    form.ui
    IndustrialCameraPlugin.json
    "${PROJECT_SOURCE_DIR}/sdk/DeltaXPlugin.h"
    "${PROJECT_SOURCE_DIR}/sdk/DeltaXPluginV2.h"
    "${PROJECT_SOURCE_DIR}/sdk/DeltaXPanelProvider.h"
    "${PROJECT_SOURCE_DIR}/sdk/DeltaXCommandProvider.h"
    "${PROJECT_SOURCE_DIR}/sdk/DeltaXPluginMetadata.h"
)

add_library(IndustrialCameraPlugin MODULE ${_deltax_plugin_sources})

target_compile_definitions(IndustrialCameraPlugin PRIVATE
    QT_DISABLE_DEPRECATED_BEFORE=0x060000
)
target_include_directories(IndustrialCameraPlugin PRIVATE
    "${PROJECT_SOURCE_DIR}/sdk"
    "${DELTA_X_PYLON_INCLUDE_DIR}"
    "${DELTA_X_MVS_INCLUDE_DIR}"
)
target_link_libraries(IndustrialCameraPlugin PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    DeltaX::OpenCV
    ${DELTA_X_MVS_LIBRARY}
    ${DELTA_X_PYLON_LIBRARIES}
)

if(APPLE)
    target_compile_definitions(IndustrialCameraPlugin PRIVATE DELTA_X_ARAVIS)
    target_link_libraries(IndustrialCameraPlugin PRIVATE PkgConfig::ARAVIS)
endif()

if(MSVC)
    target_compile_options(IndustrialCameraPlugin PRIVATE
        /Zc:__cplusplus
        /permissive-
        /bigobj
        /FS
        /wd4828
    )
    target_link_options(IndustrialCameraPlugin PRIVATE
        /DELAYLOAD:MvCameraControl.dll
        /DELAYLOAD:GCBase_MD_VC141_v3_1_Basler_pylon.dll
        /DELAYLOAD:PylonUtility_v9.dll
        /DELAYLOAD:PylonBase_v9.dll
    )
    target_link_libraries(IndustrialCameraPlugin PRIVATE delayimp)
endif()

if(APPLE)
    set(_plugin_destination "DeltaRobotSoftware.app/Contents/PlugIns/deltax")
    set(_plugin_output "${CMAKE_BINARY_DIR}/${_plugin_destination}")
    add_dependencies(DeltaRobotSoftware IndustrialCameraPlugin)
else()
    set(_plugin_destination plugin)
    set(_plugin_output "${CMAKE_BINARY_DIR}/plugin")
endif()

set_target_properties(IndustrialCameraPlugin PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${_plugin_output}"
    RUNTIME_OUTPUT_DIRECTORY "${_plugin_output}"
)

install(TARGETS IndustrialCameraPlugin
    LIBRARY DESTINATION "${_plugin_destination}"
    RUNTIME DESTINATION "${_plugin_destination}"
)
