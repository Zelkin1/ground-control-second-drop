"""`make_hd_fonts` draws the large font images that the mod shows in place of the game fonts.

For each game font image in the archives, it writes an image exactly 4 times larger, with
each glyph drawn again in Orbitron (archive/large_fonts/fonts, SIL Open Font License) in the
glyph box of the game image. The glyphs keep the game font colors and its shadow, 1 game pixel
down and to the right. The archived font module (archive/large_fonts/hd_fonts.c) draws the large
image with the size fields of the game texture, and only an exact factor of 4 lands each glyph
on its box. docs/game/drawing.md, section "Fonts", describes the game font files. The tool and
the module are archived, and the mod does not build or ship them.

Usage: python -I archive/large_fonts/make_hd_fonts.py [game folder]
"""
import io
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

PROJECT_ROOT = Path(__file__).resolve().parents[2]  # This file is in archive/large_fonts.
sys.path.insert(0, str(PROJECT_ROOT / "tools" / "common"))
from sdf import Archive

DEFAULT_GAME_DIR = Path(r"C:\Program Files\GOG Galaxy\Games\Ground Control")
# Archives with font images, relative to the game folder. A font in both keeps the first copy.
ARCHIVE_PATHS = ["data/graphics.sdf", "data/mods/DARKCONS/DARKCONS0.sdf"]
# Orbitron variable font; `FONT_STYLE` names its style.
FONT_PATH = PROJECT_ROOT / "archive" / "large_fonts" / "fonts" / "Orbitron.ttf"
FONT_STYLE = "Black"
# Output root, the counterpart of the game data/ folder, in the ignored build folder. The font
# module looks for each large image next to the game font file, under the font file name with
# `HD_PREFIX` in front.
OUTPUT_DIR = PROJECT_ROOT / "build" / "large_fonts" / "data"
HD_PREFIX = "gcmod_hd_"
HD_FACTOR = 4  # Large image pixels per game image pixel, on each axis.
# A Gaussian blur of this radius, in large image pixels, softens the sharp glyph edges.
SOFTEN_RADIUS = 0.6
GLYPH_ROWS = 7  # Glyph rows in each game font image, each 1/7 of the image height.
SHADOW_OFFSET = 1  # Shadow offset to the right and down, in game pixels.
# Pixel classes of the game image, as shares of full alpha and full brightness: the fill color
# comes from opaque bright pixels, and the shadow color from opaque dark ones. A pixel belongs
# to the fill mask when its alpha times its share of the fill brightness is above `FILL_SHARE`.
OPAQUE_SHARE = 0.8
BRIGHT_SHARE = 0.5
DARK_SHARE = 0.2
FILL_SHARE = 0.5
CHAR_COUNT = 256  # Entries in a glyph table: one per 8-bit character code.
# A private use character that Orbitron lacks. Pillow draws it with the glyph that it draws for
# any missing character.
MISSING_PROBE = "\ue000"
PROBE_FONT_SIZE = 100  # Font size in pixels for measuring the Orbitron capital height.
GLYPH_MARGIN = 1  # Empty pixels around a drawn glyph mask, on each side.
FULL_BYTE = 255  # Largest 8-bit pixel value: full coverage or full brightness.
IMAGE_EXTENSION = ".TGA"
TABLE_EXTENSION = ".TXT"
# WHY: the option sliders draw their numbers with these fonts (slider constructor 0x4629b0); the
# user asked for numbers at the small capital height of the labels.
DIGIT_FONT_SOURCES = ["GFX/FONT/FONT_MUI.TGA", "GFX/FONT/FONT_MUI_OND.TGA",
                      "GFX/FONT/FONT_MUI_PX.TGA"]
DIGIT_PREFIX = "gcmod_digits_"
DIGITS = "0123456789"
DIGIT_GAP = 2


def is_font_image(path):
    """`is_font_image` returns whether the archive `path` names a game font image."""
    upper = path.upper()
    return "/FONT/FONT_" in upper and upper.endswith(IMAGE_EXTENSION)


