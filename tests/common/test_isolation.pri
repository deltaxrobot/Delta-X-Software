# Keeps a test suite out of the operator's settings and data folders.
# Every suite's .pro includes this file last; see TestIsolation.h.
INCLUDEPATH += $$PWD
HEADERS += $$PWD/TestIsolation.h
SOURCES += $$PWD/TestIsolation.cpp
