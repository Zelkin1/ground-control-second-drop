// Search check (`--searchcheck MAP COUNT`): the check runs random path searches both in the
// base game code and in its C copy (`path_search.c`). It reports every search where the two
// differ in the result of an update call, in the expansion count, or in the path points. The
// comparisons are exact.

#include <string.h>

#include "sim.h"
#include "simulator.h"
#include "path_search.h"

#define CHECK_RANDOM_SEED 777u        // fixed seed: each check draws the same searches
#define MAX_UPDATE_CALLS 40
#define MAX_REPORTED_DIFFERENCES 8
// Offset of the 16-bit expansion count in the game search request. TODO: confirm its source.
#define EXPANSION_COUNT_OFFSET 0x3c
#define MAX_POINT_DRAWS 10000
#define CHECK_TERRAIN_CLASS_COUNT 2        // the checked classes start at class 1

// Values drawn for the corner gap, the tolerance, and the expansion budget of each update
// call. TODO: confirm how these values were chosen.
static const float CORNER_GAPS[] = {2.0f, 7.0f, 8.2f, 12.0f};
static const float TOLERANCES[] = {0.0f, 1.0f, 3.5f};
static const int BUDGETS[] = {1, 7, 60, 200, 500};

// `CheckSearch` holds the drawn settings of one checked search.
typedef struct {
    bool is_forward;
    V2 from;
    V2 to;
    int terrain_class;
    float corner_gap;
    float tolerance;
} CheckSearch;

// `CheckCounts` holds totals over all checked searches: the game result of each search, the
// update calls, and the path points of the game.
typedef struct {
    int found_count;
    int failed_count;
    int running_count;
    int update_count;
    int point_count;
} CheckCounts;

static unsigned random_state;
static float copy_points[2 * MAX_WAYPOINTS];
static CheckCounts counts;

// `draw_index` draws a random index from 0 to `count` - 1.
static int draw_index(int count) {
    return sim_draw_random_index(&random_state, count);
}


// `draw_free_point` draws a random map point on a cell that `terrain_class` can enter. After
// `MAX_POINT_DRAWS` failed draws, it returns the last point anyway, and the search from it is
// still compared.
static V2 draw_free_point(int terrain_class) {
    V2 point = v2(0, 0);
    for (int attempt_index = 0; attempt_index < MAX_POINT_DRAWS; attempt_index++) {
        float x = sim_draw_random_fraction(&random_state) * MAP_SIZE_METERS;
        float y = sim_draw_random_fraction(&random_state) * MAP_SIZE_METERS;
        point = v2(x, y);
        if (gc_get_cell_at(x, y) <= terrain_class)
            return point;
    }
    return point;
}


// `draw_search` draws the direction, terrain class, corner gap, tolerance, and end points of
// one checked search.
static CheckSearch draw_search(void) {
    int terrain_class = 1 + draw_index(CHECK_TERRAIN_CLASS_COUNT);
    int gap_count = sizeof CORNER_GAPS / sizeof CORNER_GAPS[0];
    int tolerance_count = sizeof TOLERANCES / sizeof TOLERANCES[0];
    CheckSearch search = {
        .is_forward = draw_index(2) == 0,
        .terrain_class = terrain_class,
        .corner_gap = CORNER_GAPS[draw_index(gap_count)],
        .tolerance = TOLERANCES[draw_index(tolerance_count)],
    };
    search.from = draw_free_point(terrain_class);
    search.to = draw_free_point(terrain_class);
    return search;
}


// `read_game_expansions` reads the expansion count of the game search `request`. The `memcpy`
// avoids a pointer cast into the byte array.
static int read_game_expansions(const GcRequest *request) {
    int16_t count;
    memcpy(&count, &request->bytes[EXPANSION_COUNT_OFFSET], sizeof count);
    return count;
}