def read_fonts(game_dir):
    """`read_fonts` reads each font image with a glyph table next to it from the archives.

    Result: a dict from the upper-case archive path of the image to its image and table bytes.
    """
    fonts = {}
    for archive_path in ARCHIVE_PATHS:
        archive = Archive(game_dir / archive_path)
        entries = {path.upper(): (size, offset) for path, size, offset in archive.list_entries()}

        # The table has the image path with .TXT in place of .TGA.
        for path, (size, offset) in entries.items():
            table_path = path[:-len(IMAGE_EXTENSION)] + TABLE_EXTENSION
            if not is_font_image(path) or table_path not in entries:
                continue
            image_bytes = archive.read_entry_data(size, offset)
            table_bytes = archive.read_entry_data(*entries[table_path])
            if path in fonts and fonts[path][0] != image_bytes:
                print(f"warning: {path} differs in {archive_path}; the first copy is used")
            fonts.setdefault(path, (image_bytes, table_bytes))
    return fonts


def find_glyph_boxes(alpha):
    """`find_glyph_boxes` finds the glyph boxes of a font image from its `alpha` channel.

    It finds them as the game font constructor does for 32-bit images (0x4313d0): in each of the
    `GLYPH_ROWS` rows, a glyph is a run of columns that have a pixel of nonzero alpha.
    Result: the boxes as `(x, y, width, height)`, row by row, from left to right.
    """
    cell_height = alpha.shape[0] // GLYPH_ROWS
    boxes = []
    for row in range(GLYPH_ROWS):
        band = alpha[row * cell_height:(row + 1) * cell_height]
        is_used = (band > 0).any(axis=0)  # Columns of the row with a nonzero alpha pixel.
        column = 0
        while column < alpha.shape[1]:
            if not is_used[column]:
                column += 1
                continue
            start = column
            while column < alpha.shape[1] and is_used[column]:
                column += 1
            boxes.append((start, row * cell_height, column - start, cell_height))
    return boxes


def map_boxes_to_chars(boxes, table_text):
    """`map_boxes_to_chars` returns a dict from each character of the glyph table to its box.

    `table_text` holds one glyph index per character code, -1 for none. As in the game, the k-th
    box goes to the character with the k-th smallest index. Characters without a box are left out.
    """
    indices = [int(value) for value in table_text.split()][:CHAR_COUNT]
    used = sorted((index, code) for code, index in enumerate(indices) if index >= 0)
    return {chr(code): boxes[order] for order, (_, code) in enumerate(used) if order < len(boxes)}


def find_style(rgba):
    """`find_style` finds the fill and shadow colors of a game font image, and its fill pixels.

    `rgba` holds the image as floats from 0 to 1. Result: the most common bright color, the mean
    dark color, and a mask of the pixels that belong to the glyph fill rather than its shadow.
    """
    alpha = rgba[..., 3]
    brightness = rgba[..., :3].mean(axis=2)
    opaque = alpha > OPAQUE_SHARE
    bright = opaque & (brightness > BRIGHT_SHARE)
    dark = opaque & (brightness < DARK_SHARE)

    # Colors are compared as bytes. A font without dark pixels gets a black shadow.
    colors, counts = np.unique((rgba[bright][:, :3] * FULL_BYTE).round().astype(int), axis=0,
                               return_counts=True)
    fill_color = colors[counts.argmax()] / FULL_BYTE
    shadow_color = rgba[dark][:, :3].mean(axis=0) if dark.any() else np.zeros(3)

    # `share` places each pixel brightness between the shadow (0) and the mean fill (1). Edge
    # pixels mix both, and the mask keeps those with enough fill in them.
    share = np.clip((brightness - shadow_color.mean()) /
                    (rgba[bright][:, :3].mean() - shadow_color.mean()), 0, 1)
    fill_mask = alpha * share > FILL_SHARE
    return fill_color, shadow_color, fill_mask


