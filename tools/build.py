"""Build and check a signed AIOCgate installation and OTA application. Never flash."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
os.chdir(root)
build = root / "build-ota"
dist = root / "dist"
key = root / "keys" / "ota-signing.pem"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--new-key", action="store_true", help="create a signing key once for a new installation")
args = parser.parse_args()
if not os.environ.get("IDF_PATH"):
    parser.error("Open an ESP-IDF 5.5.2 terminal first.")
if not __debug__:
    parser.error("Run Python without -O so release checks can run.")


def run(*args):
    subprocess.run([sys.executable, *args], check=True)


if args.new_key:
    if key.exists():
        parser.error("A key already exists. Omit --new-key to keep it.")
    key.parent.mkdir(mode=0o700, exist_ok=True)
    mask = os.umask(0o077)
    try:
        run("-m", "espsecure", "generate_signing_key", "--version", "2", key)
    finally:
        os.umask(mask)
    print("Back up keys/ota-signing.pem privately. Future updates require the same key.", flush=True)
if not key.is_file():
    parser.error("Restore keys/ota-signing.pem or use --new-key for a new installation.")

run(Path(os.environ["IDF_PATH"]) / "tools/idf.py", "-B", build,
    "-DIDF_TARGET=esp32s3", f"-DSDKCONFIG={build}/sdkconfig",
    f"-DSDKCONFIG_DEFAULTS={root}/sdkconfig.defaults;{root}/sdkconfig.ota", "build")

install = dist / "install"
install.mkdir(parents=True, exist_ok=True)
parts = [(0, "bootloader/bootloader.bin", "install/bootloader.bin"),
         (0x8000, "partition_table/partition-table.bin", "install/partition-table.bin"),
         (0x10000, "aioc_igate.bin", "aioc-igate-ota.bin"),
         (0x410000, "ota_data_initial.bin", "install/ota_data_initial.bin")]
merged = bytearray(b"\xff" * 0x412000)
files = []
for offset, source, name in parts:
    part = build / source
    data = part.read_bytes()
    merged[offset:offset+len(data)] = data
    shutil.copyfile(part, dist / name)
    files.append(name)
run("-m", "espsecure", "extract_public_key", "--version", "2", "--keyfile", key, install / "public.pem")
image = "aioc-igate-s3-16mb.bin"
(dist / image).write_bytes(merged)
files.extend([image, "install/public.pem"])
(dist / "SHA256SUMS").write_text("".join(
    hashlib.sha256((dist / name).read_bytes()).hexdigest() + "  " + name + "\n" for name in files))
run("tests/release.py")
print(f"Verified first-install image in dist/{image} and Wi-Fi update in dist/aioc-igate-ota.bin")
