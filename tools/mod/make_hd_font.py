"""`make_hd_font` makes a large font image for the mod from an upscaled copy of a game font.

While the interface is scaled, the mod draws the game text from font images 4 times the game
size (mod/graphics/fonts/hd_fonts.c). The game cuts each glyph from a fixed box of its font
image, so each large glyph has to sit in that box at 4 times the size. A generative upscaler
moves glyphs by up to 8 game pixels, and by different amounts along a row. `make_hd_font`
therefore scales the upscaled image to 4 times the game font size, finds where each glyph best
matches the game glyph, and copies it from there into its box.

The upscaled images and the results are game art, kept out of git. The result goes to
`OUTPUT_DIR`, laid out like the game data folder; mod/build.sh leaves it out of the release
folder. A preview on a grey background goes to `PREVIEW_DIR`.

Usage: python tools/mod/make_hd_font.py GAME_FONT_PATH UPSCALED_IMAGE [game folder]
  GAME_FONT_PATH is the font path in the game archives, such as gfx/font/font_mui_white.tga.
"""
import io
import sys
from pathlib import Path

import numpy as np
from PIL import Image

PROJECT_ROOT = Path(__file__).resolve().parents[2]  # This file is in the tools/mod folder.
sys.path.insert(0, str(PROJECT_ROOT / "tools" / "common"))
from sdf import Archive

DEFAULT_GAME_DIR = Path(r"C:\Program Files\GOG Galaxy\Games\Ground Control")
# Game archives with fonts, relative to the game folder: the Phoenix fonts are in Dark Conspiracy.
ARCHIVE_PATHS = ["data/graphics.sdf", "data/mods/DARKCONS/DARKCONS0.sdf"]
OUTPUT_DIR = PROJECT_ROOT / "build" / "hd_font" / "data"
PREVIEW_DIR = PROJECT_ROOT / "build" / "hd_font" / "preview"
HD_PREFIX = "gcsd_hd_"  # Same as `HD_PREFIX` in mod/graphics/fonts/hd_fonts.c.
# Size ratio of the large image to the game one, as in mod/graphics/fonts/hd_fonts.c.
HD_FACTOR = 4
FULL_BYTE = 255  # Largest 8-bit channel value.
OPAQUE_SEARCH_ALPHA = 200  # Upscaled pixels at this alpha or more count as meant to be opaque.
GLYPH_ROWS = 7  # Glyph rows in a game font image.
# Largest glyph shifts that the coarse search tries, in game pixels: sideways, and up or down.
COARSE_RADIUS_X_PIXELS = 12
COARSE_RADIUS_Y_PIXELS = 8
COARSE_STEP = 2  # Step between the offsets of the coarse search, in large image pixels.
# Score lost per large image pixel of difference between the offsets of neighbor glyphs in a row.
# Scores are similarities between 0 and 1.
JUMP_PENALTY = 0.01
# Search radius around the coarse offsets, in steps of 1 large image pixel: up and down for the
# offset of a row, and sideways for the offset of each glyph.
REFINE_RADIUS = 2
DRIFT_WINDOW = 5  # Glyphs in the running median of the sideways offsets, centered on each glyph.
WEAK_MATCH_SCORE = 0.6  # Glyphs whose best score is lower are counted as weak matches.
PREVIEW_BACKGROUND = (90, 90, 90)


def read_game_font(game_dir, font_path):
    """`read_game_font` returns the font image `font_path` from the archives in `game_dir`.

    Result: the RGBA image of the first archive that holds `font_path` in any letter case. The
      script exits when no archive holds it.
    """
    for archive_path in ARCHIVE_PATHS:
        archive = Archive(game_dir / archive_path)
        for path, size, offset in archive.list_entries():
            if path.upper() == font_path.upper():
                image_bytes = archive.read_entry_data(size, offset)
                return Image.open(io.BytesIO(image_bytes)).convert("RGBA")
    sys.exit(f"{font_path} is not in the archives of {game_dir}")


