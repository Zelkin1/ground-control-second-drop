// The tests in this file check the member-to-slot solvers (permutation_solver.c) and the squad
// place matching (group_places.c). They need no game files, because the CI runner has no gc.exe.
// tests/run_tests.sh builds and runs them; the exit status is `EXIT_FAILURE` when a check fails.

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "sim.h"
#include "formation.h"
#include "group_places.h"
#include "check.h"

#define TEST_MAX_MEMBERS 6          // the reference search tries all 6! = 720 orders
#define CASES_PER_SIZE 300          // random cost tables for each member count
#define MAX_PAIR_COST 100.0f        // random pair costs lie from 0 up to this value
#define TIED_COST_STEP 25.0f        // tied tables keep only the whole steps of a cost (0 to 3)
#define RANDOM_SEED 12345u          // fixed seed; each run tests the same tables
// `SUM_TOLERANCE` is relative. The solvers may return an order with a cost sum that differs from
// the best one only by float rounding. TODO: confirm
#define SUM_TOLERANCE 1e-3
#define PLACE_TOLERANCE 1e-5f        // tolerance for distances from `groups_measure_place`
#define TWO_ROW_POINT_COUNT 4        // squads and positions in the two-row match test
#define ONE_ROW_POINT_COUNT 2        // squads and positions in the uneven-row match test

// `BestAssignments` holds the best results that the reference search finds over all orders.
typedef struct {
    double cheapest_sum;                  // smallest total cost
    double bottleneck_cost;               // smallest largest pair cost
    double bottleneck_squares_sum;        // smallest squared-cost sum at that largest cost
} BestAssignments;

// `PermutationSearch` holds the state of the reference search. This search tries every order.
typedef struct {
    float (*costs)[MAX_MEMBERS];        // `costs[member][slot]`
    int member_count;
    int slots[MAX_MEMBERS];                // slot of each member in the current order
    bool is_slot_used[MAX_MEMBERS];        // slots already given to a member with a lower index
    BestAssignments best;
} PermutationSearch;

// `AssignmentCosts` holds the measured costs of one member-to-slot assignment.
typedef struct {
    double sum;                // total pair cost
    double largest;            // largest pair cost
    double squares_sum;        // sum of squared pair costs
} AssignmentCosts;

static unsigned random_state = RANDOM_SEED;


// `find_random_cost` draws a pair cost from 0 up to, but not including, `MAX_PAIR_COST`.
static float find_random_cost(void) {
    return sim_draw_random_fraction(&random_state) * MAX_PAIR_COST;
}


// `measure_assignment` returns the total, largest, and squared-sum pair costs of the assignment
// that gives slot `slots[member]` to each member.
static AssignmentCosts measure_assignment(float costs[][MAX_MEMBERS], int member_count,
                                          const int *slots) {
    AssignmentCosts measured = {0};
    for (int member_index = 0; member_index < member_count; member_index++) {
        double cost = costs[member_index][slots[member_index]];
        measured.sum += cost;
        measured.squares_sum += cost * cost;
        if (cost > measured.largest)
            measured.largest = cost;
    }
    return measured;
}


// `note_full_assignment` measures the current order of the reference search, and keeps its
// results in `search->best` when they beat the best ones so far.
static void note_full_assignment(PermutationSearch *search) {
    AssignmentCosts measured =
        measure_assignment(search->costs, search->member_count, search->slots);
    BestAssignments *best = &search->best;

    // Keep the smallest total cost.
    if (measured.sum < best->cheapest_sum)
        best->cheapest_sum = measured.sum;

    // Keep the smallest largest cost, and among equal ones, the smallest sum of squared costs.
    // This is the tie rule of `formation_find_bottleneck_permutation()`.
    bool is_lower_bottleneck = measured.largest < best->bottleneck_cost;
    bool is_same_bottleneck = measured.largest == best->bottleneck_cost;
    if (is_lower_bottleneck ||
        (is_same_bottleneck && measured.squares_sum < best->bottleneck_squares_sum)) {
        best->bottleneck_cost = measured.largest;
        best->bottleneck_squares_sum = measured.squares_sum;
    }
}


