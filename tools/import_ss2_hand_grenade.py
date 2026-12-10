"""Import the grenade resources from a local Serious Sam 2 installation.

The output directory belongs to a SillyReEncounter player profile. The generated
files stay in that profile and can be removed to return to the native fallback.
"""

import argparse
import hashlib
import math
import os
from pathlib import Path
import struct
import tempfile
import wave
import zipfile
import zlib
from io import BytesIO


CONTENT = "Content/SeriousSam2/"
BASE_GRO = "All_PC_01.gro"
PICKUP_GRO = "All_PC_02.gro"
HUD_GRO = "Patch_02_100_800000.gro"
HUD = "Textures/Interface/Hud/grenade.tex"
LEGACY_HUD = "Textures/Interface/AmmoIcons/Hand_grenades.tex"
TEXTURE = "Models/Items/Ammo/Textures/grenade.tex"
MODEL = "Models/Projectiles/HandGrenade/HandGrenade.mdl"
PICKUP_MODEL = "Models/Items/Ammo/Hand_Grenades.mdl"
PICKUP_METAL = "Textures/Generic/metal/BR01_Metal_02.tex"
THROW = "Sounds/Weapons/HandGrenade/HandGrenade_Fire01.wav"
PICKUP = "Sounds/Items/Ammo/HandGrenadesAmmo02.wav"
MODEL_SHA256 = "8e7ec85d40baba88ca2578b219d082e4db0c3de0fa20362182daa7750de65e2d"
PICKUP_MODEL_SHA256 = "0518d9bf714813e1d2c5601439ae84895aded3e2adf1df296bdf9d91de080340"
MAX_ASSET_BYTES = 2 * 1024 * 1024


def read_asset(archive, name):
    item = archive.getinfo(CONTENT + name)
    if not 0 < item.file_size <= MAX_ASSET_BYTES:
        raise ValueError(f"Unexpected size for {name}")
    return archive.read(item)


def read_texture(data):
    if data[:12] != b"CTSEMETA\xcd\xab\x34\x12" or not data.endswith(b"METAEND "):
        raise ValueError("Invalid Serious Sam 2 texture")
    start = data.index(b"OBJS")
    block = data.index(b"STAR", start)
    if block < start + 24:
        raise ValueError("Invalid texture header")
    width, height, format_id, mipmaps, size = struct.unpack_from("<4I4xI", data, block - 16)
    if (width, height, format_id) not in ((256, 256, 32), (64, 64, 36), (128, 128, 33), (512, 512, 33)):
        raise ValueError("Unsupported grenade texture layout")
    if not 1 <= mipmaps <= 12 or not 1 <= size <= len(data) - block - 8:
        raise ValueError("Invalid texture block length")
    compressed = data[block + 8:block + 8 + size]
    inflate = zlib.decompressobj()
    pixels = inflate.decompress(compressed, 4 * width * height + 1)
    if not inflate.eof or inflate.unused_data or inflate.unconsumed_tail:
        raise ValueError("Invalid compressed texture")
    if format_id == 32:
        if len(pixels) != 4 * width * height:
            raise ValueError("Invalid uncompressed texture size")
        rgba = bytearray(pixels)
        rgba[0::4], rgba[2::4] = rgba[2::4], rgba[0::4]
        return width, height, bytes(rgba)
    return width, height, decode_bc(pixels, width, height, alpha=(format_id == 36))


def rgb565(value):
    r, g, b = value >> 11, (value >> 5) & 63, value & 31
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)


