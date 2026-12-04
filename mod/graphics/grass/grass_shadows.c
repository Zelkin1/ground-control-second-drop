// Grass shadows: the unit shadows darken the grass tufts (grass.c). A hook of the shadow part
// draw records the map outline of each shadow polygon that the game draws. The grass pass cuts
// the ground line of each tuft where it crosses the outlines of the polygons that reach the grass
// block being filled, and shades the pieces inside them.
//
// Each model draws its shadow mesh right after itself, in the model pass of the scene draw that
// comes after the grass. The grass therefore tests the polygons of the last frame, and the shadow
// of a moving unit lags it by one frame. Called dropships draw their shadows through the same
// function. Addresses are code addresses in gc.exe, and the other hexadecimal numbers are byte
// offsets in game objects. The formats are in docs/game/drawing.md, section "Models".

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "mod.h"
#include "game_object.h"
#include "grass_shadows.h"

// The shadow part draw (0x450550, thiscall: part; view, shadow, height offset; `ret 0xc`) moves
// each vertex of the shadow mesh to the world with the model matrix of the view, then lays it on
// the ground. A part holds an array of polygons, and each polygon a list of corners that index
// the vertices of the shadow mesh.
#define DRAW_SHADOW_PART_ADDRESS 0x450550
#define DRAW_SHADOW_PART_STOLEN_BYTES 7
#define VIEW_MODEL_MATRIX 0x4b4               // 4x4 floats, row vector times matrix
#define SHADOW_VERTICES 0x24                  // pointer to the vertices of the shadow mesh
#define SHADOW_VERTEX_BYTES 12                // floats: x, height, y
#define PART_POLYGON_COUNT 0x10               // int
#define PART_POLYGONS 0x18                    // pointer to the polygon array
#define POLYGON_BYTES 8
#define POLYGON_CORNERS 0                     // pointer to the corner list
#define POLYGON_CORNER_COUNT 6                // byte
#define CORNER_BYTES 8
#define CORNER_VERTEX_INDEX 0                 // 16-bit index into the shadow mesh vertices
#define MIN_POLYGON_CORNERS 3                 // fewest corners of a polygon with an area

// Most polygons and corners of one frame. On W_MISSION8, a frame drew 127 to 721 shadow polygons
// of about 0.7 m. The polygons past the limits are left out, and the grass under them stays lit.
#define MAX_SHADOW_POLYGONS 8192
#define MAX_SHADOW_CORNERS 32768
// Most outline crossings on the ground line of one tuft. The crossings past the limit are left
// out, and the piece around a missing crossing takes the shade at its middle.
#define MAX_SHADOW_CROSSINGS 64
// Smallest cross product of the ground line and a polygon edge that counts as a crossing. Below
// it, the two are almost parallel, and the division would give a far-off or infinite share.
#define MIN_CROSSING_DENOMINATOR 1e-9f
// Shortest piece of a ground line, as a share of its length, that gets a shade of its own.
// Touching polygons cross the line twice at one place, and the empty piece between the two
// crossings has no clear shade.
#define MIN_SPAN_SHARE 1e-4f

// Shadow bins: a grid of 32 m squares from the map origin, one per grass block (`BLOCK_METERS` in
// grass.c). Each bin lists the tested polygons whose bounding box can overlap its block. 256 bins
// per side cover 8192 m, more than the 6400 m of a 512-cell map; the blocks outside the grid test
// every polygon.
#define SHADOW_BIN_METERS 32.0f
#define SHADOW_BIN_GRID_SIDE 256
#define SHADOW_BIN_COUNT (SHADOW_BIN_GRID_SIDE * SHADOW_BIN_GRID_SIDE)
// Most bin entries of one frame. A polygon smaller than a bin enters 4 to 9 bins, and past the
// limit, `pick_block_shadows` tests every polygon of the frame.
#define MAX_BIN_ENTRIES 65536
#define NO_BIN_ENTRY (-1)                     // end of a bin list

// A position on the map, in meters.
typedef struct {
    float x;
    float y;
} ShadowPoint;

// A shadow polygon on the map: its corners in the frame corner array, and its bounding box.
struct ShadowPolygon {
    int first_corner_index;
    int corner_count;
    float min_x;
    float min_y;
    float max_x;
    float max_y;
};