// `search_permutations` tries every free slot for the member at `member_index`, and recurses
// for the next members. Each complete order goes to `note_full_assignment()`.
static void search_permutations(PermutationSearch *search, int member_index) {
    if (member_index == search->member_count) {
        note_full_assignment(search);
        return;
    }
    for (int slot_index = 0; slot_index < search->member_count; slot_index++) {
        if (search->is_slot_used[slot_index])
            continue;
        search->is_slot_used[slot_index] = true;
        search->slots[member_index] = slot_index;
        search_permutations(search, member_index + 1);
        search->is_slot_used[slot_index] = false;
    }
}


// `find_best_assignments` finds the best results by brute force over all member orders, as a
// reference for the solvers.
static BestAssignments find_best_assignments(float costs[][MAX_MEMBERS], int member_count) {
    PermutationSearch search = {
        .costs = costs,
        .member_count = member_count,
        .best =
            {
                .cheapest_sum = INFINITY,
                .bottleneck_cost = INFINITY,
                .bottleneck_squares_sum = INFINITY,
            },
    };
    search_permutations(&search, 0);
    return search.best;
}


// `is_permutation` tells whether `slots` gives each member a different slot from 0 to
// `member_count` - 1.
static bool is_permutation(const int *slots, int member_count) {
    bool is_slot_used[MAX_MEMBERS] = {false};
    for (int member_index = 0; member_index < member_count; member_index++) {
        int slot_index = slots[member_index];
        if (slot_index < 0 || slot_index >= member_count || is_slot_used[slot_index])
            return false;
        is_slot_used[slot_index] = true;
    }
    return true;
}


// `fill_costs` fills the cost table with random pair costs. With `has_ties`, the costs take only
// four values. Many orders then share the best result; these ties test the solver tie rules.
static void fill_costs(float costs[][MAX_MEMBERS], int member_count, bool has_ties) {
    for (int member_index = 0; member_index < member_count; member_index++) {
        for (int slot_index = 0; slot_index < member_count; slot_index++) {
            float cost = find_random_cost();
            if (has_ties)
                cost = floorf(cost / TIED_COST_STEP);
            costs[member_index][slot_index] = cost;
        }
    }
}


// `is_close` compares with the relative `SUM_TOLERANCE`, and with an absolute one when
// `expected` is below 1. Sums of tied costs can be 0.
static bool is_close(double value, double expected) {
    return fabs(value - expected) <= SUM_TOLERANCE * fmax(1.0, fabs(expected));
}


// `test_permutations` checks both solvers against the brute-force reference, on
// `CASES_PER_SIZE` random cost tables for each squad size up to `TEST_MAX_MEMBERS`.
static void test_permutations(bool has_ties) {
    const char *cheapest_name =
        has_ties ? "cheapest permutation, tied costs" : "cheapest permutation";
    const char *bottleneck_name =
        has_ties ? "bottleneck permutation, tied costs" : "bottleneck permutation";
    int case_index = 0;
    for (int member_count = 1; member_count <= TEST_MAX_MEMBERS; member_count++) {
        for (int size_case_index = 0; size_case_index < CASES_PER_SIZE; size_case_index++) {
            float costs[MAX_MEMBERS][MAX_MEMBERS];
            fill_costs(costs, member_count, has_ties);
            BestAssignments best = find_best_assignments(costs, member_count);

            // The cheapest order must reach the reference total cost. An order that is not a
            // permutation is not measured; its slot numbers could index outside the cost table.
            int cheapest[MAX_MEMBERS];
            formation_find_cheapest_permutation(costs, member_count, cheapest);
            bool is_cheapest_valid = is_permutation(cheapest, member_count);
            AssignmentCosts cheapest_costs = {0};
            if (is_cheapest_valid)
                cheapest_costs = measure_assignment(costs, member_count, cheapest);
            check(is_cheapest_valid && is_close(cheapest_costs.sum, best.cheapest_sum),
                  cheapest_name, case_index);

            // The bottleneck order must reach the reference largest cost and squared-cost sum.
            // The largest costs can be compared exactly: both are entries of the same table.
            int bottleneck[MAX_MEMBERS];
            formation_find_bottleneck_permutation(costs, member_count, bottleneck);
            bool is_bottleneck_valid = is_permutation(bottleneck, member_count);
            AssignmentCosts bottleneck_costs = {0};
            if (is_bottleneck_valid)
                bottleneck_costs = measure_assignment(costs, member_count, bottleneck);
            bool is_lowest = bottleneck_costs.largest == best.bottleneck_cost;
            bool is_tie_broken =
                is_close(bottleneck_costs.squares_sum, best.bottleneck_squares_sum);
            check(is_bottleneck_valid && is_lowest && is_tie_broken, bottleneck_name, case_index);
            case_index++;
        }
    }
}