def find_ink_box(mask, box):
    """`find_ink_box` returns the bounds of the set `mask` pixels in the glyph `box`.

    Result: `(left, top, right, bottom)` in image pixels, with the right and bottom edges
      exclusive, or None for a box without set pixels.
    """
    x, y, width, height = box
    region = mask[y:y + height, x:x + width]
    rows = np.where(region.any(axis=1))[0]
    columns = np.where(region.any(axis=0))[0]
    if not len(rows):
        return None
    return x + columns[0], y + rows[0], x + columns[-1] + 1, y + rows[-1] + 1


def load_font(pixel_size):
    """`load_font` loads Orbitron in `FONT_STYLE` at the font size `pixel_size`."""
    font = ImageFont.truetype(str(FONT_PATH), pixel_size)
    font.set_variation_by_name(FONT_STYLE)
    return font


def find_font_size(target_height):
    """`find_font_size` returns the font size whose capital H is `target_height` pixels high.

    The capital height grows in proportion to the font size, and one measure at
    `PROBE_FONT_SIZE` gives the factor.
    """
    probe = load_font(PROBE_FONT_SIZE)
    left, top, right, bottom = probe.getbbox("H", anchor="ls")
    return max(1, round(PROBE_FONT_SIZE * target_height / (bottom - top)))


def is_glyph_missing(font, char):
    """`is_glyph_missing` returns whether `font` lacks `char`.

    Pillow draws a missing character with the same glyph as `MISSING_PROBE`.
    """
    glyph, _ = draw_glyph_mask(font, char)
    missing, _ = draw_glyph_mask(font, MISSING_PROBE)
    return glyph.size == missing.size and glyph.tobytes() == missing.tobytes()


def draw_glyph_mask(font, char):
    """`draw_glyph_mask` draws `char` in `font` as a coverage mask that just fits it.

    The mask has `GLYPH_MARGIN` empty pixels on each side. Result: the mask, and the baseline
      row in it.
    """
    left, top, right, bottom = font.getbbox(char, anchor="ls")
    mask_size = (right - left + 2 * GLYPH_MARGIN, bottom - top + 2 * GLYPH_MARGIN)
    mask = Image.new("L", mask_size, 0)
    origin = (GLYPH_MARGIN - left, GLYPH_MARGIN - top)  # Baseline start of the text in the mask.
    ImageDraw.Draw(mask).text(origin, char, font=font, fill=FULL_BYTE, anchor="ls")
    return mask, GLYPH_MARGIN - top


def place_glyph(canvas, glyph_mask, glyph_baseline, ink_box, baseline_y, box):
    """`place_glyph` draws `glyph_mask` into the large `canvas`, centered on the game glyph.

    `ink_box` and `box` are the game glyph bounds and its glyph box, and `baseline_y` the game
    baseline row, all in game pixels. `glyph_baseline` is the baseline row in `glyph_mask`.
    """
    ink_left, _, ink_right, _ = ink_box
    box_x, _, box_width, _ = box

    # The game advances each glyph by its box width, and a glyph past the box would overlap the
    # next one. A wider glyph is narrowed to the box width less the shadow column.
    room = (box_width - SHADOW_OFFSET) * HD_FACTOR  # Fill width that the box leaves.
    if glyph_mask.width > room:
        glyph_mask = glyph_mask.resize((room, glyph_mask.height), Image.LANCZOS)

    # Center the glyph on the game glyph, inside the box.
    center_x = (ink_left + ink_right) / 2 * HD_FACTOR
    left = int(round(center_x - glyph_mask.width / 2))
    right_limit = (box_x + box_width - SHADOW_OFFSET) * HD_FACTOR - glyph_mask.width
    left = min(max(left, box_x * HD_FACTOR), right_limit)
    top = baseline_y * HD_FACTOR - glyph_baseline
    canvas.paste(FULL_BYTE, (left, top), glyph_mask)


