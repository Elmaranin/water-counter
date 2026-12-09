"""Build a wired installer and a signed Zigbee release in the nRF Connect SDK terminal."""

import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from filelock import FileLock
from intelhex import IntelHex


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version", help="MCUboot version, for example 1.0.1")
    parser.add_argument("key", type=Path, help="ECDSA P-256 signing key")
    args = parser.parse_args()
    version = args.version
    match = re.fullmatch(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:\+(0|[1-9]\d*))?", version)
    if not match or any(int(part) > 255 for part in match.groups(default="0")):
        parser.error("Use major.minor.patch or major.minor.patch+build with values from 0 to 255.")
    key = args.key.resolve(strict=True)
    ota = Path(__file__).resolve().parent
    release = ota.parent / "dist/ota"
    release.mkdir(parents=True, exist_ok=True)
    expected_version = int.from_bytes(bytes(map(int, match.groups(default="0"))), "big")
    with FileLock(release / ".build.lock"):
        build_release(ota, release, version, expected_version, key)


def build_release(ota, release, version, expected_version, key):
    project = ota.parent
    build = project / "build-ota"
    image = project.name
    subprocess.run([
        "west", "build", "--sysbuild", "-b", "xiao_ble/nrf52840/sense",
        "-d", str(build), str(project), "--",
        f"-DZEPHYR_EXTRA_MODULES={project}/deps/ncs-zigbee",
        f"-DSB_CONF_FILE={ota}/sysbuild.conf",
        f"-D{image}_EXTRA_CONF_FILE={ota}/app.conf",
        f"-D{image}_EXTRA_DTC_OVERLAY_FILE={ota}/app.overlay",
        f"-Dmcuboot_EXTRA_CONF_FILE={ota}/mcuboot.conf",
        f"-Dmcuboot_EXTRA_DTC_OVERLAY_FILE={ota}/flash.overlay",
        f'-D{image}_CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION="{version}"',
        f'-DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE="{key}"',
    ], check=True, cwd=project)

    zephyr = Path(subprocess.check_output(["west", "list", "zephyr", "-f", "{abspath}"],
                                          text=True).strip())
    boot = IntelHex(str(build / "mcuboot/zephyr/zephyr.hex"))
    app = IntelHex(str(build / image / "zephyr/zephyr.signed.hex"))
    if boot.minaddr() != 0x27000 or boot.maxaddr() >= 0x37000:
        raise ValueError("MCUboot extends outside its reserved internal partition.")
    if app.minaddr() != 0x37000 or app.maxaddr() >= 0xDA000:
        raise ValueError("The signed image extends outside the primary slot.")
    app.start_addr = None
    boot.merge(app)
    package, = build.glob(f"????-????-{expected_version:08X}-XIAO-WaterDual.zigbee")
    data = package.read_bytes()
    magic, _, _, _, manufacturer, image_type, file_version = struct.unpack_from("<I5HI", data)
    if magic != 0x0BEEF11E or file_version != expected_version:
        raise ValueError("The Zigbee OTA header does not match the requested release.")
    signed = build / image / "zephyr/zephyr.signed.bin"
    if not data.endswith(signed.read_bytes()):
        raise ValueError("The OTA package does not contain the signed application.")
    imgtool = zephyr.parent / "bootloader/mcuboot/scripts/imgtool.py"
    subprocess.run([sys.executable, str(imgtool), "verify", "-k", str(key), str(signed)], check=True)
    entry = {"manufacturerCode": manufacturer, "imageType": image_type, "modelId": "XIAO-WaterDual",
             "fileVersion": file_version, "fileSize": len(data), "url": package.name,
             "sha512": hashlib.sha512(data).hexdigest()}
    with TemporaryDirectory(dir=release) as folder:
        staging = Path(folder)
        binary = staging / "water-counter-install.bin"
        installer = binary.with_suffix(".uf2")
        boot.tobinfile(str(binary))
        subprocess.run([sys.executable, str(zephyr / "scripts/build/uf2conv.py"),
                        str(binary), "--base", "0x27000", "--family", "0xada52840",
                        "--convert", "--output", str(installer)], check=True)
        index = staging / "index.json"
        index.write_text(json.dumps([entry], indent=2) + "\n")
        package.replace(release / package.name)
        installer.replace(release / installer.name)
        index.replace(release / index.name)
    for previous in release.glob("????-????-????????-XIAO-WaterDual.zigbee"):
        if previous.name != package.name:
            previous.unlink()
    print(f"OTA release {version} is ready in {release}")


if __name__ == "__main__":
    main()
