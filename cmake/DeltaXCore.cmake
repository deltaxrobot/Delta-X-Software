# Explicit module membership is also checked by tools/check-architecture.py.
set(DELTA_X_CONTROL_FILES
    src/CellController.cpp
    include/CellController.h
    src/CellSupervisor.cpp
    src/DeviceCommandBroker.cpp
    include/CellSupervisor.h
    include/DeviceCommandBroker.h
    include/ScriptActivity.h
    include/WorkerQuiescence.h
    include/WorkerThreadGroup.h
)
set(DELTA_X_PERSISTENCE_FILES
    src/CellRecovery.cpp
    src/RunJournal.cpp
    include/CellRecovery.h
    include/RunJournal.h
    include/StorageFiles.h
)

set(DELTA_X_LANGUAGE_FILES
    src/GScriptProgram.cpp
    include/GScriptProgram.h
    include/GScriptSyntax.h
    include/GScriptExpression.h
    include/GScriptMath.h
    include/GScriptObjectSource.h
)
add_library(DeltaXLanguage STATIC ${DELTA_X_LANGUAGE_FILES})
add_library(DeltaX::Language ALIAS DeltaXLanguage)

add_library(DeltaXControl STATIC ${DELTA_X_CONTROL_FILES})
add_library(DeltaX::Control ALIAS DeltaXControl)
add_library(DeltaXPersistence STATIC ${DELTA_X_PERSISTENCE_FILES})
add_library(DeltaX::Persistence ALIAS DeltaXPersistence)
foreach(target IN ITEMS DeltaXControl DeltaXPersistence DeltaXLanguage)
    delta_x_enable_warnings(${target})
    target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(${target} PUBLIC Qt6::Core)
    set_target_properties(${target} PROPERTIES AUTOMOC ON AUTOUIC OFF AUTORCC OFF)
endforeach()

option(DELTA_X_BUILD_CORE_TESTS "Build QtCore-only control and recovery tests" OFF)
if(DELTA_X_BUILD_CORE_TESTS)
    enable_testing()
    find_package(Qt6 6.2 REQUIRED COMPONENTS Test)
    add_executable(tst_control_plane tests/control_plane/tst_control_plane.cpp)
    target_link_libraries(tst_control_plane PRIVATE DeltaX::Control DeltaX::Language Qt6::Test)
    add_test(NAME control_plane COMMAND tst_control_plane)
    add_executable(tst_cell_recovery tests/cell_recovery/tst_cell_recovery.cpp)
    target_link_libraries(tst_cell_recovery PRIVATE DeltaX::Persistence Qt6::Test)
    add_test(NAME cell_recovery COMMAND tst_cell_recovery)
    set_tests_properties(control_plane cell_recovery PROPERTIES TIMEOUT 60)
endif()
