"""`make_logo` draws the "SECOND DROP" logo that the mod shows on the game title screen.

The text is drawn in Bahnschrift Bold with a blue metal gradient, a dark outline and a blue
glow, to look like the game's own logo (texture GC_LOGO_STARTMENU.TGA). The image has the
logo size in the 640-wide menu layout, since the game draws menu pictures with one texel per
layout pixel. The file goes to `OUTPUT_PATH` in mod/assets, which mod/build.sh copies into the
release folder. Its name starts with `gcsd_`: the texture switch leaves such files visible
in its original-textures mode.

Usage: python -I tools/mod/make_logo.py
"""
import struct
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

PROJECT_ROOT = Path(__file__).resolve().parents[2]  # This file is in the tools/mod folder.
MENU_IMAGE_DIR = PROJECT_ROOT / "mod" / "assets" / "data" / "textures" / "gfx"
OUTPUT_PATH = MENU_IMAGE_DIR / "gcsd_second_drop_logo.tga"
FONT_PATH = r"C:\Windows\Fonts\bahnschrift.ttf"
FONT_STYLE = "Bold"  # Named style of the Bahnschrift variable font.
LOGO_TEXT = "SECOND DROP"
IMAGE_WIDTH = 256  # Image size in pixels, at layout size.
IMAGE_HEIGHT = 40
TEXT_HEIGHT = 30  # Font size in pixels, at layout size.
SIDE_MARGIN = 16  # Smallest space left and right of the text, in pixels at layout size.
SUPERSAMPLING = 4  # The text is drawn this many times larger, then scaled down for smooth edges.
OUTLINE_FILTER_SIZE = 5  # Width of the maximum filter that grows the text into its outline.
GLOW_BLUR_RADIUS = 3  # Gaussian blur radius of the glow around the outline, in pixels.
GLOW_OPACITY = 0.6  # Share of the full alpha that the glow keeps.
LOGO_OPACITY = 0.75  # Share of its alpha that the whole logo keeps: slightly see-through.
GLOW_COLOR = (60, 140, 255)
OUTLINE_COLOR = (10, 20, 45)
# The fill has two gradients, from the top to the bottom of the text, with a dark band between
# them. `BAND_START` and `BAND_END` are shares of the text height.
UPPER_TOP_COLOR = (200, 235, 255)
UPPER_BOTTOM_COLOR = (110, 150, 255)
BAND_COLOR = (40, 70, 140)
LOWER_TOP_COLOR = (70, 120, 200)
LOWER_BOTTOM_COLOR = (130, 190, 240)
BAND_START = 0.45
BAND_END = 0.55
OPAQUE_ALPHA = 255
# TGA header values: image type 2 is uncompressed true color. The image descriptor holds the
# alpha bit count, and its origin bits 0 mean rows stored from the bottom up.
TGA_TRUE_COLOR = 2
TGA_BITS_PER_PIXEL = 32
TGA_ALPHA_BITS = 8