def make_hd_font(image_bytes, table_bytes):
    """`make_hd_font` returns the large image of the game font in `image_bytes`.

    `table_bytes` is its glyph table. Each glyph is drawn again in Orbitron in its box, on the
    baseline of the game font, with the game colors and shadow.
    """
    image = Image.open(io.BytesIO(image_bytes)).convert("RGBA")
    rgba = np.asarray(image).astype(np.float32) / FULL_BYTE
    boxes = find_glyph_boxes(np.asarray(image)[..., 3])
    char_boxes = map_boxes_to_chars(boxes, table_bytes.decode("latin1"))
    fill_color, shadow_color, fill_mask = find_style(rgba)

    # The capital height and the baseline come from the game H, and the small capital height
    # from the game h: the game draws lowercase letters as small capitals. All glyph rows have
    # the same height, and the baseline lies at the same offset in each.
    cap_box = find_ink_box(fill_mask, char_boxes["H"])
    small_box = find_ink_box(fill_mask, char_boxes.get("h", char_boxes["H"]))
    baseline_offset = cap_box[3] - char_boxes["H"][1]
    capital_font = load_font(find_font_size((cap_box[3] - cap_box[1]) * HD_FACTOR))
    small_font = load_font(find_font_size((small_box[3] - small_box[1]) * HD_FACTOR))

    # `canvas` gets the fill of the Orbitron glyphs, and `fallback` the fill of the game glyphs
    # that Orbitron lacks, both at the large size.
    canvas = Image.new("L", (image.width * HD_FACTOR, image.height * HD_FACTOR), 0)
    fallback = Image.new("L", canvas.size, 0)
    for char, box in char_boxes.items():
        ink_box = find_ink_box(fill_mask, box)
        if ink_box is None:
            continue

        # A lowercase letter is drawn as its capital in the small font. A letter whose capital
        # has more than one character, such as "ß", stays as it is.
        is_small = char.islower() and len(char.upper()) == 1
        font = small_font if is_small else capital_font
        drawn_char = char.upper() if is_small else char

        # A character that Orbitron lacks keeps the fill of its game glyph, enlarged without
        # filtering.
        if is_glyph_missing(font, drawn_char):
            x, y, width, height = box
            region = (fill_mask[y:y + height, x:x + width] * FULL_BYTE).astype(np.uint8)
            enlarged = Image.fromarray(region).resize((width * HD_FACTOR, height * HD_FACTOR),
                                                      Image.NEAREST)
            fallback.paste(enlarged, (x * HD_FACTOR, y * HD_FACTOR))
            continue
        glyph_mask, glyph_baseline = draw_glyph_mask(font, drawn_char)
        place_glyph(canvas, glyph_mask, glyph_baseline, ink_box, box[1] + baseline_offset, box)

    combined = Image.fromarray(np.maximum(np.asarray(canvas), np.asarray(fallback)))
    softened = combined.filter(ImageFilter.GaussianBlur(SOFTEN_RADIUS))
    fill = np.asarray(softened).astype(np.float32) / FULL_BYTE
    return compose(fill, fill_color, shadow_color)


def compose(fill, fill_color, shadow_color):
    """`compose` returns the RGBA image of the glyph `fill` coverage, with its shadow under it.

    The shadow is the fill moved `SHADOW_OFFSET` game pixels right and down. The fill lies over
    it, as in alpha compositing.
    """
    offset = SHADOW_OFFSET * HD_FACTOR
    shadow = np.zeros_like(fill)
    shadow[offset:, offset:] = fill[:-offset, :-offset]

    # The color sum is premultiplied by coverage, and the division by `alpha` undoes it. Fully
    # transparent pixels keep a zero color.
    alpha = fill + shadow * (1 - fill)
    color = (fill_color[None, None, :] * fill[..., None] +
             shadow_color[None, None, :] * (shadow * (1 - fill))[..., None])
    color = color / np.where(alpha > 0, alpha, 1)[..., None]
    pixels = np.concatenate([color, alpha[..., None]], axis=2)
    return Image.fromarray((np.clip(pixels, 0, 1) * FULL_BYTE).round().astype(np.uint8), "RGBA")