def read_upscaled_font(path):
    """`read_upscaled_font` returns the upscaled font image at `path` as a float RGBA array.

    The values go from 0 to 255. The script exits when the image has no alpha channel, since the
    glyph search compares alpha.
    """
    upscaled = Image.open(path)
    if "A" not in upscaled.getbands():
        sys.exit(f"{path} has no alpha channel; upscale the 4x preview with its transparency")
    return np.asarray(upscaled.convert("RGBA")).astype(float)


def normalize_alpha(alpha):
    """`normalize_alpha` scales `alpha` from 0 to 255 to 0 to 1, with the opaque level as 1.

    The opaque level is the median alpha of the pixels at `OPAQUE_SEARCH_ALPHA` or more. Some
    upscales hold their opaque pixels at alpha 250 to 253, and the game picture behind the text
    would otherwise show through the letters.
    """
    opaque_alpha = np.median(alpha[alpha >= OPAQUE_SEARCH_ALPHA])
    return np.clip(alpha / opaque_alpha, 0, 1)


def resize_channel(channel, size):
    """`resize_channel` scales the float array `channel` to `size` with a Lanczos filter."""
    channel_image = Image.fromarray(channel.astype(np.float32), mode="F")
    return np.asarray(channel_image.resize(size, Image.LANCZOS))


def resize_premultiplied(color, alpha, size):
    """`resize_premultiplied` scales `color` and `alpha` to `size` with a Lanczos filter.

    The filter runs on the colors multiplied by alpha; otherwise, the colors of transparent
    pixels would bleed into the glyph edges.
    Result: an RGBA array with colors from 0 to 255 and alpha from 0 to 1. Fully transparent
      pixels are black.
    """
    channels = [color[..., index] * alpha for index in range(3)] + [alpha]
    resized = [resize_channel(channel, size) for channel in channels]

    # Lanczos can leave alpha below 0 or above 1. The alpha floor keeps the division by alpha
    # finite where no alpha is left.
    out_alpha = np.clip(resized[3], 0, 1)
    safe_alpha = np.maximum(out_alpha, 1 / FULL_BYTE)
    out_color = np.stack([np.clip(channel / safe_alpha, 0, FULL_BYTE)
                          for channel in resized[:3]], axis=-1)
    out_color[out_alpha <= 0] = 0
    return np.concatenate([out_color, out_alpha[..., None]], axis=-1)


def find_glyph_boxes(game_alpha):
    """`find_glyph_boxes` returns the glyph boxes of a game font image, as the game finds them.

    Like the game font constructor (0x430f50, docs/game/drawing.md, section "Fonts"), it splits
    the image into `GLYPH_ROWS` rows of equal height, and takes each run of columns that hold a
    pixel with nonzero `game_alpha` in a row as one glyph.
    Result: `(left, top, right, bottom)` tuples in game pixels, without the right column and the
      bottom row, row by row from the top and left to right.
    """
    height, width = game_alpha.shape
    row_height = height // GLYPH_ROWS
    boxes = []
    for row_index in range(GLYPH_ROWS):
        top = row_index * row_height
        is_used = (game_alpha[top:top + row_height] > 0).any(axis=0)
        column = 0
        while column < width:
            if not is_used[column]:
                column += 1
                continue
            start = column
            while column < width and is_used[column]:
                column += 1
            boxes.append((start, top, column, top + row_height))
    return boxes


def score_offsets(source_alpha, target, corner, offsets):
    """`score_offsets` scores how well the glyph alpha `target` matches `source_alpha` at offsets.

    Inputs: `corner` is the `(x, y)` top left corner of the glyph box in `source_alpha`, and each
      of `offsets` is a `(dx, dy)` shift of the box from there.
    Result: one score per offset, the cosine similarity of the two alpha boxes from 0 to 1, or 0
      when one box is empty.
    """
    height, width = target.shape
    target_norm = np.sqrt((target ** 2).sum())
    scores = np.zeros(len(offsets))
    for offset_index, (dx, dy) in enumerate(offsets):
        top = corner[1] + dy
        left = corner[0] + dx
        window = source_alpha[top:top + height, left:left + width]
        window_norm = np.sqrt((window ** 2).sum())
        if window_norm > 0 and target_norm > 0:
            scores[offset_index] = (window * target).sum() / (window_norm * target_norm)
    return scores


