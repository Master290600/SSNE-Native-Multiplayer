"""Package a local cache created by the native Vulkan renderer. Never distribute device-specific cache data."""
import argparse
from hashlib import sha256
from pathlib import Path
import struct

def package(cache: Path, folder: Path):
    size = cache.stat().st_size
    if not 32 < size <= 32 * 1024 * 1024:
        raise ValueError("Unexpected pipeline cache length")
    data = cache.read_bytes()
    header_size, version, vendor, device, uuid = struct.unpack_from("<IIII16s", data)
    if header_size != 32 or version != 1 or len(data) != size:
        raise ValueError("Expected a complete Vulkan version 1 pipeline cache")
    path = folder / "gx-pipelines.seed"
    temp = path.with_suffix(".seed.tmp")
    temp.write_bytes(data + sha256(data).hexdigest().encode("ascii"))
    temp.replace(path)
    print(f"{path}  vendor={vendor:04x} device={device:04x} UUID={uuid.hex()} size={size}")

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cache", type=Path)
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    package(args.cache, args.folder)
