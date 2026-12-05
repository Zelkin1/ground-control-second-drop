"""This tool extracts the textures of Ground Control from its .sdf archives, sorted by category.

It reads every .sdf archive in the game data folder and writes each .tga and .jpg file below the
output folder, in the category folder that `find_category` picks from the archive folder and the
file name. The folder `game_textures/` is not in Git, because the textures are part of the game
and under its copyright.

Usage:
  python -I tools/mod/dump_textures.py [data_folder] [output_folder]

Without arguments, the tool reads the data folder of the GOG version of the game and writes to
`game_textures/base_game/` in the project folder.
"""
import collections
import re
import sys
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent.parent  # This script is in `tools/mod`.
COMMON_DIR = TOOLS_DIR / "common"  # The shared readers are in this folder.
sys.path.insert(0, str(COMMON_DIR))
from sdf import Archive

PROJECT_FOLDER = TOOLS_DIR.parent
DEFAULT_DATA_FOLDER = Path(r"C:\Program Files\GOG Galaxy\Games\Ground Control\data")
DEFAULT_OUTPUT_FOLDER = PROJECT_FOLDER / "game_textures" / "base_game"
TEXTURE_SUFFIXES = (".tga", ".jpg")
# A terrain tile name is the set prefix (3 letters and an optional digit), `_`, 2 or 3 letters,
# and a number. Group 1 is the set prefix.
TERRAIN_PATTERN = re.compile(r"^([A-Z]{3}\d?)_[A-Z]{2,3}\d+\.TGA$", re.IGNORECASE)
# A prefix counts as a terrain set from this many tile names. With fewer names, other textures
# that match the pattern by chance could be sorted as terrain.
MIN_TERRAIN_SET_SIZE = 5
# Categories for the textures that no folder rule or terrain set places. The patterns are checked
# in order on the upper-case file name, and the first match picks the category.
NAME_CATEGORIES = [
    ("sky", re.compile(r"CLOUD|SKY|_FOG\.TGA$")),
    ("effects", re.compile(r"^(EXPL|BIGEXP|EFF|SMOKE|SSMOKE|PART|LASER|HALO|BLOOD|FIRE|FLASH|"
                           r"SPARK|STREAK|ACSHOT|ACID|HEALFLASH|EL_)|GLOW|POOF")),
    ("vegetation", re.compile(r"TREE|WEED|PLANT|LEAF|GRASS|BUSH|NATURE|KVIST|FLOWER|FERN|PALM|"
                              r"ROOTS")),
    ("multiplayer", re.compile(r"^(MPLAY|MULTIPLAYER)")),
    ("units/weapons", re.compile(r"^WEP")),
    ("units/crayven", re.compile(r"^CC|JAEGER|MARINE")),
    ("units/order", re.compile(r"^WC|^OND_|PALADIN|TEMPLAR|CRUSADER")),
    ("interface/icons", re.compile(r"^SPECIAL|ICON")),
]
# Archive folders (lower case) and their category folders. The first folder that starts the
# texture path picks the category, and the rest of the path is kept below the category folder.
# Subfolders come before their parent folders; otherwise, the parent folder would match first.
FOLDER_CATEGORIES = [
    ("textures/gfx/ondcol/", "interface/menus_order/"),
    ("textures/gfx/banners/", "interface/banners/"),
    ("textures/gfx/", "interface/menus/"),
    ("textures/effects/", "effects/"),
    ("textures/desert/", "environment_variants/desert/"),
    ("textures/jungle/", "environment_variants/jungle/"),
    ("textures/winter/", "environment_variants/winter/"),
    ("textures/pimp/", "environment_variants/pimp/"),
    ("multiplayer/missions/", "missions/multiplayer/"),
    ("missions/", "missions/"),
    ("gfx/", "interface/"),
]