// The shadow polygons of one frame. The corners of each polygon follow one another in `corners`.
typedef struct {
    ShadowPolygon polygons[MAX_SHADOW_POLYGONS];
    ShadowPoint corners[MAX_SHADOW_CORNERS];
    int polygon_count;
    int corner_count;
} ShadowFrame;

typedef void(THISCALL *DrawShadowPartFunction)(void *part, void *view, void *shadow,
                                               float height_offset);

static DrawShadowPartFunction original_draw_shadow_part;
// The hook records the current frame into `recorded_frame`, while the grass tests
// `tested_frame`, the frame before; `start_shadow_frame` swaps the two.
static ShadowFrame shadow_frames[2];
static ShadowFrame *recorded_frame = &shadow_frames[0];
static ShadowFrame *tested_frame = &shadow_frames[1];

// One polygon in a bin list. The lists are linked through `bin_entries`.
typedef struct {
    int polygon_index;                        // in `tested_frame->polygons`
    int next_entry_index;                     // in `bin_entries`, or `NO_BIN_ENTRY`
} BinEntry;

// The bins are stored row by row, at `bin_y * SHADOW_BIN_GRID_SIDE + bin_x`.
static BinEntry bin_entries[MAX_BIN_ENTRIES];
static int bin_first_entry_indexes[SHADOW_BIN_COUNT];  // first entry index of each bin list
// A bin whose frame number differs from `bin_frame_number` is empty. Without the numbers, all
// bins would have to be cleared at each frame.
static uint32_t bin_frame_numbers[SHADOW_BIN_COUNT];
static uint32_t bin_frame_number;
static bool is_bin_overflow;                  // true when the bin entries ran out in this frame


// `move_to_world` returns the map position of the shadow mesh vertex `vertex` (x, height, y),
// moved with the model matrix `matrix`. It leaves out the height, which the game replaces with
// the ground height.
static ShadowPoint move_to_world(const float *matrix, const float *vertex) {
    // The matrix holds 4 rows of 4 floats, row by row, and row 3 is the translation. Columns 0
    // and 2 give the world x and the world y (the map axes); column 1 gives the height.
    ShadowPoint point = {
        .x = vertex[0] * matrix[0] + vertex[1] * matrix[4] + vertex[2] * matrix[8] + matrix[12],
        .y = vertex[0] * matrix[2] + vertex[1] * matrix[6] + vertex[2] * matrix[10] +
             matrix[14],
    };
    return point;
}


// `record_polygon` adds the shadow polygon `polygon` of a part to `recorded_frame`, with its
// corners moved to the map by `matrix`. `vertices` is the vertex array of the shadow mesh.
static void record_polygon(const float *matrix, const uint8_t *vertices,
                           const uint8_t *polygon) {
    // A polygon with fewer than `MIN_POLYGON_CORNERS` corners covers no ground, and a polygon
    // that does not fit in the frame arrays is left out.
    const uint8_t *corners = read_pointer(polygon, POLYGON_CORNERS);
    int corner_count = read_byte(polygon, POLYGON_CORNER_COUNT);
    ShadowFrame *frame = recorded_frame;
    bool is_full = frame->polygon_count == MAX_SHADOW_POLYGONS ||
                   frame->corner_count + corner_count > MAX_SHADOW_CORNERS;
    if (!corners || corner_count < MIN_POLYGON_CORNERS || is_full)
        return;

    // The corners go to the end of the frame corner array, and the bounding box grows with them.
    ShadowPolygon *shadow = &frame->polygons[frame->polygon_count];
    shadow->first_corner_index = frame->corner_count;
    shadow->corner_count = corner_count;
    shadow->min_x = INFINITY;
    shadow->min_y = INFINITY;
    shadow->max_x = -INFINITY;
    shadow->max_y = -INFINITY;
    for (int corner_index = 0; corner_index < corner_count; corner_index++) {
        int vertex_index = read_u16(corners, corner_index * CORNER_BYTES + CORNER_VERTEX_INDEX);
        const float *vertex = get_field_address(vertices, vertex_index * SHADOW_VERTEX_BYTES);
        ShadowPoint point = move_to_world(matrix, vertex);
        frame->corners[frame->corner_count + corner_index] = point;
        shadow->min_x = fminf(shadow->min_x, point.x);
        shadow->min_y = fminf(shadow->min_y, point.y);
        shadow->max_x = fmaxf(shadow->max_x, point.x);
        shadow->max_y = fmaxf(shadow->max_y, point.y);
    }
    frame->corner_count += corner_count;
    frame->polygon_count++;
}