def draw_text_mask():
    """`draw_text_mask` draws the logo text as a coverage mask, centered in the image.

    Result: It returns the mask at image size, and the text's top row and the row below its
      bottom, as `(first_row, end_row)`, for the fill gradient.
    """
    # Draw the text, supersampled, into a mask that just fits it.
    font = ImageFont.truetype(FONT_PATH, TEXT_HEIGHT * SUPERSAMPLING)
    font.set_variation_by_name(FONT_STYLE)
    left, top, right, bottom = font.getbbox(LOGO_TEXT)
    text_mask = Image.new("L", (right - left, bottom - top), 0)
    ImageDraw.Draw(text_mask).text((-left, -top), LOGO_TEXT, font=font, fill=OPAQUE_ALPHA)

    # A text wider than the space between the side margins is narrowed to fit, and keeps its
    # height. Cutting it would lose letters.
    max_width = (IMAGE_WIDTH - 2 * SIDE_MARGIN) * SUPERSAMPLING
    if text_mask.width > max_width:
        text_mask = text_mask.resize((max_width, text_mask.height), Image.LANCZOS)

    # Center the text, then scale the mask down to the image size.
    large_mask = Image.new("L", (IMAGE_WIDTH * SUPERSAMPLING, IMAGE_HEIGHT * SUPERSAMPLING), 0)
    text_left = (large_mask.width - text_mask.width) // 2
    text_top = (large_mask.height - text_mask.height) // 2
    large_mask.paste(text_mask, (text_left, text_top))
    text_rows = (text_top // SUPERSAMPLING, (text_top + text_mask.height) // SUPERSAMPLING)
    return large_mask.resize((IMAGE_WIDTH, IMAGE_HEIGHT), Image.LANCZOS), text_rows


def mix_colors(first, second, share):
    """`mix_colors` returns the color `share` of the way from `first` to `second`."""
    return tuple(round(a + (b - a) * share) for a, b in zip(first, second))


def find_fill_color(text_share):
    """`find_fill_color` returns the fill color at `text_share` of the text height, from the top.

    The upper gradient ends at `BAND_START`, and the lower one starts at `BAND_END`.
    """
    if text_share < BAND_START:
        return mix_colors(UPPER_TOP_COLOR, UPPER_BOTTOM_COLOR, text_share / BAND_START)
    if text_share < BAND_END:
        return BAND_COLOR
    lower_share = (text_share - BAND_END) / (1 - BAND_END)
    return mix_colors(LOWER_TOP_COLOR, LOWER_BOTTOM_COLOR, lower_share)


def draw_metal_fill(text_rows):
    """`draw_metal_fill` returns an opaque image whose rows have the fill color at their height.

    `text_rows` gives the text's top row and the row below its bottom. Rows above and below the
    text take the colors at its top and bottom.
    """
    fill = Image.new("RGBA", (IMAGE_WIDTH, IMAGE_HEIGHT))
    first_row, end_row = text_rows
    text_row_count = max(1, end_row - first_row)
    for row in range(IMAGE_HEIGHT):
        text_share = min(1, max(0, (row - first_row) / text_row_count))
        color = find_fill_color(text_share) + (OPAQUE_ALPHA,)
        for column in range(IMAGE_WIDTH):
            fill.putpixel((column, row), color)
    return fill


def make_color_layer(color, alpha_mask):
    """`make_color_layer` returns an image of one `color`, with `alpha_mask` as its alpha."""
    layer = Image.new("RGBA", (IMAGE_WIDTH, IMAGE_HEIGHT), color + (0,))
    layer.putalpha(alpha_mask)
    return layer


def draw_logo():
    """`draw_logo` returns the logo image: the glow, the outline, then the metal fill on top."""
    # The outline is the text grown by the maximum filter, and the glow is the outline blurred.
    text_mask, text_rows = draw_text_mask()
    outline_mask = text_mask.filter(ImageFilter.MaxFilter(OUTLINE_FILTER_SIZE))
    glow_mask = outline_mask.filter(ImageFilter.GaussianBlur(GLOW_BLUR_RADIUS))
    glow_mask = glow_mask.point(lambda value: round(value * GLOW_OPACITY))

    # Stack the layers on a transparent image.
    logo = Image.new("RGBA", (IMAGE_WIDTH, IMAGE_HEIGHT), (0, 0, 0, 0))
    logo.alpha_composite(make_color_layer(GLOW_COLOR, glow_mask))
    logo.alpha_composite(make_color_layer(OUTLINE_COLOR, outline_mask))
    fill = draw_metal_fill(text_rows)
    fill.putalpha(text_mask)
    logo.alpha_composite(fill)

    # The game draws menu images with their alpha, and the logo transparency is therefore made
    # in the image.
    logo.putalpha(logo.getchannel("A").point(lambda value: round(value * LOGO_OPACITY)))
    return logo


def write_tga(image, path):
    """`write_tga` writes the RGBA `image` to `path` as an uncompressed 32-bit TGA file.

    The file has 8 alpha bits and stores its rows from the bottom up, the same form as the game
    menu images (MNGM_STARTMENU_*.TGA). Each pixel is stored as blue, green, red, alpha.
    """
    # Header fields: no image ID and no color map, image type, color map start, length and
    # depth, x and y origin, width, height, bits per pixel, and the image descriptor.
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, TGA_TRUE_COLOR, 0, 0, 0, 0, 0, image.width,
                         image.height, TGA_BITS_PER_PIXEL, TGA_ALPHA_BITS)

    # Pixel bytes, from the bottom row up.
    pixels = []
    for row in range(image.height - 1, -1, -1):
        for column in range(image.width):
            red, green, blue, alpha = image.getpixel((column, row))
            pixels.append(bytes((blue, green, red, alpha)))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + b"".join(pixels))


def main():
    """`main` draws the logo and writes it to `OUTPUT_PATH`."""
    write_tga(draw_logo(), OUTPUT_PATH)
    print(f"wrote {OUTPUT_PATH.relative_to(PROJECT_ROOT)}")


if __name__ == "__main__":
    main()