def list_textures(data_folder):
    """`list_textures` returns `(archive, archive_name, path, size, offset)` for each texture in
    the .sdf archives of `data_folder`.

    `archive_name` is the archive file name without its extension, and `path` uses `/` between
    folders.
    """
    textures = []
    for archive_path in sorted(data_folder.glob("*.sdf")):
        archive = Archive(archive_path)
        for entry_path, size, offset in archive.list_entries():
            path = entry_path.replace("\\", "/")
            if path.lower().endswith(TEXTURE_SUFFIXES):
                textures.append((archive, archive_path.stem, path, size, offset))
    return textures


def find_terrain_sets(textures):
    """`find_terrain_sets` returns the upper-case prefixes of the terrain sets in `textures`.

    A prefix is a set when at least `MIN_TERRAIN_SET_SIZE` texture names match `TERRAIN_PATTERN`
    with it.
    """
    counts = collections.Counter()
    for _, _, path, _, _ in textures:
        match = TERRAIN_PATTERN.match(path.rpartition("/")[2])
        if match:
            counts[match.group(1).upper()] += 1
    return {prefix for prefix, count in counts.items() if count >= MIN_TERRAIN_SET_SIZE}


def find_category(path, terrain_sets):
    """`find_category` returns the category folder for the texture at `path`, ending with `/`.

    It tries the folder rules first, then the archive root, the terrain sets in `terrain_sets`,
    and the name rules. The other textures go to `buildings_props_other/`.
    """
    # Folder rules
    folder, _, name = path.rpartition("/")
    folder_key = (folder + "/").lower()
    for source_folder, category_folder in FOLDER_CATEGORIES:
        if folder_key.startswith(source_folder):
            return category_folder + folder_key[len(source_folder):]

    # Files at the archive root: the splash images belong to the launcher.
    if folder_key == "/":
        return "interface/launcher/" if name.upper().startswith("SPLASH") else "other/"

    # Terrain sets, then name rules
    terrain_match = TERRAIN_PATTERN.match(name)
    if terrain_match and terrain_match.group(1).upper() in terrain_sets:
        return f"terrain/{terrain_match.group(1).lower()}/"
    for category, pattern in NAME_CATEGORIES:
        if pattern.search(name.upper()):
            return category + "/"
    return "buildings_props_other/"


def write_texture(output_folder, category, name, archive_name, data):
    """`write_texture` writes `data` to the file `name` in the `category` folder below
    `output_folder`, and returns "written".

    When that file already holds the same bytes, it writes nothing and returns "same". When it
    holds another texture from an earlier archive, the new file name ends with `archive_name`, and
    the result is "renamed". A file under that new name with the same bytes also gives "same".
    """
    target = output_folder / category / name
    result = "written"
    if target.exists():
        if target.read_bytes() == data:
            return "same"
        target = target.with_name(f"{target.stem}_{archive_name}{target.suffix}")
        if target.exists() and target.read_bytes() == data:
            return "same"
        result = "renamed"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)
    return result


def main():
    """`main` extracts the textures of the data folder (first argument) into the output folder
    (second argument), and prints the texture count of each top category folder.
    """
    # The terrain sets come from the names in all archives, before any texture is sorted.
    data_folder = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_DATA_FOLDER
    output_folder = Path(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_OUTPUT_FOLDER
    textures = list_textures(data_folder)
    terrain_sets = find_terrain_sets(textures)

    # Write each texture and count the results
    results = collections.Counter()
    category_counts = collections.Counter()
    for archive, archive_name, path, size, offset in textures:
        category = find_category(path, terrain_sets)
        data = archive.read_entry_data(size, offset)
        name = path.rpartition("/")[2]
        result = write_texture(output_folder, category, name, archive_name, data)
        results[result] += 1
        category_counts[category.split("/")[0]] += 1

    # Summary
    for category, count in sorted(category_counts.items()):
        print(f"{count:6d} {category}")
    written_count = results["written"] + results["renamed"]
    print(f"{written_count} files written to {output_folder}, {results['renamed']} of them "
          f"renamed with the archive name, {results['same']} duplicates skipped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
