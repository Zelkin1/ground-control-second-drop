// Search check (`--searchcheck MAP COUNT`): the check runs random path searches both in the
// base game code and in its C++ copy (`path_search.cpp`). It reports every search where the two
// differ in the result of an update call, in the expansion count, or in the path points. The
// comparisons are exact.

#include <cstdio>
#include <cstring>

#include "sim.h"
#include "grid.h"
#include "gc_path_search.h"
#include "simulator.h"
#include "path_search.h"
#include "hashing.h"
#include "rng.h"

using namespace std;

namespace {

// Fixed seed: each check draws the same searches.
constexpr uint32_t checkRandomSeed = 777u;
constexpr int maxUpdateCalls = 40;
constexpr int maxReportedDifferences = 8;
// Offset of the 16-bit expansion count in the game search request. TODO: confirm its source.
constexpr int expansionCountOffset = 0x3c;
constexpr int maxPointDraws = 10000;
constexpr int checkTerrainClassCount = 2;        // the checked classes start at class 1

// Values drawn for the corner gap, the tolerance, and the expansion budget of each update
// call. TODO: confirm how these values were chosen.
constexpr float cornerGaps[] = {2.0f, 7.0f, 8.2f, 12.0f};
constexpr float tolerances[] = {0.0f, 1.0f, 3.5f};
constexpr int budgets[] = {1, 7, 60, 200, 500};

// `CheckSearch` holds the drawn settings of one checked search.
struct CheckSearch {
    bool is_forward;
    V2 from;
    V2 to;
    int terrain_class;
    float corner_gap;
    float tolerance;
};

// `CheckCounts` holds totals over all checked searches: the game result of each search, the
// update calls, and the path points of the game.
struct CheckCounts {
    int found_count;
    int failed_count;
    int running_count;
    int update_count;
    int point_count;
};

CheckCounts cc;

// `drawFreePoint` draws a random map point from `random_state` on a cell that `terrain_class` can
// enter, or after `maxPointDraws` failed draws, the last point drawn.
V2 drawFreePoint(int terrain_class, uint32_t &random_state) {
    // The search from a last point on a blocked cell is still compared.
    V2 point = V2{
        .x = 0,
        .y = 0,
    };
    for (int i = 0; i < maxPointDraws; i++) {
        point = finder::drawMapPoint(random_state);
        if (grid::getCellAt(point.x, point.y) <= terrain_class)
            return point;
    }
    return point;
}


// `drawSearch` draws the direction, terrain class, corner gap, tolerance, and end points of
// one checked search from `random_state`.
CheckSearch drawSearch(uint32_t &random_state) {
    int terrain_class = 1 + rng::drawIndex(random_state, checkTerrainClassCount);
    int gap_count = ssize(cornerGaps);
    int tolerance_count = ssize(tolerances);
    bool is_forward = rng::drawIndex(random_state, 2) == 0;
    int gap_index = rng::drawIndex(random_state, gap_count);
    int tolerance_index = rng::drawIndex(random_state, tolerance_count);
    V2 from = drawFreePoint(terrain_class, random_state);
    V2 to = drawFreePoint(terrain_class, random_state);
    return CheckSearch{
        .is_forward = is_forward,
        .from = from,
        .to = to,
        .terrain_class = terrain_class,
        .corner_gap = cornerGaps[gap_index],
        .tolerance = tolerances[tolerance_index],
    };
}


// `readGameExpansions` reads the expansion count of the game search `request`. The `memcpy`
// avoids a pointer cast into the byte array.
int readGameExpansions(const gc::SearchRequest_ &request) {
    int16_t count;
    memcpy(&count, &request.bytes[expansionCountOffset], sizeof count);
    return count;
}


// `arePathsEqual` tells whether the found paths of the game search and of its copy have the
// same points, bit for bit. It adds the game path points to the totals in `counts`.
bool arePathsEqual(gc::SearchRequest_ &game, const route::PathSearch_ &copy, CheckCounts &counts) {
    // Static: the copy points take 32 KB, too much for the stack.
    static float copy_points[2 * sim::maxWaypoints];
    int game_count = gc::getSearchPath(game, sim::PathPoints);
    int copy_count = route::getSearchPoints(copy, copy_points);
    counts.point_count += game_count;
    if (game_count != copy_count)
        return false;
    int byte_count = static_cast<int>(sizeof(float)) * 2 * game_count;
    return memcmp(sim::PathPoints, copy_points, static_cast<size_t>(byte_count)) == 0;
}


// `runCheckSearch` runs the search `settings` in the game code and in the copy with the same
// random budgets, adds its results to `counts`, and tells whether both behaved the same.
bool runCheckSearch(const CheckSearch &settings,
                    int search_index,
                    int &difference_count,
                    uint32_t &random_state,
                    CheckCounts &counts) {

    // The first `maxReportedDifferences` differences are printed, and all of them counted in
    // `difference_count`.
    gc::SearchRequest_ game;
    route::PathSearch_ copy = route::PathSearch_{};
    gc::initSearch(game);
    V2 from = settings.from;
    V2 to = settings.to;
    gc::startSearch(game, settings.is_forward, from.x, from.y, to.x, to.y, settings.terrain_class,
                    settings.corner_gap, settings.tolerance);
    route::startSearch(copy, settings.is_forward, from, to, settings.terrain_class,
                       settings.corner_gap, settings.tolerance);

    // Both searches get the same budget at each update call, until the game search ends or
    // the calls run out. The first differing call ends the check.
    int count = ssize(budgets);
    bool is_equal = true;
    gc::SearchStatus game_result = gc::SearchStatus::RUNNING;
    int call_index = 0;
    for (; call_index < maxUpdateCalls && game_result == gc::SearchStatus::RUNNING; call_index++) {
        int budget_index = rng::drawIndex(random_state, count);
        int budget = budgets[budget_index];
        game_result = gc::updateSearch(game, budget);
        gc::SearchStatus result = route::updateSearch(copy, budget);
        counts.update_count++;
        bool is_same_count = readGameExpansions(game) == copy.expansionCount;
        if (game_result != result || !is_same_count) {
            is_equal = false;
            break;
        }
    }
    // Paths exist only for found searches.
    if (is_equal && game_result == gc::SearchStatus::FOUND)
        is_equal = arePathsEqual(game, copy, counts);
    if (game_result == gc::SearchStatus::FOUND)
        counts.found_count++;
    if (game_result == gc::SearchStatus::FAILED)
        counts.failed_count++;
    if (game_result == gc::SearchStatus::RUNNING)
        counts.running_count++;

    if (!is_equal) {
        if (difference_count < maxReportedDifferences) {
            printf("difference %d: search %d class %d %s from (%.3f, %.3f) to (%.3f, %.3f) "
                   "gap %.1f tolerance %.1f, update %d, game %d / copy expansions %d / %d\n",
                   difference_count, search_index, settings.terrain_class,
                   settings.is_forward ? "forward" : "backward", from.x, from.y, to.x, to.y,
                   settings.corner_gap, settings.tolerance, call_index,
                   static_cast<int>(game_result), readGameExpansions(game), copy.expansionCount);
        }
        difference_count++;
    }
    gc::releaseSearch(game);
    return is_equal;
}

}        // --------------------- END namespace ---------------------


// `check::checkPath` compares `search_count` random searches of the game code and its copy on
// `p_MapNameToCheck` and prints the totals and differences (never reset: one call per process).
void check::checkPath(const char *p_MapNameToCheck, int search_count) {
    sim::loadMap(p_MapNameToCheck);
    uint32_t random_state = rng::start(hashing::mixBits(checkRandomSeed));
    int difference_count = 0;
    for (int i = 0; i < search_count; i++) {
        CheckSearch settings = drawSearch(random_state);
        runCheckSearch(settings, i, difference_count, random_state, cc);
    }
    printf("searchcheck %s: found %d, failed %d, running %d, updates %d, path points %d\n",
           p_MapNameToCheck, cc.found_count, cc.failed_count, cc.running_count, cc.update_count,
           cc.point_count);
    printf("searchcheck %s: %d searches, %d differ\n", p_MapNameToCheck, search_count,
           difference_count);
}
