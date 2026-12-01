isEmpty(DELTA_X_WARNINGS_APPLIED) {
    DELTA_X_WARNINGS_APPLIED = true
# Keep CMake and qmake aligned on diagnostics that indicate broken behavior.
win32:msvc*: QMAKE_CXXFLAGS += /we4715 /we4716
contains(QMAKE_COMPILER, clang) {
    QMAKE_CXXFLAGS += -Werror=return-type -Werror=self-assign -Werror=self-assign-field -Werror=null-arithmetic
} else:contains(QMAKE_COMPILER, gcc) {
    QMAKE_CXXFLAGS += -Werror=return-type -Werror=conversion-null
}
}
