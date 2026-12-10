#pragma once

// Every test suite links tests/common/TestIsolation.cpp through
// tests/common/test_isolation.pri. It keeps the suite out of the operator's
// settings and data folders:
//
// - QStandardPaths test mode is on before main() runs, so VariableManager,
//   SettingsManager and every other QStandardPaths user resolve inside Qt's
//   test locations, never the application's real data folder.
// - When the QCoreApplication starts, the organization becomes
//   DeltaXTests::kOrganization and the application name becomes the suite's
//   executable name. On macOS a suite that links the application otherwise
//   inherits the bundle name "DeltaRobotSoftware" from the embedded
//   Info.plist.
// - QSettings() writes INI files in the test configuration location instead
//   of the registry or the macOS preferences domain.
//
// A test may still change the names or paths for its own purpose; it must not
// turn test mode off.

namespace DeltaXTests {

inline constexpr char kOrganization[] = "DeltaXTests";

}  // namespace DeltaXTests
