// Tree removal setting (`remove_map_trees`): at map load, the earth tree props are removed, with
// their models and collision. Alien plants, bushes, and `G_TREE_` props keep their models, but
// lose their collision. The `.SLP` grids already hold blocking cells under most of these plants
// (docs/game/drawing.md, "Tree cells in the grid"). The cells under all of them are freed too.

#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "mod.h"
#include "gameplay.h"
#include "gc_application.h"
#include "gc_props.h"
#include "pathfinding.h"

#define PROP_NAME_SIZE 64        // buffer size of an upper-case prop name, longer names cut

// Half width of the square that the grid blocks around a plant with the collision type `None`.
// The default covers the 2 x 2 cells of 6.25 m measured under `D_tree_07`, `D_tree_08`, and
// other trees in the 57 mission grids. `WIDE_TREE_SQUARES` lists the wider squares.
#define DEFAULT_SQUARE_HALF_WIDTH_METERS 6.25f

// Upper-case model name and square half width of a `None` plant with a wider blocked square.
typedef struct {
    const char *upper_name;
    float half_width_meters;
} TreeSquare;

// Half widths of the wider blocked squares, measured in the 57 mission grids.
static const TreeSquare WIDE_TREE_SQUARES[] = {
    {
        .upper_name = "D_TREE_2",
        .half_width_meters = 9.375f,
    },
    {
        .upper_name = "D_ALIEN_PLANT_02",
        .half_width_meters = 12.5f,
    },
    {
        .upper_name = "D_TREE_12",
        .half_width_meters = 25.0f,
    },
    {
        .upper_name = "D_TREE_13",
        .half_width_meters = 25.0f,
    },
};

// Treatment of a prop: kept as it is, removed (earth trees), or kept without collision.
typedef enum {
    PROP_KIND_OTHER,
    PROP_KIND_TREE,
    PROP_KIND_KEPT_PLANT,
} PropKind;

typedef bool (*LoadPropListFunction)(const GameString *file_name);
typedef void (*GameDeleteFunction)(void *object);

// The hook reads `remove_map_trees` from the mod config at each call.
static const ModConfig *removal_config;
static LoadPropListFunction original_load_prop_list;


// `copy_upper_name` copies the model name of a prop record in upper case into `upper_name`, a
// buffer of `PROP_NAME_SIZE` bytes. Prop lists write model names in mixed case (`D_tree_03`).
static void copy_upper_name(const void *record, char *upper_name) {
    const GameString *name = gc_get_field_address(record, PROP_NAME);
    const char *text = name->text ? name->text : "";
    size_t length = 0;
    for (; text[length] && length < PROP_NAME_SIZE - 1; length++)
        upper_name[length] = (char)toupper((unsigned char)text[length]);
    upper_name[length] = '\0';
}


// `classify_prop` picks the treatment of a prop from its upper-case model name. Names with
// `TREE`, `BUSH`, or `ALIEN_PLANT` are plants, except street lights (`STREET`).
static PropKind classify_prop(const char *upper_name) {
    bool is_tree = strstr(upper_name, "TREE") != NULL;
    bool is_bush = strstr(upper_name, "BUSH") != NULL;
    bool is_alien_plant = strstr(upper_name, "ALIEN_PLANT") != NULL;
    bool is_plant = is_tree || is_bush || is_alien_plant;
    if (!is_plant || strstr(upper_name, "STREET"))
        return PROP_KIND_OTHER;

    bool is_grass_tree = strncmp(upper_name, "G_TREE_", strlen("G_TREE_")) == 0;
    bool is_alien = is_alien_plant || strstr(upper_name, "ALIEN");
    bool is_kept = is_grass_tree || is_alien || is_bush;
    return is_kept ? PROP_KIND_KEPT_PLANT : PROP_KIND_TREE;
}


// `find_square_half_width` returns the half width of the cell square that the grid blocks
// around a `None` plant with the upper-case model name `upper_name`.
static float find_square_half_width(const char *upper_name) {
    int square_count = sizeof WIDE_TREE_SQUARES / sizeof WIDE_TREE_SQUARES[0];
    for (int square_index = 0; square_index < square_count; square_index++) {
        const TreeSquare *square = &WIDE_TREE_SQUARES[square_index];
        if (strcmp(square->upper_name, upper_name) == 0)
            return square->half_width_meters;
    }
    return DEFAULT_SQUARE_HALF_WIDTH_METERS;
}


