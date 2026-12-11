set(DELTA_X_PYLON_ROOT "" CACHE PATH
    "Basler pylon Development directory (contains include/ and lib/x64/)")
set(DELTA_X_MVS_ROOT "" CACHE PATH
    "Hikrobot MVS Development directory (contains Includes/ and Libraries/win64/)")

if(DELTA_X_ALLOW_LEGACY_VENDOR_SDKS)
    if(NOT DELTA_X_PYLON_ROOT)
        set(DELTA_X_PYLON_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/3rd-party/pylon")
    endif()
    if(NOT DELTA_X_MVS_ROOT)
        set(DELTA_X_MVS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/3rd-party/mvs")
    endif()
    message(WARNING
        "Building against quarantined legacy camera SDK files. "
        "Do not redistribute them in public artifacts.")
endif()

if(NOT DELTA_X_PYLON_ROOT OR NOT DELTA_X_MVS_ROOT)
    message(FATAL_ERROR
        "Industrial camera plugin requires -DDELTA_X_PYLON_ROOT=<pylon Development> "
        "and -DDELTA_X_MVS_ROOT=<MVS Development>. For local migration testing "
        "only, use -DDELTA_X_ALLOW_LEGACY_VENDOR_SDKS=ON.")
endif()

find_path(DELTA_X_PYLON_INCLUDE_DIR
    NAMES pylon/PylonIncludes.h
    HINTS "${DELTA_X_PYLON_ROOT}"
    PATH_SUFFIXES include
    NO_DEFAULT_PATH
    REQUIRED
)
find_path(DELTA_X_MVS_INCLUDE_DIR
    NAMES MvCameraControl.h
    HINTS "${DELTA_X_MVS_ROOT}"
    PATH_SUFFIXES Includes include
    NO_DEFAULT_PATH
    REQUIRED
)
find_library(DELTA_X_MVS_LIBRARY
    NAMES MvCameraControl
    HINTS "${DELTA_X_MVS_ROOT}"
    PATH_SUFFIXES Libraries/win64 lib/x64 lib
    NO_DEFAULT_PATH
    REQUIRED
)

set(_deltax_pylon_library_hints
    "${DELTA_X_PYLON_ROOT}/lib/x64"
    "${DELTA_X_PYLON_ROOT}/lib64"
    "${DELTA_X_PYLON_ROOT}/lib"
)
foreach(_library IN ITEMS
        PylonBase_v9
        PylonUtility_v9
        PylonGUI_v9
        GCBase_MD_VC141_v3_1_Basler_pylon
        GenApi_MD_VC141_v3_1_Basler_pylon)
    string(TOUPPER "${_library}" _variable_name)
    find_library(DELTA_X_${_variable_name}_LIBRARY
        NAMES "${_library}"
        HINTS ${_deltax_pylon_library_hints}
        NO_DEFAULT_PATH
        REQUIRED
    )
    list(APPEND DELTA_X_PYLON_LIBRARIES "${DELTA_X_${_variable_name}_LIBRARY}")
endforeach()
