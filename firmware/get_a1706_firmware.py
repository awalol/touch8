#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["lzfse==0.4.2.post1"]
# ///
"""Download Apple's EmbeddedOS 3.0 package and extract A1706 J79 firmware.

Run `uv run --script get_a1706_firmware.py` with 7-Zip (7z or 7zz) installed.
The output is a1706.bin next to this script unless --output is supplied.
"""

import argparse
import hashlib
import lzma
import os
from pathlib import Path
import plistlib
import shutil
import struct
import subprocess
import tempfile
from urllib.request import urlopen


APPLE_URL = (
    "https://swcdn.apple.com/content/downloads/22/59/001-72525-A_7H83CSQW4K/"
    "p9dd3a0vdtdssud9qlxd4i73pn389rxugu/EmbeddedOSFirmware.pkg"
)
PACKAGE_SIZE = 59_314_427
PACKAGE_SHA256 = "0c97ab746ec635b34b1bdea4e4722cd0173443e2ba6ede54cc6af3b5e220d230"
FIRMWARE_SIZE = 53_864
FIRMWARE_SHA256 = "12e575f3d8f83056aa14c7be7d2ce8f0c9bc8fa93c3fb3cdd4221e60443ca971"
BUNDLE_RESOURCES = "./usr/standalone/firmware/iBridge1_1Customer.bundle/Contents/Resources"
MTPROPS = "ramdisk/usr/share/firmware/multitouch/J79.mtprops"
DEFAULT_OUTPUT = Path(__file__).resolve().with_name("a1706.bin")


def find_7zip():
    executable = shutil.which("7zz") or shutil.which("7z")
    if executable:
        return executable
    if os.name == "nt":
        for name in ("ProgramFiles", "ProgramFiles(x86)"):
            program_files = os.environ.get(name)
            if program_files:
                executable = Path(program_files) / "7-Zip" / "7z.exe"
                if executable.is_file():
                    return executable
    raise RuntimeError("Install the full 7-Zip command line tool (7z or 7zz) and add it to PATH.")


