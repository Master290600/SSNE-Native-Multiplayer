"""Compile the shipped GX shader setups into the portable Vulkan shader library."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory


def build(exporter: Path, compiler: Path, output: Path, workers: int):
    with TemporaryDirectory(prefix="vulkan-gx-shaders-") as directory:
        folder = Path(directory)
        subprocess.run([exporter, folder], check=True)
        sources = sorted(p for p in folder.iterdir() if p.suffix in (".vert", ".frag"))

        def compile_shader(source: Path):
            target = source.with_suffix(".spv")
            run = subprocess.run(
                [compiler, "-V", "--target-env", "vulkan1.3", "-o", target, source],
                capture_output=True, text=True,
            )
            if run.returncode:
                raise RuntimeError(f"{source.name}: {run.stdout}{run.stderr}")
            binary = target.read_bytes()
            if not (20 <= len(binary) <= 1 << 20 and len(binary) % 4 == 0
                    and binary.startswith(b"\x03\x02\x23\x07")):
                raise ValueError(f"{source.name}: Invalid SPIR-V")
            return source.stem.encode("ascii"), binary

        output.parent.mkdir(parents=True, exist_ok=True)
        pending = output.with_suffix(output.suffix + ".tmp")
        try:
            with ThreadPoolExecutor(max_workers=workers) as pool, pending.open("wb") as stream:
                stream.write(b"SGVKSPV1")
                stream.write(struct.pack("<I", len(sources)))
                for key, binary in pool.map(compile_shader, sources):
                    stream.write(key)
                    stream.write(struct.pack("<I", len(binary)))
                    stream.write(binary)
            pending.replace(output)
        finally:
            pending.unlink(missing_ok=True)
        print(f"Packaged {len(sources)} shader stages in {output}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exporter", type=Path, required=True)
    parser.add_argument("--compiler", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--workers", type=int, default=8, choices=range(1, 25))
    args = parser.parse_args()
    build(args.exporter.resolve(), args.compiler.resolve(), args.output.resolve(), args.workers)