// `test_measure_place` measures the point (3, 4) from the order point (1, 1), facing +y. The
// point lies 2 to the right and 3 ahead, and the arbitrary list index 7 must be kept.
static void test_measure_place(void) {
    GroupPlace place = groups_measure_place(v2(3, 4), v2(1, 1), v2(0, 1), 7);
    bool is_across_right = fabsf(place.across - 2) < PLACE_TOLERANCE;
    bool is_along_right = fabsf(place.along - 3) < PLACE_TOLERANCE;
    check(is_across_right && is_along_right && place.list_index == 7, "measure place", 0);
}


// `match_points` runs `groups_match_places()` on squads and positions given as points, with the
// order point at (0, 0) and facing +y. It writes the position index of each squad to
// `position_indexes`.
static void match_points(const V2 *squad_points, const V2 *position_points, int point_count,
                         int *position_indexes) {
    GroupPlace squad_places[TEST_MAX_MEMBERS];
    GroupPlace position_places[TEST_MAX_MEMBERS];
    V2 facing = v2(0, 1);
    for (int place_index = 0; place_index < point_count; place_index++) {
        squad_places[place_index] =
            groups_measure_place(squad_points[place_index], v2(0, 0), facing, place_index);
        position_places[place_index] =
            groups_measure_place(position_points[place_index], v2(0, 0), facing, place_index);
    }
    groups_match_places(squad_places, position_places, point_count, position_indexes);
}


// `test_match_places` checks that each squad gets the position on its own side, and in the
// two-row case also in its own row.
static void test_match_places(void) {
    // Two rows of two squads, 20 behind two rows of two positions. Each squad must keep its row
    // and its side.
    const V2 squad_points[] = {v2(5, 0), v2(-5, 10), v2(-5, 0), v2(5, 10)};
    const V2 position_points[] = {v2(5, 30), v2(-5, 20), v2(-5, 30), v2(5, 20)};
    const int expected_indexes[] = {3, 2, 1, 0};
    int position_indexes[TWO_ROW_POINT_COUNT];
    match_points(squad_points, position_points, TWO_ROW_POINT_COUNT, position_indexes);
    bool is_matched = true;
    for (int squad_index = 0; squad_index < TWO_ROW_POINT_COUNT; squad_index++)
        is_matched = is_matched && position_indexes[squad_index] == expected_indexes[squad_index];
    check(is_matched, "match places, two rows", 0);

    // A column of two squads, with the front one on the left, and one row of positions, with the
    // right one 0.3 ahead. The front squad must get the left position, on its own side, and not
    // the right one. The right position lies farther ahead.
    const V2 column_points[] = {v2(-1, 10), v2(1, 0)};
    const V2 row_points[] = {v2(5, 30.3f), v2(-5, 30)};
    int row_indexes[ONE_ROW_POINT_COUNT];
    match_points(column_points, row_points, ONE_ROW_POINT_COUNT, row_indexes);
    check(row_indexes[0] == 1 && row_indexes[1] == 0, "match places, one uneven row", 0);
}


// `main` runs all tests and prints the check and failure counts.
int main(void) {
    test_permutations(false);
    test_permutations(true);
    test_measure_place();
    test_match_places();
    return report_checks("test_pathfinding");
}
