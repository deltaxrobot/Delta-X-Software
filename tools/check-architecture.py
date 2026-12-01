#!/usr/bin/env python3
"""Enforce the extracted core boundaries and known lifecycle invariants."""
from pathlib import Path
import re
import sys


MODULES = ("CONTROL", "PERSISTENCE", "LANGUAGE")
FORBIDDEN = re.compile(
    r"^(?:Qt(?:Widgets|Gui|Network|SerialPort|Multimedia)(?:/|$)|opencv|"
    r"Q(?:Widget|Application|MainWindow|Dialog|MessageBox|Image|Pixmap|"
    r"TcpSocket|SerialPort|NetworkAccessManager)$)"
)


def check(root: Path) -> list[str]:
    errors = []
    manifest = root / "cmake/DeltaXCore.cmake"
    if not manifest.is_file():
        return ["missing cmake/DeltaXCore.cmake"]
    text = re.sub(r"#[^\n]*", "", manifest.read_text(encoding="utf-8"))
    memberships = {}
    for module in MODULES:
        match = re.search(r"set\(DELTA_X_" + module + r"_FILES\s+([^)]*)\)", text)
        if not match or not match.group(1).split():
            errors.append(f"missing explicit {module} module membership")
            continue
        files = match.group(1).split()
        for name in files:
            if name in memberships:
                errors.append(f"{name}: duplicate module membership")
            memberships[name] = module
    for name, module in memberships.items():
        path = root / name
        if not path.is_file():
            errors.append(f"{name}: missing module file")
            continue
        source = path.read_text(encoding="utf-8-sig")
        # Include directives only; comments and code examples are not imports.
        for delimiter, include in re.findall(r'^\s*#\s*include\s*([<"])([^>"\n]+)[>"]', source, re.M):
            if FORBIDDEN.match(include):
                errors.append(f"{name}: {module} must not depend on {include}")
            candidates = (path.parent / include, root / "include" / include, root / include)
            local = next((p for p in candidates if p.is_file()), None)
            if local:
                relative = local.resolve().relative_to(root.resolve()).as_posix()
                if memberships.get(relative) != module:
                    errors.append(f"{name}: {module} imports outside its boundary: {relative}")
            elif delimiter == '"':
                errors.append(f"{name}: unresolved local include {include}")
    # Workers die in finished/deleteLater. Their thread handles must survive
    # independently; a second worker->thread() access can be a use-after-free.
    ui_files = sorted(root.glob("src/RobotWindow*.cpp"))
    for name in [p.relative_to(root).as_posix() for p in ui_files] + ["src/device/DeviceManager.cpp"]:
        path = root / name
        if path.exists() and re.search(r"->thread\(\)->(?:quit|wait)\(", path.read_text(encoding="utf-8-sig")):
            errors.append(f"{name}: retain thread handles before stopping workers")
    for path in ui_files:
        source = path.read_text(encoding="utf-8-sig")
        if re.search(r"ConnectionManager\s*->\s*(?:Server|WebServer|clients|hostAddress)\b", source):
            errors.append(f"{path.name}: UI must use queued network commands and endpoint snapshots")
    for pattern, forbidden in (
        ("src/CameraCalibration.cpp", ("VariableManager", "RobotWindow", "SoftwareManager")),
        ("src/GScriptRuntime*.cpp", ("SoftwareManager", "RobotWindow", "UnityTool")),
        ("src/GcodeScript.cpp", ("SoftwareManager", "RobotWindow", "UnityTool")),
        ("src/AutomationWorkflow.cpp", ("VariableManager", "RobotWindow", "AutomationWorkflowDialog", "DeviceCommandBroker")),
    ):
        for path in root.glob(pattern):
            for include in re.findall(r'^\s*#\s*include\s*[<"]([^>"\n]+)[>"]', path.read_text(), re.M):
                if Path(include).stem in forbidden:
                    errors.append(f"{path.name}: domain implementation must not import {include}")
    vision_ui = root / "src/RobotWindowVision.cpp"
    if vision_ui.exists():
        source = re.sub(r"//[^\n]*", "", vision_ui.read_text())
        if "BlockingQueuedConnection" in source:
            errors.append("camera operations must not block the GUI")
        if re.search(r"(?:CameraInstance|camera)\s*->\s*(?:CaptureImage|CaptureImages|Width|Height|OriginWidth|OriginHeight|Source|RunningCamera|IsCameraPause|WebcamInstance)\b", source):
            errors.append("UI must consume camera payloads and queued commands, never worker fields")
    phone_ui = root / "src/PhoneCameraDialog.cpp"
    if phone_ui.exists() and "BlockingQueuedConnection" in phone_ui.read_text():
        errors.append("phone camera pairing must not block the GUI")
    virtual_encoder = root / "src/TrackingManager.cpp"
    if virtual_encoder.exists():
        source = virtual_encoder.read_text().split("VirtualEncoder::VirtualEncoder", 1)
        if len(source) == 2 and "currentMSecsSinceEpoch" in source[1]:
            errors.append("virtual encoder integration must use a monotonic clock")
    socket = root / "src/SocketConnectionManager.cpp"
    if socket.exists():
        source = socket.read_text()
        if "waitForBytesWritten" in source:
            errors.append("network responses must drain asynchronously")
        if "attachHttpClient" in source and "HttpRequestParser" not in source:
            errors.append("HTTP must assemble complete bounded requests before dispatch")
    robot = root / "src/device/robot.cpp"
    if robot.exists():
        source = robot.read_text().split("void Robot::Move(", 1)
        if len(source) == 2:
            move = source[1].split("void Robot::MoveStep", 1)[0]
            if "NULL" in move or re.search(r"\b([A-Za-z_]\w*)\s*=\s*\1\s*;", move):
                errors.append("numeric motion fields must distinguish omitted values from zero")
    controller = root / "src/CellController.cpp"
    if controller.exists():
        source = controller.read_text()
        if "BlockingQueuedConnection" in source or "waitForFinished" in source:
            errors.append("cell policy must not synchronously wait on workers")
    # Only the isolated capture-helper entry point may use VideoCapture. This
    # includes camera enumeration: a probing driver can hang as well as a read.
    for name in ("src/VisionCameraSession.cpp", "src/device/camera.cpp", "src/CameraSelectionDialog.cpp"):
        path = root / name
        if path.exists() and "cv::VideoCapture" in path.read_text(encoding="utf-8-sig"):
            errors.append(f"{name}: native acquisition must use the isolated capture process")
    broker = root / "src/DeviceCommandBroker.cpp"
    if broker.exists() and re.search(r"QDateTime::current|QTime::current", broker.read_text()):
        errors.append("command deadlines must use a monotonic clock")
    return errors


if __name__ == "__main__":
    problems = check(Path(__file__).resolve().parents[1])
    for problem in problems:
        print(f"ERROR: {problem}", file=sys.stderr)
    if not problems:
        print("Architecture checks passed (control, persistence, language, adapters, lifecycle, deadlines).")
    raise SystemExit(bool(problems))