def file_sha256(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def download_package(destination):
    print("Downloading EmbeddedOSFirmware.pkg from Apple (59 MB)...", flush=True)
    with urlopen(APPLE_URL, timeout=60) as response, destination.open("wb") as output:
        total = 0
        while chunk := response.read(1024 * 1024):
            total += len(chunk)
            if total > PACKAGE_SIZE:
                raise ValueError("Apple package exceeds the expected size")
            output.write(chunk)


def extract_member(seven_zip, archive, archive_type, member):
    result = subprocess.run(
        [seven_zip, "x", "-so", f"-t{archive_type}", archive, member],
        capture_output=True,
    )
    if result.returncode or not result.stdout:
        details = result.stderr.decode(errors="replace").strip()
        raise RuntimeError(f"7-Zip could not read {member} from {archive.name}: {details or 'no data'}")
    return result.stdout


def unpack_payload(payload, destination):
    # PBZX contains a block-size header followed by (decoded size, stored size) pairs.
    if len(payload) < 12 or not payload.startswith(b"pbzx"):
        raise ValueError("Expected a PBZX package payload")
    block_size, = struct.unpack_from(">Q", payload, 4)
    offset = 12
    with destination.open("wb") as output:
        while offset < len(payload):
            decoded_size, stored_size = struct.unpack_from(">QQ", payload, offset)
            offset += 16
            end = offset + stored_size
            if not 0 < stored_size <= decoded_size <= block_size or end > len(payload):
                raise ValueError("Invalid PBZX block sizes")
            block = payload[offset:end]
            if stored_size != decoded_size:
                block = lzma.decompress(block, format=lzma.FORMAT_XZ)
            if len(block) != decoded_size:
                raise ValueError("PBZX block decoded to an unexpected size")
            output.write(block)
            offset = end


def der_item(data, offset=0):
    if offset + 2 > len(data):
        raise ValueError("Truncated IM4P header")
    tag, size = data[offset:offset + 2]
    offset += 2
    if size & 0x80:
        width = size & 0x7f
        if not 1 <= width <= 8 or offset + width > len(data):
            raise ValueError("Invalid IM4P length")
        size = int.from_bytes(data[offset:offset + width], "big")
        offset += width
    end = offset + size
    if end > len(data):
        raise ValueError("Truncated IM4P value")
    return tag, data[offset:end], end


def decode_ramdisk(image, decompress):
    tag, body, end = der_item(image)
    if tag != 0x30 or end != len(image):
        raise ValueError("Invalid OSRamdisk IM4P container")

    fields = []
    offset = 0
    while offset < len(body):
        tag, value, offset = der_item(body, offset)
        fields.append((tag, value))
    if (len(fields) != 5 or fields[:2] != [(0x16, b"IM4P"), (0x16, b"osrd")]
            or fields[3][0] != 0x04 or fields[4][0] != 0x30):
        raise ValueError("Expected a compressed OSRamdisk IM4P")

    metadata = fields[4][1]
    codec_tag, codec, offset = der_item(metadata)
    size_tag, size, end = der_item(metadata, offset)
    image_size = int.from_bytes(size, "big")
    if (codec_tag != 2 or size_tag != 2 or end != len(metadata)
            or int.from_bytes(codec, "big") != 1 or not 0 < image_size <= 128 * 1024 * 1024):
        raise ValueError("Invalid OSRamdisk LZFSE metadata")

    hfs = decompress(fields[3][1])
    if len(hfs) != image_size or hfs[1024:1026] not in (b"H+", b"HX"):
        raise ValueError("OSRamdisk did not decode to the expected HFS+ image")
    return hfs


def extract_firmware(package, workdir, seven_zip, decompress):
    if package.stat().st_size != PACKAGE_SIZE or file_sha256(package) != PACKAGE_SHA256:
        raise ValueError("Package does not match Apple's EmbeddedOS 3.0 / 14Y901 package SHA-256")

    print("Verified Apple package. Extracting the T1 system image...", flush=True)
    payload = workdir / "payload.cpio"
    unpack_payload(extract_member(seven_zip, package, "xar", "Payload"), payload)
    manifest = plistlib.loads(
        extract_member(seven_zip, payload, "cpio", f"{BUNDLE_RESOURCES}/BuildManifest.plist")
    )
    identity, = (item for item in manifest["BuildIdentities"]
                 if item["Info"].get("DeviceClass") == "x619ap")
    ramdisk_path = identity["Manifest"]["OSRamdisk"]["Info"]["Path"]
    packed_image = extract_member(seven_zip, payload, "cpio", f"{BUNDLE_RESOURCES}/{ramdisk_path}")
    hfs_image = workdir / "osramdisk.hfs"
    hfs_image.write_bytes(decode_ramdisk(packed_image, decompress))

    props = plistlib.loads(extract_member(seven_zip, hfs_image, "hfs", MTPROPS))
    # Constructed Firmware already contains the packet in SPI transmission byte order.
    firmware = props["C1FB0,1"]["Constructed Firmware"]
    if (not isinstance(firmware, bytes) or len(firmware) != FIRMWARE_SIZE
            or hashlib.sha256(firmware).hexdigest() != FIRMWARE_SHA256):
        raise ValueError("J79 firmware does not match the Touch8 SHA-256")
    return firmware


def save_firmware(path, firmware):
    if path.exists():
        if path.is_file() and file_sha256(path) == FIRMWARE_SHA256:
            return
        raise FileExistsError(f"{path} already exists with different contents. Choose another --output.")
    path.parent.mkdir(parents=True, exist_ok=True)
    output = tempfile.NamedTemporaryFile(dir=path.parent, prefix=f".{path.name}-", delete=False)
    temporary = Path(output.name)
    try:
        with output:
            output.write(firmware)
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0], epilog=__doc__.splitlines()[2])
    parser.add_argument("--package", type=Path, help="use a local EmbeddedOSFirmware.pkg instead of downloading")
    parser.add_argument("-o", "--output", type=Path, default=DEFAULT_OUTPUT,
                        help="firmware file path (default: a1706.bin next to the script)")
    args = parser.parse_args()

    try:
        import lzfse
    except ImportError:
        parser.exit(1, "Error: run with uv or install lzfse==0.4.2.post1 in your Python environment.\n")

    try:
        seven_zip = find_7zip()
        with tempfile.TemporaryDirectory(prefix="touch8-j79-") as directory:
            workdir = Path(directory)
            package = args.package
            if package is None:
                package = workdir / "EmbeddedOSFirmware.pkg"
                download_package(package)
            firmware = extract_firmware(package.resolve(), workdir, seven_zip, lzfse.decompress)
        output = args.output.absolute()
        save_firmware(output, firmware)
    except (OSError, RuntimeError, ValueError, KeyError, struct.error, lzma.LZMAError, lzfse.error) as error:
        parser.exit(1, f"Error: {error}\n")

    print(f"{output}\n{FIRMWARE_SIZE:,} bytes\nSHA-256 {FIRMWARE_SHA256}")


if __name__ == "__main__":
    main()
