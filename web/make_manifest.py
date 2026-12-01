"""Write manifest.json for ESP Web Tools into the given site folder.

The firmware version is read from src/config.h (FW_VERSION). The image is flashed in
parts, so the settings partition (WiFi, printers at 0x9000) survives an update when
"erase" is not chosen in the installer.

usage: python web/make_manifest.py <site folder>
"""
import json
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parent.parent
site = pathlib.Path(sys.argv[1])
version = re.search(r'#define\s+FW_VERSION\s+"([^"]+)"', (root / "src" / "config.h").read_text()).group(1)

manifest = {
    "name": "Open Deck",
    "version": version,
    "new_install_prompt_erase": True,
    "builds": [{
        "chipFamily": "ESP32-S3",
        "parts": [
            {"path": "bootloader.bin", "offset": 0x0},
            {"path": "partitions.bin", "offset": 0x8000},
            {"path": "boot_app0.bin", "offset": 0xE000},
            {"path": "firmware.bin", "offset": 0x10000},
        ],
    }],
}
(site / "manifest.json").write_text(json.dumps(manifest, indent=2))
print(f"manifest.json for version {version}")
