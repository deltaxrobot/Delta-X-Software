"""The architecture gate must reject regressions, not just pass this tree."""
import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("architecture", ROOT / "tools/check-architecture.py")
architecture = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(architecture)


class ArchitectureTests(unittest.TestCase):
    def test_current_repository(self):
        self.assertEqual(architecture.check(ROOT), [])

    def test_rejects_in_process_capture_regression(self):
        with tempfile.TemporaryDirectory() as temporary:
            import shutil
            root = Path(temporary)
            shutil.copytree(ROOT / "cmake", root / "cmake")
            shutil.copytree(ROOT / "include", root / "include")
            shutil.copytree(ROOT / "src", root / "src")
            path = root / "src/VisionCameraSession.cpp"
            path.write_text(path.read_text() + "\ncv::VideoCapture forbidden;\n")
            self.assertTrue(any("native acquisition" in e for e in architecture.check(root)))

    def test_rejects_dependency_and_lifecycle_regressions(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for directory in ("cmake", "src", "include"):
                (root / directory).mkdir()
            (root / "cmake/DeltaXCore.cmake").write_text(
                "set(DELTA_X_CONTROL_FILES src/A.cpp include/A.h)\n"
                "set(DELTA_X_PERSISTENCE_FILES src/B.cpp include/B.h)\n"
                "set(DELTA_X_LANGUAGE_FILES src/C.cpp include/C.h)\n")
            for name in ("A", "B", "C"):
                (root / f"src/{name}.cpp").write_text(f'#include "{name}.h"\n')
                (root / f"include/{name}.h").write_text("#include <QString>\n")
            self.assertEqual(architecture.check(root), [])
            (root / "include/A.h").write_text('#include "B.h"\n#include <QWidget>\n')
            errors = architecture.check(root)
            self.assertTrue(any("outside its boundary" in e for e in errors))
            self.assertTrue(any("QWidget" in e for e in errors))
            (root / "src/RobotWindow.cpp").write_text('worker->thread()->quit();')
            (root / "src/DeviceCommandBroker.cpp").write_text('QDateTime::currentMSecsSinceEpoch();')
            errors = architecture.check(root)
            self.assertTrue(any("thread handles" in e for e in errors))
            self.assertTrue(any("monotonic" in e for e in errors))
            (root / "src/RobotWindowVision.cpp").write_text('ConnectionManager->clients;')
            (root / "src/CameraCalibration.cpp").write_text('#include "VariableManager.h"')
            (root / "src/GScriptRuntimeDispatch.cpp").write_text('#include "SoftwareManager.h"')
            errors = architecture.check(root)
            self.assertTrue(any("queued network" in e for e in errors))
            self.assertEqual(sum("domain implementation" in e for e in errors), 2)

    def test_rejects_camera_and_protocol_regressions(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "cmake").mkdir(); (root / "src/device").mkdir(parents=True)
            (root / "cmake/DeltaXCore.cmake").write_text(
                "set(DELTA_X_CONTROL_FILES src/A.cpp)\n"
                "set(DELTA_X_PERSISTENCE_FILES src/B.cpp)\n"
                "set(DELTA_X_LANGUAGE_FILES src/C.cpp)\n")
            for name in ("A", "B", "C"): (root / f"src/{name}.cpp").write_text("")
            (root / "src/RobotWindowVision.cpp").write_text("CameraInstance->CaptureImage; Qt::BlockingQueuedConnection;")
            (root / "src/PhoneCameraDialog.cpp").write_text("Qt::BlockingQueuedConnection;")
            (root / "src/TrackingManager.cpp").write_text("VirtualEncoder::VirtualEncoder() { QDateTime::currentMSecsSinceEpoch(); }")
            (root / "src/SocketConnectionManager.cpp").write_text("attachHttpClient(); socket->waitForBytesWritten();")
            (root / "src/device/robot.cpp").write_text("void Robot::Move(float x) { if(x != NULL) E = E; }")
            errors = architecture.check(root)
            for expected in ("block the GUI", "phone camera pairing", "camera payloads", "monotonic", "asynchronously", "HTTP must", "from zero"):
                self.assertTrue(any(expected in error for error in errors), expected)

    def test_missing_membership_and_files_fail(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self.assertTrue(architecture.check(root))
            (root / "cmake").mkdir()
            (root / "cmake/DeltaXCore.cmake").write_text(
                "set(DELTA_X_CONTROL_FILES src/missing.cpp)\n")
            errors = architecture.check(root)
            self.assertTrue(any("missing module file" in e for e in errors))
            self.assertTrue(any("PERSISTENCE" in e for e in errors))


if __name__ == "__main__":
    unittest.main()