def make_offset_grid(radius_x, radius_y, step):
    """`make_offset_grid` returns the `(dx, dy)` shifts up to `radius_x` and `radius_y` on each
    side, `step` apart."""
    return [(dx, dy) for dy in range(-radius_y, radius_y + 1, step)
            for dx in range(-radius_x, radius_x + 1, step)]


def choose_row_offsets(score_table, offsets):
    """`choose_row_offsets` picks one of `offsets` for each glyph of a row.

    The pick has the highest total of glyph scores, less `JUMP_PENALTY` per pixel of difference
    between the offsets of neighbor glyphs. Neighbor glyphs move about together; without the
    penalty, a lone false match could pull a glyph away from its neighbors.
    Inputs: `score_table` holds the scores of each glyph for `offsets`, from left to right.
    """
    # The pick is found by dynamic programming over the glyphs, from left to right. `best` holds,
    # for each offset of the present glyph, the highest total of the picks that end there. For
    # each later glyph, `back_links` holds the index of the left neighbor offset in those picks.
    offset_array = np.asarray(offsets)
    jumps = np.abs(offset_array[:, None, :] - offset_array[None, :, :]).sum(axis=2)
    best = score_table[0].copy()
    back_links = []
    for scores in score_table[1:]:
        totals = best[:, None] - JUMP_PENALTY * jumps
        links = totals.argmax(axis=0)
        back_links.append(links)
        best = scores + totals[links, np.arange(len(offsets))]

    # The links lead from the best offset of the last glyph back to the first glyph.
    chosen = [int(best.argmax())]
    for links in reversed(back_links):
        chosen.append(int(links[chosen[-1]]))
    return [offsets[index] for index in reversed(chosen)]


def find_running_median(values, window):
    """`find_running_median` returns, for each of `values`, the median of the `window` values
    centered on it. Near the ends, the median takes only the values that exist."""
    half = window // 2
    medians = []
    for index in range(len(values)):
        window_start = max(0, index - half)
        window_values = values[window_start:index + half + 1]
        medians.append(float(np.median(window_values)))
    return medians


def align_glyphs(upscaled_rgba, game_font, large_size):
    """`align_glyphs` moves each glyph of `upscaled_rgba` into its game glyph box, at 4 times the
    size. A coarse search picks an offset per glyph, then all glyphs of a row share one vertical
    offset, and each glyph refines its sideways offset around the trend of its row.

    Inputs: `upscaled_rgba` is the upscaled RGBA array at `large_size`, 4 times the size of
      `game_font`, with alpha from 0 to 1.
    Result: the aligned array, transparent outside the boxes, and the count of weak matches.
    """
    # The padding lets the search windows reach past the image edges. Each glyph is compared
    # with the game glyph alpha, scaled to the large size.
    radius_x = COARSE_RADIUS_X_PIXELS * HD_FACTOR
    radius_y = COARSE_RADIUS_Y_PIXELS * HD_FACTOR
    margin = max(radius_x, radius_y) + REFINE_RADIUS
    padded = np.pad(upscaled_rgba, ((margin, margin), (margin, margin), (0, 0)))
    padded_alpha = padded[..., 3]
    game_alpha_image = game_font.getchannel("A")
    target_alpha = np.asarray(game_alpha_image.resize(large_size, Image.BILINEAR)) / FULL_BYTE
    coarse_offsets = make_offset_grid(radius_x, radius_y, COARSE_STEP)

    # Boxes at 4 times the size, grouped by their top row.
    rows = {}
    for box in find_glyph_boxes(np.asarray(game_alpha_image)):
        rows.setdefault(box[1], []).append(tuple(HD_FACTOR * value for value in box))

    # The coarse search picks the shift of each glyph together with its row. The running median
    # of the sideways picks follows the drift along the row, without the lone outlier picks.
    aligned = np.zeros_like(upscaled_rgba)
    weak_count = 0
    for boxes in rows.values():
        glyphs = [(target_alpha[y0:y1, x0:x1], (x0 + margin, y0 + margin))
                  for x0, y0, x1, y1 in boxes]
        score_table = [score_offsets(padded_alpha, target, corner, coarse_offsets)
                       for target, corner in glyphs]
        chosen = choose_row_offsets(score_table, coarse_offsets)
        drift_xs = [int(round(dx)) for dx in
                    find_running_median([offset[0] for offset in chosen], DRIFT_WINDOW)]

        # The row takes the vertical offset near the median pick with the highest total score.
        # Thin letters match about as well one game pixel higher or lower, and a vertical offset
        # per glyph would make the letters of a line bob up and down.
        chosen_dy_median = np.median([offset[1] for offset in chosen])
        median_dy = int(round(chosen_dy_median))
        row_dys = range(median_dy - REFINE_RADIUS, median_dy + REFINE_RADIUS + 1)
        row_totals = [sum(score_offsets(padded_alpha, target, corner, [(drift_x, dy)])[0]
                          for (target, corner), drift_x in zip(glyphs, drift_xs))
                      for dy in row_dys]
        row_dy = row_dys[int(np.argmax(row_totals))]

        # The fine search around the drift finds the sideways offset to copy each glyph from.
        for (x0, y0, x1, y1), (target, corner), drift_x in zip(boxes, glyphs, drift_xs):
            nearby_offsets = [(drift_x + dx, row_dy)
                              for dx in range(-REFINE_RADIUS, REFINE_RADIUS + 1)]
            scores = score_offsets(padded_alpha, target, corner, nearby_offsets)
            dx, dy = nearby_offsets[int(scores.argmax())]
            weak_count += scores.max() < WEAK_MATCH_SCORE
            aligned[y0:y1, x0:x1] = padded[y0 + margin + dy:y1 + margin + dy,
                                           x0 + margin + dx:x1 + margin + dx]
    return aligned, weak_count