// `are_paths_equal` tells whether the found paths of the game search and of its copy have the
// same points, bit for bit. It adds the game path points to the totals.
static bool are_paths_equal(GcRequest *game, const PathSearch *copy) {
    int game_count = gc_get_path(game, sim_path_points, MAX_WAYPOINTS);
    int copy_count = route_get_path_search_points(copy, copy_points, MAX_WAYPOINTS);
    counts.point_count += game_count;
    if (game_count != copy_count)
        return false;
    size_t byte_count = sizeof(float) * 2 * (size_t)game_count;
    return memcmp(sim_path_points, copy_points, byte_count) == 0;
}


// `run_check_search` runs the search `settings` in the game code and in the copy with the same
// random budgets, and tells whether both behaved the same. It prints the first
// `MAX_REPORTED_DIFFERENCES` differences and counts all of them in `difference_count`.
static bool run_check_search(const CheckSearch *settings, int search_index,
                             int *difference_count) {
    GcRequest game;
    PathSearch copy;
    gc_init_request(&game);
    route_init_path_search(&copy);
    V2 from = settings->from;
    V2 to = settings->to;
    gc_start_search(&game, settings->is_forward, from.x, from.y, to.x, to.y,
                    settings->terrain_class, settings->corner_gap, settings->tolerance);
    route_start_path_search(&copy, settings->is_forward, from.x, from.y, to.x, to.y,
                            settings->terrain_class, settings->corner_gap, settings->tolerance);

    // Both searches get the same budget at each update call, until the game search ends or
    // the calls run out. The first differing call ends the check.
    int budget_count = sizeof BUDGETS / sizeof BUDGETS[0];
    bool is_equal = true;
    int game_result = GC_SEARCH_RUNNING;
    int call_index = 0;
    for (; call_index < MAX_UPDATE_CALLS && game_result == GC_SEARCH_RUNNING; call_index++) {
        int budget = BUDGETS[draw_index(budget_count)];
        game_result = gc_update_search(&game, budget);
        int copy_result = route_update_path_search(&copy, budget);
        counts.update_count++;
        bool is_same_count = read_game_expansions(&game) == copy.expansion_count;
        if (game_result != copy_result || !is_same_count) {
            is_equal = false;
            break;
        }
    }

    // Paths exist only for found searches.
    if (is_equal && game_result == GC_SEARCH_FOUND)
        is_equal = are_paths_equal(&game, &copy);
    counts.found_count += game_result == GC_SEARCH_FOUND;
    counts.failed_count += game_result == GC_SEARCH_FAILED;
    counts.running_count += game_result == GC_SEARCH_RUNNING;

    if (!is_equal) {
        if (*difference_count < MAX_REPORTED_DIFFERENCES) {
            printf("difference %d: search %d class %d %s from (%.3f, %.3f) to (%.3f, %.3f) "
                   "gap %.1f tolerance %.1f, update %d, game %d / copy expansions %d / %d\n",
                   *difference_count, search_index, settings->terrain_class,
                   settings->is_forward ? "forward" : "backward", from.x, from.y, to.x, to.y,
                   settings->corner_gap, settings->tolerance, call_index, game_result,
                   read_game_expansions(&game), copy.expansion_count);
        }
        (*difference_count)++;
    }
    gc_free_request(&game);
    route_free_path_search(&copy);
    return is_equal;
}


// `search_check_path` loads the map `map_name_to_check`, compares `search_count` random
// searches of the game code and its copy, and prints the totals and the number of differences.
// The totals are not reset; a second call in the same process would add to those of the first.
void search_check_path(const char *map_name_to_check, int search_count) {
    maps_load_map(map_name_to_check);
    random_state = CHECK_RANDOM_SEED;
    int difference_count = 0;
    for (int search_index = 0; search_index < search_count; search_index++) {
        CheckSearch settings = draw_search();
        run_check_search(&settings, search_index, &difference_count);
    }
    printf("searchcheck %s: found %d, failed %d, running %d, updates %d, path points %d\n",
           map_name_to_check, counts.found_count, counts.failed_count, counts.running_count,
           counts.update_count, counts.point_count);
    printf("searchcheck %s: %d searches, %d differ\n", map_name_to_check, search_count,
           difference_count);
}