// `get_blocking_rect` returns the map rectangle that the grid blocks under a plant prop: its
// collision box or circle, or the measured square of a `None` plant.
static MapRect get_blocking_rect(const void *record, const char *upper_name) {
    V2 position = v2(gc_read_float(record, PROP_X), gc_read_float(record, PROP_Y));
    int collision_type = gc_read_int(record, PROP_COLLISION_TYPE);
    V2 half_size;
    // The rectangle ignores the prop rotation, like the collision box that the server builds
    // for a `Box` prop (0x4ffc20).
    if (collision_type == PROP_COLLISION_BOX) {
        half_size = v2(gc_read_float(record, PROP_BOX_SIZE_X) / 2,
                       gc_read_float(record, PROP_BOX_SIZE_Y) / 2);
    } else if (collision_type == PROP_COLLISION_SINGLE) {
        float radius = gc_read_float(record, PROP_RADIUS);
        half_size = v2(radius, radius);
    } else {
        float half_width = find_square_half_width(upper_name);
        half_size = v2(half_width, half_width);
    }
    return (MapRect){
        .min_corner = sub(position, half_size),
        .max_corner = add(position, half_size),
    };
}


// `delete_prop_node` unlinks a node from the game prop list, and frees the node and its record.
// The list cursor (0x72b494) can keep the address of the freed node. Each walk of the list sets
// the cursor first.
static void delete_prop_node(void *node) {
    void *next = gc_read_pointer(node, PROP_NODE_NEXT);
    void *previous = gc_read_pointer(node, PROP_NODE_PREVIOUS);
    if (previous)
        gc_write_pointer(previous, PROP_NODE_NEXT, next);
    else
        gc_write_pointer((void *)PROP_LIST_HEAD_ADDRESS, 0, next);
    if (next)
        gc_write_pointer(next, PROP_NODE_PREVIOUS, previous);
    else
        gc_write_pointer((void *)PROP_LIST_TAIL_ADDRESS, 0, previous);
    int prop_count = gc_read_int((const void *)PROP_LIST_COUNT_ADDRESS, 0);
    gc_write_int((void *)PROP_LIST_COUNT_ADDRESS, 0, prop_count - 1);

    // The frees match those of the world unload (0x4e5800): the name string, the record, and
    // the node.
    void *record = gc_read_pointer(node, PROP_NODE_RECORD);
    GameDeleteFunction game_delete = (GameDeleteFunction)GAME_DELETE_ADDRESS;
    gc_free_game_string(gc_get_field_address(record, PROP_NAME));
    game_delete(record);
    game_delete(node);
}


// `remove_map_trees` removes the earth trees from the loaded prop list, and turns off the
// collision of the other plants. It then frees the grid cells under all of these plants. It also
// counts the plant models, for the model mix of the procedural trees.
static void remove_map_trees(void) {
    int prop_count = gc_read_int((const void *)PROP_LIST_COUNT_ADDRESS, 0);
    MapRect *blocking_rects = malloc((size_t)prop_count * sizeof *blocking_rects);
    int rect_count = 0;
    int removed_count = 0;
    int kept_count = 0;
    procedural_trees_clear_map_prop_counts();

    // The next node is read first; otherwise, the loop would read it from a freed node.
    void *node = gc_read_pointer((const void *)PROP_LIST_HEAD_ADDRESS, 0);
    while (node) {
        void *next = gc_read_pointer(node, PROP_NODE_NEXT);
        void *record = gc_read_pointer(node, PROP_NODE_RECORD);
        char upper_name[PROP_NAME_SIZE];
        copy_upper_name(record, upper_name);
        PropKind kind = classify_prop(upper_name);
        if (kind != PROP_KIND_OTHER) {
            blocking_rects[rect_count] = get_blocking_rect(record, upper_name);
            rect_count++;
            procedural_trees_count_map_prop(upper_name);
        }
        if (kind == PROP_KIND_TREE) {
            delete_prop_node(node);
            removed_count++;
        } else if (kind == PROP_KIND_KEPT_PLANT) {
            gc_write_int(record, PROP_COLLISION_TYPE, PROP_COLLISION_NONE);
            kept_count++;
        }
        node = next;
    }

    int freed_cell_count = maps_unblock_map_rects(blocking_rects, rect_count);
    free(blocking_rects);
    mod_write_log("tree_removal: %d trees removed, %d plants without collision, %d cells freed",
                  removed_count, kept_count, freed_cell_count);
}


// `hook_load_prop_list` runs the game prop list load (0x4e5cb0), then removes the trees while
// `remove_map_trees` is on. The world load (0x4e5950) reads the grid before the prop list, and
// the client and the server create the props from the list afterward.
static bool hook_load_prop_list(const GameString *file_name) {
    bool is_loaded = original_load_prop_list(file_name);
    if (is_loaded && removal_config->is_map_trees_removed)
        remove_map_trees();
    return is_loaded;
}


void tree_removal_install_hook(InstallHookFunction install_hook, const ModConfig *config) {
    removal_config = config;
    original_load_prop_list = install_hook(LOAD_PROP_LIST_ADDRESS, LOAD_PROP_LIST_STOLEN_BYTES,
                                           (const void *)hook_load_prop_list);
    if (!original_load_prop_list)
        mod_write_log("tree_removal: hook of the prop list load failed: the map trees stay");
}