def make_digit_font(image_bytes, table_bytes):
    image = Image.open(io.BytesIO(image_bytes)).convert("RGBA")
    rgba = np.asarray(image).astype(np.float32) / FULL_BYTE
    char_boxes = map_boxes_to_chars(find_glyph_boxes(np.asarray(image)[..., 3]),
                                    table_bytes.decode("latin1"))
    fill_color, shadow_color, fill_mask = find_style(rgba)
    cap_box = find_ink_box(fill_mask, char_boxes["H"])
    small_box = find_ink_box(fill_mask, char_boxes["h"])
    baseline_offset = cap_box[3] - char_boxes["H"][1]
    font = load_font(find_font_size((small_box[3] - small_box[1]) * HD_FACTOR))

    # WHY: each digit starts on a whole game pixel and keeps `DIGIT_GAP` empty game columns
    # after its shadow, so the game scan of the small image finds one box per digit, and each
    # box of the large image is exactly 4 times its small box.
    canvas = Image.new("L", (image.width * HD_FACTOR, image.height * HD_FACTOR), 0)
    x = DIGIT_GAP * HD_FACTOR
    for digit in DIGITS:
        glyph_mask, glyph_baseline = draw_glyph_mask(font, digit)
        canvas.paste(FULL_BYTE, (x, baseline_offset * HD_FACTOR - glyph_baseline), glyph_mask)
        glyph_width = -(-glyph_mask.width // HD_FACTOR) + SHADOW_OFFSET
        x += (glyph_width + DIGIT_GAP) * HD_FACTOR
    softened = canvas.filter(ImageFilter.GaussianBlur(SOFTEN_RADIUS))
    large = compose(np.asarray(softened).astype(np.float32) / FULL_BYTE, fill_color,
                    shadow_color)
    small = large.resize(image.size, Image.BOX)
    table_lines = [str(DIGITS.index(chr(code))) if chr(code) in DIGITS else "-1"
                   for code in range(CHAR_COUNT)]
    return small, "\r\n".join(table_lines) + "\r\n", large


def find_digit_paths(archive_path):
    parts = archive_path.lower().split("/")
    base = DIGIT_PREFIX + parts[-1]
    small_path = OUTPUT_DIR.joinpath(*parts[:-1], base)
    large_path = OUTPUT_DIR.joinpath(*parts[:-1], HD_PREFIX + base)
    return small_path, small_path.with_suffix(TABLE_EXTENSION.lower()), large_path


def find_output_path(archive_path):
    """`find_output_path` returns the large image path for the game font at `archive_path`.

    The path keeps the archive folders in lowercase, under `OUTPUT_DIR`.
    """
    parts = archive_path.lower().split("/")
    parts[-1] = HD_PREFIX + parts[-1]
    return OUTPUT_DIR.joinpath(*parts)


def main(argv):
    """`main` writes the large image of each game font. `argv[1]` can name the game folder."""
    game_dir = Path(argv[1]) if len(argv) > 1 else DEFAULT_GAME_DIR
    for archive_path, (image_bytes, table_bytes) in sorted(read_fonts(game_dir).items()):
        output_path = find_output_path(archive_path)
        output_path.parent.mkdir(parents=True, exist_ok=True)
        make_hd_font(image_bytes, table_bytes).save(output_path, format="TGA")
        print(f"wrote {output_path.relative_to(PROJECT_ROOT)}")
        if archive_path not in DIGIT_FONT_SOURCES:
            continue
        small, table_text, large = make_digit_font(image_bytes, table_bytes)
        small_path, table_path, large_path = find_digit_paths(archive_path)
        small.save(small_path, format="TGA")
        table_path.write_bytes(table_text.encode("latin1"))
        large.save(large_path, format="TGA")
        print(f"wrote {small_path.relative_to(PROJECT_ROOT)} and its table and large image")


if __name__ == "__main__":
    main(sys.argv)
