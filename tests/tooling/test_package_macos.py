#!/usr/bin/env python3
"""Unit tests for the macOS release packager and its OpenCV build.

These tests need no macOS tools: they cover the parsing, policy and ordering
decisions. The packager itself runs in the release workflow.
"""

from __future__ import annotations

import importlib.util
from pathlib import Path
import unittest


TOOLS_DIR = Path(__file__).resolve().parents[2] / "tools"


def load(name: str):
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), TOOLS_DIR / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


package_macos = load("package-macos")
build_opencv_macos = load("build-opencv-macos")


OTOOL_OUTPUT = """/stage/DeltaRobotSoftware.app/Contents/MacOS/DeltaRobotSoftware:
\t@rpath/QtCore.framework/Versions/A/QtCore (compatibility version 6.0.0, current version 6.10.1)
\t/System/Library/Frameworks/AVFoundation.framework/Versions/A/AVFoundation (compatibility version 1.0.0, current version 2.0.0)
\t/usr/lib/libc++.1.dylib (compatibility version 1.0.0, current version 1800.101.0)
\t/opt/homebrew/opt/opencv/lib/libopencv_core.411.dylib (compatibility version 411.0.0, current version 4.11.0)
"""


class PackageMacosTests(unittest.TestCase):
    def test_dmg_name_names_the_platform_for_download_sites(self) -> None:
        self.assertEqual(
            package_macos.dmg_name("2.4.1", "arm64"),
            "DeltaRobotSoftware-2.4.1-macos-arm64.dmg",
        )

    def test_otool_dependencies_skip_the_file_header(self) -> None:
        self.assertEqual(
            package_macos.parse_otool_dependencies(OTOOL_OUTPUT),
            [
                "@rpath/QtCore.framework/Versions/A/QtCore",
                "/System/Library/Frameworks/AVFoundation.framework/Versions/A/AVFoundation",
                "/usr/lib/libc++.1.dylib",
                "/opt/homebrew/opt/opencv/lib/libopencv_core.411.dylib",
            ],
        )

    def test_dependencies_outside_macos_and_the_bundle_are_foreign(self) -> None:
        classify = package_macos.classify_dependency
        self.assertEqual(classify("/usr/lib/libc++.1.dylib"), "system")
        self.assertEqual(classify("/System/Library/Frameworks/AppKit.framework/AppKit"), "system")
        self.assertEqual(classify("@rpath/QtGui.framework/Versions/A/QtGui"), "bundle")
        self.assertEqual(classify("@loader_path/libplugin.dylib"), "bundle")
        self.assertEqual(classify("/opt/homebrew/lib/libavcodec.61.dylib"), "foreign")
        self.assertEqual(classify("/Users/someone/Qt/6.10.1/macos/lib/QtCore"), "foreign")
        self.assertEqual(classify("/usr/local/lib/libopencv_core.dylib"), "foreign")

    def test_minimum_system_is_the_highest_minos(self) -> None:
        text = """Load command 9
      cmd LC_BUILD_VERSION
  platform 1
    minos 13.0
      sdk 15.2
Load command 10
      cmd LC_BUILD_VERSION
  platform 1
    minos 14.2
      sdk 15.2
"""
        self.assertEqual(package_macos.parse_minimum_system(text), (14, 2))
        self.assertIsNone(package_macos.parse_minimum_system("no build version"))
        self.assertEqual(package_macos.format_version((13, 0)), "13.0")
        self.assertEqual(package_macos.format_version((13, 0, 0)), "13.0")
        self.assertEqual(package_macos.format_version((14, 2, 1)), "14.2.1")

    def test_nested_code_is_signed_before_its_container(self) -> None:
        paths = [
            Path("App.app/Contents/PlugIns/platforms/libqcocoa.dylib"),
            Path("App.app/Contents/MacOS/delta-x-cli"),
            Path("App.app/Contents/Resources/script-example/yolo-runtime/uv"),
        ]
        ordered = package_macos.signing_order(paths)
        depths = [len(path.parts) for path in ordered]
        self.assertEqual(depths, sorted(depths, reverse=True))

    def test_ad_hoc_signing_skips_the_timestamp_server(self) -> None:
        ad_hoc = package_macos.codesign_command("-", Path("App.app"))
        self.assertIn("--timestamp=none", ad_hoc)
        self.assertIn("runtime", ad_hoc)
        developer = package_macos.codesign_command(
            "Developer ID Application: Example (TEAM123456)",
            Path("App.app"),
            Path("app.entitlements"),
        )
        self.assertIn("--timestamp", developer)
        self.assertEqual(developer[developer.index("--entitlements") + 1], "app.entitlements")

    def test_notarization_needs_every_credential(self) -> None:
        with self.assertRaises(SystemExit) as raised:
            package_macos.notary_credentials({"DELTAX_NOTARY_APPLE_ID": "a@example.com"}, None)
        self.assertIn("DELTAX_NOTARY_PASSWORD", str(raised.exception))
        self.assertIn("DELTAX_NOTARY_TEAM_ID", str(raised.exception))
        self.assertEqual(
            package_macos.notary_credentials({}, "deltax-notary"),
            ["--keychain-profile", "deltax-notary"],
        )

    def test_entitlements_grant_only_camera_and_plugin_loading(self) -> None:
        import plistlib

        path = TOOLS_DIR.parent / "resources/macos/DeltaRobotSoftware.entitlements"
        with path.open("rb") as stream:
            entitlements = plistlib.load(stream)
        self.assertEqual(
            set(entitlements),
            {
                "com.apple.security.device.camera",
                "com.apple.security.cs.disable-library-validation",
            },
        )


class BuildOpenCvMacosTests(unittest.TestCase):
    def test_pin_comes_from_the_dependency_file(self) -> None:
        pin = build_opencv_macos.load_pin(TOOLS_DIR.parent)
        self.assertRegex(pin["sha256"], r"^[0-9a-f]{64}$")
        self.assertTrue(pin["url"].startswith("https://github.com/opencv/opencv/"))
        self.assertIn(pin["version"], pin["url"])

    def test_package_build_carries_no_gpl_or_system_media_stack(self) -> None:
        options = build_opencv_macos.FIXED_OPTIONS
        for name in ("WITH_FFMPEG", "WITH_GSTREAMER", "WITH_QT", "WITH_VTK", "BUILD_SHARED_LIBS"):
            self.assertEqual(options[name], "OFF", name)
        self.assertEqual(options["WITH_AVFOUNDATION"], "ON")

    def test_build_identity_changes_with_the_pin(self) -> None:
        pin = build_opencv_macos.load_pin(TOOLS_DIR.parent)
        changed = dict(pin, deploymentTarget="99.0")
        self.assertNotEqual(
            build_opencv_macos.build_identity(pin),
            build_opencv_macos.build_identity(changed),
        )

    def test_cmake_arguments_apply_the_pinned_target(self) -> None:
        pin = build_opencv_macos.load_pin(TOOLS_DIR.parent)
        arguments = build_opencv_macos.cmake_arguments(Path("src"), Path("build"), Path("prefix"), pin)
        self.assertIn(f"-DCMAKE_OSX_DEPLOYMENT_TARGET={pin['deploymentTarget']}", arguments)
        self.assertIn(f"-DCMAKE_OSX_ARCHITECTURES={pin['architecture']}", arguments)
        self.assertIn("-DCMAKE_INSTALL_PREFIX=prefix", arguments)


if __name__ == "__main__":
    unittest.main()