// `record_part` records each polygon of the shadow part `part`, with the vertices of `shadow` and
// the model matrix of `view`.
static void record_part(const void *view, const void *shadow, const void *part) {
    const float *matrix = get_field_address(view, VIEW_MODEL_MATRIX);
    const uint8_t *vertices = read_pointer(shadow, SHADOW_VERTICES);
    const uint8_t *polygons = read_pointer(part, PART_POLYGONS);
    int polygon_count = read_int(part, PART_POLYGON_COUNT);
    for (int polygon_index = 0; vertices && polygons && polygon_index < polygon_count;
         polygon_index++)
        record_polygon(matrix, vertices, &polygons[polygon_index * POLYGON_BYTES]);
}


// `hook_draw_shadow_part` records the polygons of the shadow part, then lets the game draw it.
static void THISCALL hook_draw_shadow_part(void *part, void *view, void *shadow,
                                           float height_offset) {
    record_part(view, shadow, part);
    original_draw_shadow_part(part, view, shadow, height_offset);
}


// `install_shadow_capture_hook` hooks the shadow part draw with `install_hook`. Without the hook,
// no shadow polygons are recorded, and the grass stays lit in unit shadows.
void install_shadow_capture_hook(InstallHookFunction install_hook) {
    original_draw_shadow_part = install_hook(DRAW_SHADOW_PART_ADDRESS,
                                             DRAW_SHADOW_PART_STOLEN_BYTES,
                                             (const void *)hook_draw_shadow_part);
    if (!original_draw_shadow_part)
        write_log("hook of the shadow draw failed: grass ignores unit shadows");
}


// `find_bin_coordinate` returns the bin column or row that holds the map coordinate `position`,
// held between -1 and `SHADOW_BIN_GRID_SIDE`, one past each grid edge.
static int find_bin_coordinate(float position) {
    // The limits apply before the cast; a far-off float would overflow the `int`.
    float bin = floorf(position / SHADOW_BIN_METERS);
    return (int)fminf(fmaxf(bin, -1), SHADOW_BIN_GRID_SIDE);
}


// `add_bin_entry` puts the tested polygon `polygon_index` at the front of the list of the bin
// `bin_index`, in the next free entry, and counts the entry in `*entry_count`. A bin from an
// earlier frame starts an empty list first.
static void add_bin_entry(int bin_index, int polygon_index, int *entry_count) {
    if (bin_frame_numbers[bin_index] != bin_frame_number) {
        bin_frame_numbers[bin_index] = bin_frame_number;
        bin_first_entry_indexes[bin_index] = NO_BIN_ENTRY;
    }
    bin_entries[*entry_count] = (BinEntry){
        .polygon_index = polygon_index,
        .next_entry_index = bin_first_entry_indexes[bin_index],
    };
    bin_first_entry_indexes[bin_index] = *entry_count;
    (*entry_count)++;
}


// `sort_shadows_into_bins` lists each tested polygon in the bins of the grass blocks that its
// bounding box can overlap. It empties all bins at once by starting a new bin frame number, and
// sets `is_bin_overflow` when the entries run out.
static void sort_shadows_into_bins(void) {
    bin_frame_number++;
    is_bin_overflow = false;
    int entry_count = 0;
    // Each polygon goes to the front of its bin lists, from the last polygon to the first. The
    // lists then hold the polygons in frame order, as the full scan does; with another order, a
    // block with more than `MAX_BLOCK_SHADOWS` polygons would keep other ones.
    for (int polygon_index = tested_frame->polygon_count - 1; polygon_index >= 0;
         polygon_index--) {
        const ShadowPolygon *polygon = &tested_frame->polygons[polygon_index];
        // The bin before the box start also gets the polygon. A box that starts exactly at a bin
        // edge touches the block below that edge, and `is_box_apart` counts the touch as an
        // overlap.
        int first_x = find_bin_coordinate(polygon->min_x) - 1;
        int first_y = find_bin_coordinate(polygon->min_y) - 1;
        int last_x = find_bin_coordinate(polygon->max_x);
        int last_y = find_bin_coordinate(polygon->max_y);
        first_x = first_x < 0 ? 0 : first_x;
        first_y = first_y < 0 ? 0 : first_y;
        last_x = last_x >= SHADOW_BIN_GRID_SIDE ? SHADOW_BIN_GRID_SIDE - 1 : last_x;
        last_y = last_y >= SHADOW_BIN_GRID_SIDE ? SHADOW_BIN_GRID_SIDE - 1 : last_y;
        for (int bin_y = first_y; bin_y <= last_y; bin_y++) {
            for (int bin_x = first_x; bin_x <= last_x; bin_x++) {
                if (entry_count == MAX_BIN_ENTRIES) {
                    is_bin_overflow = true;
                    return;
                }
                add_bin_entry(bin_y * SHADOW_BIN_GRID_SIDE + bin_x, polygon_index, &entry_count);
            }
        }
    }
}


