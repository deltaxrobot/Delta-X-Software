QT += core testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_worker_thread_shutdown

INCLUDEPATH += $$PWD/../../include

SOURCES += \
    $$PWD/tst_worker_thread_shutdown.cpp \
    $$PWD/../../src/WorkerThreadShutdown.cpp

HEADERS += \
    $$PWD/../../include/WorkerThreadShutdown.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