def write_preview(large_image, font_path):
    """`write_preview` writes the image `large_image` over a grey background as a PNG file named after
    `font_path` in `PREVIEW_DIR`, and returns its path."""
    PREVIEW_DIR.mkdir(parents=True, exist_ok=True)
    preview = Image.new("RGBA", large_image.size, PREVIEW_BACKGROUND + (FULL_BYTE,))
    preview.alpha_composite(large_image)
    path = PREVIEW_DIR / (font_path.replace("/", "_") + ".png")
    preview.convert("RGB").save(path)
    return path


def main(argv):
    """`main` makes the large image of the game font `argv[1]` from the upscaled image `argv[2]`,
    and writes it with its preview."""
    if len(argv) < 3:
        sys.exit("usage: make_hd_font.py GAME_FONT_PATH UPSCALED_IMAGE [game folder]\n"
                 "  GAME_FONT_PATH: for example gfx/font/font_mui_white.tga")
    font_path = argv[1].replace("\\", "/").lower()
    game_dir = Path(argv[3]) if len(argv) > 3 else DEFAULT_GAME_DIR
    game_font = read_game_font(game_dir, font_path)
    upscaled = read_upscaled_font(argv[2])

    # Scale the upscaled image to 4 times the game font, align its glyphs, and convert alpha
    # back to 0 to 255.
    alpha = normalize_alpha(upscaled[..., 3])
    large_size = (HD_FACTOR * game_font.width, HD_FACTOR * game_font.height)
    resized = resize_premultiplied(upscaled[..., :3], alpha, large_size)
    aligned, weak_count = align_glyphs(resized, game_font, large_size)
    rgba = np.concatenate([aligned[..., :3], aligned[..., 3:] * FULL_BYTE], axis=-1)
    large_image = Image.fromarray(np.round(rgba).astype(np.uint8), mode="RGBA")

    # The large image goes next to where the game font would be as a loose file, with
    # `HD_PREFIX` before its file name.
    folder, _, file_name = font_path.rpartition("/")
    output_path = OUTPUT_DIR / folder / (HD_PREFIX + file_name)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    large_image.save(output_path, format="TGA")
    preview_path = write_preview(large_image, font_path)
    print(f"wrote {output_path.relative_to(PROJECT_ROOT)} ({large_image.size[0]}x"
          f"{large_image.size[1]}) and {preview_path.relative_to(PROJECT_ROOT)}; "
          f"{weak_count} glyphs match the game font weakly")


if __name__ == "__main__":
    main(sys.argv)