// `start_shadow_frame` makes the frame recorded so far the tested one, empties the other frame
// for the shadows of the new frame, and sorts the tested polygons into the block bins.
void start_shadow_frame(void) {
    ShadowFrame *finished_frame = recorded_frame;
    recorded_frame = tested_frame;
    tested_frame = finished_frame;
    recorded_frame->polygon_count = 0;
    recorded_frame->corner_count = 0;
    sort_shadows_into_bins();
}


// `is_box_apart` returns true when the bounding box of `polygon` does not overlap the box from
// (`min_x`, `min_y`) to (`max_x`, `max_y`).
static bool is_box_apart(const ShadowPolygon *polygon, float min_x, float min_y, float max_x,
                         float max_y) {
    bool is_apart_x = polygon->max_x < min_x || polygon->min_x > max_x;
    bool is_apart_y = polygon->max_y < min_y || polygon->min_y > max_y;
    return is_apart_x || is_apart_y;
}


// `add_block_shadow` adds `polygon` to `shadows` when its bounding box overlaps the square block
// with the lowest corner (`block_min_x`, `block_min_y`) and side `block_side`, and the list has
// room.
static void add_block_shadow(BlockShadows *shadows, const ShadowPolygon *polygon,
                             float block_min_x, float block_min_y, float block_side) {
    float block_max_x = block_min_x + block_side;
    float block_max_y = block_min_y + block_side;
    bool is_apart = is_box_apart(polygon, block_min_x, block_min_y, block_max_x, block_max_y);
    if (is_apart || shadows->polygon_count == MAX_BLOCK_SHADOWS)
        return;
    shadows->polygons[shadows->polygon_count] = polygon;
    shadows->polygon_count++;
}


// `find_block_bin` returns the index of the bin that matches the block with the lowest corner
// (`block_min_x`, `block_min_y`) and side `block_side`, or -1 when the block needs the full scan:
// it is not one bin square or lies outside the grid, or the bin entries ran out in this frame.
static int find_block_bin(float block_min_x, float block_min_y, float block_side) {
    // The divisions by 32 are exact, and a block on the bin grid gives whole numbers.
    float bin_x = block_min_x / SHADOW_BIN_METERS;
    float bin_y = block_min_y / SHADOW_BIN_METERS;
    bool is_bin_block = block_side == SHADOW_BIN_METERS && bin_x == floorf(bin_x) &&
                        bin_y == floorf(bin_y);
    bool is_in_grid = bin_x >= 0 && bin_y >= 0 && bin_x < SHADOW_BIN_GRID_SIDE &&
                      bin_y < SHADOW_BIN_GRID_SIDE;
    if (!is_bin_block || !is_in_grid || is_bin_overflow)
        return -1;
    return (int)bin_y * SHADOW_BIN_GRID_SIDE + (int)bin_x;
}