def decode_bc(data, width, height, *, alpha):
    stride = 16 if alpha else 8
    if len(data) < (width // 4) * (height // 4) * stride:
        raise ValueError("Truncated block-compressed texture")
    rgba = bytearray(width * height * 4)
    offset = 0
    for y in range(0, height, 4):
        for x in range(0, width, 4):
            if alpha:
                a0, a1 = data[offset:offset + 2]
                weights = int.from_bytes(data[offset + 2:offset + 8], "little")
                if a0 > a1:
                    alphas = (a0, a1, *((((7 - n) * a0 + n * a1) // 7) for n in range(1, 7)))
                else:
                    alphas = (a0, a1, *((((5 - n) * a0 + n * a1) // 5) for n in range(1, 5)), 0, 255)
            c0, c1, indices = struct.unpack_from("<HHI", data, offset + stride - 8)
            rgb0, rgb1 = rgb565(c0), rgb565(c1)
            if alpha or c0 > c1:
                colors = (rgb0, rgb1, tuple((2 * a + b) // 3 for a, b in zip(rgb0, rgb1)),
                          tuple((a + 2 * b) // 3 for a, b in zip(rgb0, rgb1)))
            else:
                colors = (rgb0, rgb1, tuple((a + b) // 2 for a, b in zip(rgb0, rgb1)), (0, 0, 0))
            for pixel in range(16):
                color = (indices >> (2 * pixel)) & 3
                opacity = alphas[(weights >> (3 * pixel)) & 7] if alpha else 255
                destination = ((y + pixel // 4) * width + x + pixel % 4) * 4
                rgba[destination:destination + 4] = bytes((*colors[color], opacity))
            offset += stride
    return bytes(rgba)


def encode_png(width, height, rgba):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    stride = width * 4
    rows = b"".join(b"\0" + rgba[i:i + stride] for i in range(0, len(rgba), stride))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def encode_tga(width, height, rgba):
    bgra = bytearray(rgba)
    bgra[0::4], bgra[2::4] = bgra[2::4], bgra[0::4]
    return struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, width, height, 32, 0x28) + bgra


def convert_model(data):
    # The Steam PC projectile is a known CTSE build. Match it before using the
    # source's stream offsets and surface table. Updated MDLs need a new layout.
    if hashlib.sha256(data).hexdigest() != MODEL_SHA256:
        raise ValueError("Unsupported Serious Sam 2 hand-grenade model revision")
    index_header, vertex_header = 10186, 11458
    if (data[index_header:index_header + 8] != b"STAR" + struct.pack("<I", 1236)
            or data[vertex_header:vertex_header + 8] != b"STAR" + struct.pack("<I", 5280)):
        raise ValueError("Unexpected grenade model buffer layout")
    positions = struct.unpack_from("<495f", data, vertex_header + 8)
    uvs = struct.unpack_from("<330f", data, vertex_header + 8 + 3960)
    indices = struct.unpack_from("<618H", data, index_header + 8)
    if not all(math.isfinite(value) for value in positions + uvs):
        raise ValueError("Invalid grenade vertex data")
    lines = ["mtllib model.mtl", "o HandGrenade"]
    mesh_vertices = bytearray()
    for i in range(0, len(positions), 3):
        x, y, z = positions[i:i + 3]
        lines.append(f"v {x:.9g} {y:.9g} {z:.9g}")
        uv_start = i // 3 * 2
        mesh_vertices += struct.pack("<5f", x, y, z, *uvs[uv_start:uv_start + 2])
    for i in range(0, len(uvs), 2):
        u, v = uvs[i:i + 2]
        lines.append(f"vt {u:.9g} {1 - v:.9g}")
    mesh_indices = bytearray()
    for name, vertex_offset, vertex_count, index_offset, index_count in (
        ("Metal", 0, 54, 0, 198), ("Grenade", 54, 111, 198, 420)
    ):
        lines += [f"g {name}", f"usemtl {name}"]
        group = indices[index_offset:index_offset + index_count]
        if max(group) >= vertex_count:
            raise ValueError("Invalid triangle index")
        for i in range(0, len(group), 3):
            triangle = tuple(vertex_offset + vertex + 1 for vertex in group[i:i + 3])
            lines.append("f " + " ".join(f"{vertex}/{vertex}" for vertex in triangle))
            mesh_indices += struct.pack("<3H", *(vertex - 1 for vertex in triangle))
    # Little endian. The header counts XYZ/UV float32 vertices and uint16
    # indices, with the first indexed surface (metal) ending at metal_end.
    # UV origin is top left so the TGA samples directly.
    mesh_header = struct.pack("<8s3I", b"SS2HGv1\0", 165, len(indices), 198)
    return ("\n".join(lines) + "\n").encode(), mesh_header + mesh_vertices + mesh_indices


def convert_pickup_mesh(data):
    # The original Hand_Grenades_Item wrapper references this two-surface
    # model. Its high LOD uses shared position/normal/UV streams, with
    # tangents only on the textured grenade shells.
    if hashlib.sha256(data).hexdigest() != PICKUP_MODEL_SHA256:
        raise ValueError("Unsupported Serious Sam 2 hand-grenade pickup model revision")
    index_header, vertex_header = 7592, 17384
    vertex_count, index_count = 870, 2610
    metal_vertices, metal_indices = 453, 990
    if (data[index_header:index_header + 8] != b"STAR" + struct.pack("<I", index_count * 2)
            or data[vertex_header:vertex_header + 8] != b"STAR" + struct.pack("<I", 34512)):
        raise ValueError("Unexpected grenade pickup model buffer layout")
    vertex_start = vertex_header + 8
    uv_start = vertex_start + vertex_count * 24 + (vertex_count - metal_vertices) * 16
    positions = struct.unpack_from(f"<{vertex_count * 3}f", data, vertex_start)
    uvs = struct.unpack_from(f"<{vertex_count * 2}f", data, uv_start)
    indices = struct.unpack_from(f"<{index_count}H", data, index_header + 8)
    if (not all(math.isfinite(value) for value in positions + uvs)
            or max(indices[:metal_indices]) >= metal_vertices
            or max(indices[metal_indices:]) >= vertex_count - metal_vertices):
        raise ValueError("Invalid grenade pickup mesh data")
    payload = bytearray(struct.pack("<8s3I", b"SS2HGv1\0", vertex_count, index_count, metal_indices))
    for i in range(vertex_count):
        payload += struct.pack("<5f", *positions[3*i:3*i + 3], *uvs[2*i:2*i + 2])
    payload += struct.pack(f"<{index_count}H", *indices[:metal_indices],
                           *(index + metal_vertices for index in indices[metal_indices:]))
    return bytes(payload)


def read_pcm(archive, name):
    data = read_asset(archive, name)
    with wave.open(BytesIO(data), "rb") as wav:
        if (wav.getnchannels(), wav.getsampwidth(), wav.getframerate(), wav.getcomptype()) != (1, 2, 44100, "NONE"):
            raise ValueError(f"Unexpected PCM audio format for {name}")
    return data


def material_library():
    # Original material color and UV scale from the two CShadeShaderArgs.
    return (b"newmtl Metal\nKd 0.28235294 0.28235294 0.28235294\n"
            b"newmtl Grenade\nKd 0.2745098 0.37254902 0.19607843\n"
            b"map_Kd -s 4 3 1 model.tga\n")


def install_assets(installation, output):
    if output.is_relative_to(installation) or output == installation:
        raise ValueError("Choose the SillyReEncounter profile directory as the output")
    with zipfile.ZipFile(installation / BASE_GRO) as base:
        model, mesh = convert_model(read_asset(base, MODEL))
        texture = encode_tga(*read_texture(read_asset(base, TEXTURE)))
        throw = read_pcm(base, THROW)
        patch_path = installation / HUD_GRO
        if patch_path.is_file():
            with zipfile.ZipFile(patch_path) as patch:
                hud = read_asset(patch, HUD)
        else:
            hud = read_asset(base, LEGACY_HUD)
    with zipfile.ZipFile(installation / PICKUP_GRO) as ammo:
        pickup = read_pcm(ammo, PICKUP)
        pickup_mesh = convert_pickup_mesh(read_asset(ammo, PICKUP_MODEL))
        pickup_metal = encode_tga(*read_texture(read_asset(ammo, PICKUP_METAL)))
    files = {"hud.png": encode_png(*read_texture(hud)), "throw.wav": throw, "pickup.wav": pickup,
             "model.obj": model, "model.mtl": material_library(), "model.tga": texture, "model.mesh": mesh,
             "pickup.mesh": pickup_mesh, "pickup-metal.tga": pickup_metal}
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".ss2-grenade-", dir=output) as temp:
        staging = Path(temp)
        for name, payload in files.items():
            (staging / name).write_bytes(payload)
        for name in files:
            os.replace(staging / name, output / name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ss2", required=True, type=Path, help="Local Serious Sam 2 installation")
    parser.add_argument("--output", required=True, type=Path, help="ss2-hand-grenade directory of a player profile")
    args = parser.parse_args()
    try:
        install_assets(args.ss2.resolve(strict=True), args.output.resolve())
    except (OSError, KeyError, ValueError, struct.error, zipfile.BadZipFile, zlib.error, wave.Error) as error:
        parser.exit(1, f"Could not import Serious Sam 2 hand grenade: {error}\n")
    print(f"Imported original hand-grenade assets to {args.output}")


if __name__ == "__main__":
    main()
