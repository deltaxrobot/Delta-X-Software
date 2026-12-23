# Windows 7 SP1 x64 portable preview

Extract the entire ZIP into a new writable folder. Run DeltaRobotSoftware.exe.
Use a fully updated Windows 7 SP1 x64 system with the Universal C Runtime and
Media Foundation installed. Test with devices disconnected before deployment.
Do not overwrite a production installation. Back up existing projects first.

This experimental package uses the Windows media backend. The current YOLO
Python installer, GPU drivers and industrial camera SDKs are outside this
compatibility target. Use a separate PC for external inference if needed.
The standard in-app updater targets newer Windows versions and is disabled.

The build uses the Qt 6.8.3 MSVC SDK with dynamically linked Qt libraries
and plugins from the [CrystalIDEA Qt 6.8.5 backport](https://github.com/crystalidea/qt6windows7/releases/tag/v6.8.5).
The [backport source and build instructions](https://github.com/crystalidea/qt6windows7/tree/b2f860af8497f5e9f5afc0d67cea598ebde27d78)
describe the modifications. See also [Qt sources](https://code.qt.io/cgit/qt/)
and the license texts in the licenses folder. The Windows Server build and
startup check do not certify operation on a physical Windows 7 machine.