// `pick_block_shadows` fills `shadows` with the tested polygons whose bounding box overlaps the
// square grass block with the lowest corner (`block_min_x`, `block_min_y`) and side `block_side`.
// It tests the polygons in the block bin, or all polygons of the frame when the block has none.
// Each grass build job passes its own list; jobs that run at once would overwrite a shared one.
void pick_block_shadows(BlockShadows *shadows, float block_min_x, float block_min_y,
                        float block_side) {
    shadows->polygon_count = 0;
    int bin_index = find_block_bin(block_min_x, block_min_y, block_side);
    if (bin_index < 0) {
        for (int polygon_index = 0; polygon_index < tested_frame->polygon_count;
             polygon_index++) {
            add_block_shadow(shadows, &tested_frame->polygons[polygon_index], block_min_x,
                             block_min_y, block_side);
        }
        return;
    }

    // A bin without a polygon in this frame still holds the list of an earlier frame.
    if (bin_frame_numbers[bin_index] != bin_frame_number)
        return;
    for (int entry_index = bin_first_entry_indexes[bin_index]; entry_index != NO_BIN_ENTRY;
         entry_index = bin_entries[entry_index].next_entry_index) {
        int polygon_index = bin_entries[entry_index].polygon_index;
        add_block_shadow(shadows, &tested_frame->polygons[polygon_index], block_min_x,
                         block_min_y, block_side);
    }
}


// `is_in_polygon` returns true when the map position (`x`, `y`) lies inside the tested polygon
// `polygon`. The bounding box test skips the corner loop for most positions.
static bool is_in_polygon(const ShadowPolygon *polygon, float x, float y) {
    bool is_outside_box = x < polygon->min_x || x > polygon->max_x || y < polygon->min_y ||
                          y > polygon->max_y;
    if (is_outside_box)
        return false;

    // A position lies inside when a ray from it toward larger x crosses the outline an odd
    // number of times. The test holds for convex and concave polygons.
    const ShadowPoint *corners = &tested_frame->corners[polygon->first_corner_index];
    bool is_inside = false;
    int previous_index = polygon->corner_count - 1;
    for (int corner_index = 0; corner_index < polygon->corner_count; corner_index++) {
        ShadowPoint start = corners[previous_index];
        ShadowPoint end = corners[corner_index];
        previous_index = corner_index;
        if ((start.y > y) == (end.y > y))
            continue;
        float crossing_x = start.x + (y - start.y) * (end.x - start.x) / (end.y - start.y);
        if (x < crossing_x)
            is_inside = !is_inside;
    }
    return is_inside;
}


// `is_in_unit_shadow` returns true when the map position (`x`, `y`) lies inside one of the
// polygons in `shadows`, the list that `pick_block_shadows` filled for the grass block.
bool is_in_unit_shadow(const BlockShadows *shadows, float x, float y) {
    for (int shadow_index = 0; shadow_index < shadows->polygon_count; shadow_index++) {
        if (is_in_polygon(shadows->polygons[shadow_index], x, y))
            return true;
    }
    return false;
}


// `add_polygon_crossings` finds where the segment from `start` to `start + direction` crosses
// the outline of `polygon`, and appends each crossing to `shares` (holding `share_count` so far)
// as a share of the segment. It returns the new count, at most `MAX_SHADOW_CROSSINGS`.
static int add_polygon_crossings(const ShadowPolygon *polygon, ShadowPoint start,
                                 ShadowPoint direction, float *shares, int share_count) {
    const ShadowPoint *corners = &tested_frame->corners[polygon->first_corner_index];
    int previous_index = polygon->corner_count - 1;
    for (int corner_index = 0; corner_index < polygon->corner_count; corner_index++) {
        ShadowPoint edge_start = corners[previous_index];
        ShadowPoint edge_end = corners[corner_index];
        previous_index = corner_index;
        if (share_count == MAX_SHADOW_CROSSINGS)
            return share_count;

        // The segment point `start + share * direction` meets the edge point
        // `edge_start + edge_share * edge`. Both shares follow from 2D cross products, divided by
        // the cross product of `direction` and the edge, which is near 0 when they are parallel.
        float edge_x = edge_end.x - edge_start.x;
        float edge_y = edge_end.y - edge_start.y;
        float denominator = direction.x * edge_y - direction.y * edge_x;
        if (fabsf(denominator) < MIN_CROSSING_DENOMINATOR)
            continue;
        float offset_x = edge_start.x - start.x;
        float offset_y = edge_start.y - start.y;
        float share = (offset_x * edge_y - offset_y * edge_x) / denominator;
        float edge_share = (offset_x * direction.y - offset_y * direction.x) / denominator;

        // Each edge holds its start corner but not its end corner. Otherwise, a crossing at a
        // corner would count once for each of the two edges that meet there.
        bool is_on_segment = share > 0 && share < 1;
        bool is_on_edge = edge_share >= 0 && edge_share < 1;
        if (is_on_segment && is_on_edge) {
            shares[share_count] = share;
            share_count++;
        }
    }
    return share_count;
}


