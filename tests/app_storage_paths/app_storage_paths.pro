QT += core testlib
QT -= gui
CONFIG += testcase console c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_app_storage_paths
INCLUDEPATH += $$PWD/../../include
SOURCES += $$PWD/tst_app_storage_paths.cpp $$PWD/../../src/AppStoragePaths.cpp $$PWD/../../src/RotatingMessageLog.cpp
HEADERS += $$PWD/../../include/AppStoragePaths.h

include($$PWD/../common/test_isolation.pri)
