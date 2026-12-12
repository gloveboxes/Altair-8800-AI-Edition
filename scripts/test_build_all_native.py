#!/usr/bin/env python3
"""Verify build-all installs into the separate 512 KiB disks."""

import os
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import sys
import unittest
from z80_container import CONTAINER
from test_cpm_install_native import CONTAINER_TOOLS, HOST_TOOLS, build_images, read_disk

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(HOST_TOOLS or CONTAINER_TOOLS, "cpmtools or Apple Container required")
class BuildAllNativeTests(unittest.TestCase):
    def test_task_updates_only_selected_native_images(self):
        with tempfile.TemporaryDirectory(prefix="build native ") as name:
            root = Path(name)
            apps = root / "Apps"
            for bucket in "abcd":
                (apps / f"disk-{bucket}-apps").mkdir(parents=True)
            (apps / "disk-all-apps").mkdir(parents=True)
            (apps / "disk-all-apps/HELLO.BAS").write_bytes(b"10 PRINT 1\n")
            for script in ("build-cpm-app-disks.py", "install-cpm-apps.py"):
                shutil.copyfile(ROOT / "Apps" / script, apps / script)
            environment = {**os.environ, "Z80_CPM_CONTAINER": str(CONTAINER)}
            # BASIC-only discovery does not call either tool.
            for name in ("DCC_DIR", "DCC_L80CC", "NTVCM_DIR"):
                environment.pop(name, None)

            disks = root / "disks/512kb"
            disks.mkdir(parents=True)
            for path in (ROOT / "disks/512kb").glob("*.img"):
                shutil.copyfile(path, disks / path.name)
            old_disk = root / "disks/cpm63k.dsk"
            old_disk.write_bytes(b"untouched")
            task = next(task for task in json.loads(
                (ROOT / ".vscode/tasks.json").read_text())["tasks"]
                if task["label"] == "Altair: Build application disks")
            self.assertEqual(task["args"], [
                "${workspaceFolder}/Apps/build-cpm-app-disks.py",
                "-d", "${workspaceFolder}/disks/512kb"])
            arguments = [argument.replace("${workspaceFolder}", str(root))
                         for argument in task["args"]]
            arguments += ["--dccmake", sys.executable, "--ntvcm", sys.executable]

            def build():
                subprocess.run([sys.executable, *arguments], cwd=root, env=environment,
                               check=True, capture_output=True, text=True)

            (root / "diskdefs").write_text(build_images.cpm_diskdefs(), encoding="ascii")
            original_system = {image: image.read_bytes()[:build_images.SYSTEM_BYTES]
                               for image in disks.glob("*.img")}
            self.assertEqual(len(original_system), 4)
            for value in (1, 2):
                (apps / "disk-all-apps/HELLO.BAS").write_text(f"10 PRINT {value}\n")
                build()
                for image, tracks in original_system.items():
                    expected = f"10 PRINT {value}\r\n\x1a".encode()
                    self.assertTrue(read_disk(root, image, "HELLO.BAS").startswith(expected))
                    self.assertEqual(image.read_bytes()[:build_images.SYSTEM_BYTES], tracks)
                self.assertEqual(old_disk.read_bytes(), b"untouched")


if __name__ == "__main__":
    unittest.main()
