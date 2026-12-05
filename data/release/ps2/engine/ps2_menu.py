"""Read the PS2 multiplayer menu's image atlases and map titles."""
from io import BytesIO
from math import ceil, floor
from struct import unpack_from

from PIL import Image

from convert_ps2_skins import decode_palette_texture
from prepare_ps2_pack import database_records
from ps2_content import Container, MAPS

# String identifiers from the PAL multiplayer level table. These resolve to
# titles in GERMAN.TDB and preserve the existing native paths and level IDs.
MAP_TITLE_KEYS = {
    "canyon": 0xD0A2DC35,
    "egypt": 0xE85178A0,
    "flight": 0xD0A2F2D1,
    "fort": 0x7428B940,
    "maya": 0x7428B7CE,
    "medieval": 0x428C1F87,
    "military": 0x428C8545,
    "offworld": 0x428C93EF,
    "russia": 0xD0A3597B,
    "teeth": 0xE8518CF0,
    "venice": 0xD0A333F3,
    "vertigo": 0xA146980B,
    "western": 0xA146A5E3,
    "victorian": 0x851A59FA,
    "neo_tokyo": 0xE851A14C,
}


def map_titles(table):
    offsets = {key: offset for offset, _, key in database_records(table, "<")}
    titles = {}
    for name in MAPS:
        start = offsets[MAP_TITLE_KEYS[name]]
        end = table.index(b"\0", start)
        titles[name] = table[start:end].decode("latin1")
    return titles


def atlas_sprites(frontend, atlas_name, requested):
    models = {frontend.text(frontend.u(model + 4)): model for model in frontend.chain(8)}
    material = frontend.u(models[atlas_name] + 12)
    texture = frontend.u(material + 8)
    width, height, rgba = decode_palette_texture(frontend, texture)
    atlas = Image.frombytes("RGBA", (width, height), bytes(rgba))
    result = {}
    for sprite in frontend.chain(texture + 36):
        name = frontend.text(frontend.u(sprite + 4)).lower()
        if name not in requested:
            continue
        # The PS2 descriptor uses normalized coordinates for texel centres.
        # Keep the first and last texels when importing the sprite.
        u0, v0, u1, v1 = unpack_from("<4f", frontend.image, sprite + 16)
        left, top = floor(u0 * width), floor(v0 * height)
        right, bottom = ceil(u1 * width), ceil(v1 * height)
        if not (0 <= left < right <= width and 0 <= top < bottom <= height) or name in result:
            raise ValueError(f"Invalid PS2 menu sprite {name}")
        png = BytesIO()
        atlas.crop((left, top, right, bottom)).save(png, format="PNG")
        result[name] = png.getvalue()
    if result.keys() != set(requested):
        raise ValueError(f"Incomplete PS2 menu atlas {atlas_name}")
    return result


def read_menu(disc):
    frontend = Container(disc.read("FRONTEND.G"))
    previews = atlas_sprites(frontend, "LevelGfx2", MAPS)
    online = atlas_sprites(frontend, "FrontEndA", {"online"})["online"]
    return previews, online
