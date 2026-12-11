QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_cell_scene
INCLUDEPATH += $$PWD/../../include
SOURCES += $$PWD/tst_cell_scene.cpp $$PWD/../../src/CellScene.cpp \
    $$PWD/../../src/CellViewport.cpp $$PWD/../../src/CellMeshes.cpp \
    $$PWD/../../src/VariableManager.cpp $$PWD/../variable_manager/UnityTool_stub.cpp
HEADERS += $$PWD/../../include/CellScene.h $$PWD/../../include/VariableManager.h

include($$PWD/../common/test_isolation.pri)