// `compare_shares` orders two segment shares for `qsort`, smallest first. It returns -1, 0, or
// 1 from two comparisons; a float difference cast to `int` would round small gaps to 0.
static int compare_shares(const void *first, const void *second) {
    float first_share = *(const float *)first;
    float second_share = *(const float *)second;
    return (first_share > second_share) - (first_share < second_share);
}


// `split_by_unit_shadow` cuts the ground segment from (`start_x`, `start_y`) to (`end_x`,
// `end_y`) where it crosses the outlines of the polygons in `shadows`. It fills `spans` with the
// lit and shaded pieces as shares of the segment, and returns the span count (at least 1).
//
//   start                                      end
//     *------------+===============+-----------*
//     0     lit   0.33   shaded   0.83   lit   1
//
int split_by_unit_shadow(const BlockShadows *shadows, float start_x, float start_y, float end_x,
                         float end_y, ShadowSpan *spans) {
    // The segment as a start point and a direction, and its bounding box.
    ShadowPoint start = {
        .x = start_x,
        .y = start_y,
    };
    ShadowPoint direction = {
        .x = end_x - start_x,
        .y = end_y - start_y,
    };
    float min_x = fminf(start_x, end_x);
    float max_x = fmaxf(start_x, end_x);
    float min_y = fminf(start_y, end_y);
    float max_y = fmaxf(start_y, end_y);

    // The crossings with the outlines of the nearby polygons go to `shares` from index 1. Index 0
    // and the index after the last crossing are kept for the segment ends, 0 and 1.
    float shares[MAX_SHADOW_CROSSINGS + 2];
    int crossing_count = 0;
    for (int shadow_index = 0; shadow_index < shadows->polygon_count; shadow_index++) {
        const ShadowPolygon *polygon = shadows->polygons[shadow_index];
        if (is_box_apart(polygon, min_x, min_y, max_x, max_y))
            continue;
        crossing_count = add_polygon_crossings(polygon, start, direction, &shares[1],
                                               crossing_count);
    }

    // Without crossings, the whole segment lies inside or outside the shadows.
    spans[0] = (ShadowSpan){
        .start_share = 0,
        .end_share = 1,
        .is_shaded = false,
    };
    if (crossing_count == 0) {
        spans[0].is_shaded = is_in_unit_shadow(shadows, start_x + 0.5f * direction.x,
                                               start_y + 0.5f * direction.y);
        return 1;
    }

    // Each piece between two crossings lies wholly inside or outside the shadows, and the test
    // at its middle holds for all of it. The loop joins neighbor pieces with the same shade into
    // one span. The game draws the shadow polygons with hard edges, and the spans match them.
    qsort(&shares[1], (size_t)crossing_count, sizeof shares[0], compare_shares);
    shares[0] = 0;
    shares[crossing_count + 1] = 1;
    int span_count = 0;
    for (int share_index = 0; share_index <= crossing_count; share_index++) {
        float piece_start = shares[share_index];
        float piece_end = shares[share_index + 1];
        if (piece_end - piece_start < MIN_SPAN_SHARE)
            continue;
        float middle = 0.5f * (piece_start + piece_end);
        bool is_shaded = is_in_unit_shadow(shadows, start_x + middle * direction.x,
                                           start_y + middle * direction.y);
        bool is_same_shade = span_count > 0 && spans[span_count - 1].is_shaded == is_shaded;
        // When `spans` is full, the remaining pieces join the last span and take its shade.
        if (is_same_shade || span_count == MAX_SHADOW_SPANS) {
            spans[span_count - 1].end_share = piece_end;
            continue;
        }
        // The first span starts at 0, each later span starts where the span before it ends, and
        // the last span ends at 1. Otherwise, a short piece skipped at either end or between two
        // spans would leave that part of the tuft undrawn.
        spans[span_count] = (ShadowSpan){
            .start_share = span_count == 0 ? 0 : spans[span_count - 1].end_share,
            .end_share = piece_end,
            .is_shaded = is_shaded,
        };
        span_count++;
    }
    spans[span_count - 1].end_share = 1;
    return span_count;
}
