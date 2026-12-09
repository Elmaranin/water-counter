import argparse
import errno
from pathlib import Path
import shutil
import time

import serial
from serial.tools import list_ports


PROJECT = Path(__file__).resolve().parent
DRIVE = Path("/Volumes/XIAO-SENSE")


def select_image(usb_only):
    if usb_only:
        for app in (PROJECT.name, "epaper_test"):
            image = PROJECT / "build-zigbee" / app / "zephyr/zephyr.uf2"
            if image.is_file():
                return image
        raise SystemExit("Build the USB-only firmware in build-zigbee first. See docs/development.md.")

    image = PROJECT / "dist/ota/water-counter-install.uf2"
    if not image.is_file():
        raise SystemExit("Build an OTA installer with ota/build.py first. See docs/ota.md.")
    return image


def flash(port_name=None, *, usb_only=False):
    image = select_image(usb_only)
    print(f"Selected {image.relative_to(PROJECT)}", flush=True)

    if not DRIVE.is_mount():
        ports = [p.device for p in list_ports.comports()
                 if (p.vid, p.pid) == (0x2fe3, 0x0004) and p.product == "CDC ACM serial backend"]
        if port_name:
            if port_name.replace("/dev/tty.", "/dev/cu.", 1) not in ports:
                raise SystemExit(f"No matching XIAO console at {port_name}. Detected ports: {ports}")
            ports = [port_name]
        if not ports:
            raise SystemExit("Connect the XIAO over USB and press reset once to enable its console.")
        if len(ports) > 1:
            raise SystemExit(f"Select the XIAO with --port. Matching ports: {ports}")
        try:
            with serial.Serial(ports[0], 115200, write_timeout=2) as port:
                time.sleep(0.5)
                port.write(b"dfu\r")
        except serial.SerialException as error:
            if error.errno == errno.EBUSY:
                raise SystemExit(
                    f"{ports[0]} is busy. Disconnect the serial monitor and run this command again. "
                    "You can also type dfu in the open console and rerun once XIAO-SENSE mounts."
                ) from None
            raise

        print("Waiting for the XIAO bootloader...")
        deadline = time.monotonic() + 20
        while not DRIVE.is_mount():
            if time.monotonic() >= deadline:
                raise SystemExit("Double-tap the onboard reset button and run this command again.")
            time.sleep(0.25)

    info = DRIVE / "INFO_UF2.TXT"
    if not info.is_file() or "xiao" not in info.read_text().lower():
        raise SystemExit(f"Could not identify the XIAO bootloader at {DRIVE}.")
    shutil.copyfile(image, DRIVE / image.name)
    print("Copied the firmware. The XIAO will reboot.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Flash the current OTA release to a XIAO over USB.")
    parser.add_argument("--usb-only", action="store_true", help="Install the legacy firmware without Zigbee OTA.")
    parser.add_argument("--port", help="XIAO serial port, for example /dev/tty.usbmodem1101")
    args = parser.parse_args()
    flash(args.port, usb_only=args.usb_only)
