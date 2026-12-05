// These solvers assign members to slots. `formation_find_cheapest_permutation()` uses the
// Hungarian method, and its time grows in proportion to the cube of the member count; a search of
// every permutation would take too long for squads of 12 members.
// `formation_find_bottleneck_permutation()` first finds the smallest largest pair cost, with a
// binary search over the sorted pair costs, and then the smallest sum of squared costs among the
// pairs within it.
//
// Among assignments of equal cost, the result depends on the member order and on the strict
// comparisons in `find_free_slot()`. Changing either could pick another of the tied assignments
// and give the members other slots.

#include <stdlib.h>

#include "sim.h"
#include "formation.h"

// Pair costs of the solver runs. A forbidden pair costs more than any sum of allowed squared
// costs; otherwise, the solver could take one while an assignment of allowed pairs exists.
#define FORBIDDEN_PAIR_COST 1e30        // pair cost above the bottleneck cost
#define ALLOWED_PAIR_COST 0.0           // pair cost within the tested limit
#define OVER_LIMIT_PAIR_COST 1.0        // pair cost above the tested limit

// State of `solve_assignment()`, in the usual form of the Hungarian method. The arrays are
// indexed from 1, and slot 0 is a dummy slot that holds the member being added. Members are
// numbered from 1 too, and a member number of 0 marks a free slot. The potentials are bounds that
// keep each reduced cost (pair cost minus the member and slot potentials) at 0 or more, and the
// assigned pairs have a reduced cost of 0.
typedef struct {
    double member_potentials[MAX_MEMBERS + 1];
    double slot_potentials[MAX_MEMBERS + 1];
    int member_of_slot[MAX_MEMBERS + 1];
    int previous_slot[MAX_MEMBERS + 1];        // slot before each slot on the search path
} Assignment;


// `compare_costs` orders two `float` pair costs from smallest to largest, for `qsort()`.
static int compare_costs(const void *first, const void *second) {
    float first_cost = *(const float *)first;
    float second_cost = *(const float *)second;
    if (first_cost != second_cost)
        return first_cost < second_cost ? -1 : 1;
    return 0;
}


// `find_free_slot` searches the cheapest path in reduced costs from the member in the dummy slot
// to a free slot, like Dijkstra's algorithm, and returns that slot. Each reached slot leads on to
// its assigned member; the path is stored in `previous_slot`, and the potentials are updated.
static int find_free_slot(const double costs[][MAX_MEMBERS], int member_count,
                          Assignment *assignment) {
    // `slack[slot]` is the smallest reduced cost from a reached member to `slot`.
    double slack[MAX_MEMBERS + 1];
    bool is_reached[MAX_MEMBERS + 1];
    for (int slot = 0; slot <= member_count; slot++) {
        slack[slot] = INFINITY;
        is_reached[slot] = false;
    }

    // Each pass reaches the unreached slot with the smallest slack, until that slot is free. The
    // strict `<` comparisons keep the lowest slot index among equal slacks.
    int current_slot = 0;
    do {
        is_reached[current_slot] = true;
        int member = assignment->member_of_slot[current_slot];
        double member_potential = assignment->member_potentials[member];
        double delta = INFINITY;        // smallest slack of an unreached slot
        int next_slot = 0;
        for (int slot = 1; slot <= member_count; slot++) {
            if (is_reached[slot])
                continue;
            double cost = costs[member - 1][slot - 1];
            double reduced_cost = cost - member_potential - assignment->slot_potentials[slot];
            if (reduced_cost < slack[slot]) {
                slack[slot] = reduced_cost;
                assignment->previous_slot[slot] = current_slot;
            }
            if (slack[slot] < delta) {
                delta = slack[slot];
                next_slot = slot;
            }
        }

        // Shifting the potentials by `delta` keeps the reduced costs of the reached pairs, and
        // brings the slack of the next slot to 0.
        for (int slot = 0; slot <= member_count; slot++) {
            if (is_reached[slot]) {
                int reached_member = assignment->member_of_slot[slot];
                assignment->member_potentials[reached_member] += delta;
                assignment->slot_potentials[slot] -= delta;
            } else {
                slack[slot] -= delta;
            }
        }
        current_slot = next_slot;
    } while (assignment->member_of_slot[current_slot] != 0);
    return current_slot;
}


// `shift_along_path` moves each member on the path that `find_free_slot()` found to the next
// slot, from `free_slot` back to the dummy slot. The added member takes the first slot on it.
static void shift_along_path(Assignment *assignment, int free_slot) {
    int slot = free_slot;
    do {
        int previous = assignment->previous_slot[slot];
        assignment->member_of_slot[slot] = assignment->member_of_slot[previous];
        slot = previous;
    } while (slot != 0);
}


// `solve_assignment` writes to `permutation` the slot of each member in the assignment with the
// smallest total of `costs`. It adds the members one at a time, in index order, and each new
// member can move the earlier ones to other slots.
static void solve_assignment(const double costs[][MAX_MEMBERS], int member_count,
                             int *permutation) {
    Assignment assignment = {0};
    for (int added_member = 1; added_member <= member_count; added_member++) {
        assignment.member_of_slot[0] = added_member;
        int free_slot = find_free_slot(costs, member_count, &assignment);
        shift_along_path(&assignment, free_slot);
    }

    // Turn the member in each slot, both numbered from 1, into the slot index of each member.
    for (int slot = 1; slot <= member_count; slot++) {
        int member = assignment.member_of_slot[slot];
        permutation[member - 1] = slot - 1;
    }
}


// `formation_find_cheapest_permutation` copies `costs` into the `double` array that
// `solve_assignment()` takes, and solves it.
void formation_find_cheapest_permutation(float costs[][MAX_MEMBERS], int member_count,
                                         int *permutation) {
    double pair_costs[MAX_MEMBERS][MAX_MEMBERS];
    for (int member_index = 0; member_index < member_count; member_index++) {
        for (int slot_index = 0; slot_index < member_count; slot_index++)
            pair_costs[member_index][slot_index] = costs[member_index][slot_index];
    }
    solve_assignment(pair_costs, member_count, permutation);
}


// `has_assignment_within` returns whether some assignment keeps every pair cost at or below
// `limit`. Only pairs above it cost anything to the solver, and such an assignment exists when
// the cheapest one uses none of them.
static bool has_assignment_within(float costs[][MAX_MEMBERS], int member_count, float limit) {
    double pair_costs[MAX_MEMBERS][MAX_MEMBERS];
    for (int member_index = 0; member_index < member_count; member_index++) {
        for (int slot_index = 0; slot_index < member_count; slot_index++) {
            bool is_allowed = costs[member_index][slot_index] <= limit;
            pair_costs[member_index][slot_index] =
                is_allowed ? ALLOWED_PAIR_COST : OVER_LIMIT_PAIR_COST;
        }
    }

    // Check the cheapest assignment for pairs above the limit.
    int permutation[MAX_MEMBERS];
    solve_assignment(pair_costs, member_count, permutation);
    for (int member_index = 0; member_index < member_count; member_index++) {
        if (costs[member_index][permutation[member_index]] > limit)
            return false;
    }
    return true;
}


// `find_bottleneck_cost` returns the smallest largest pair cost over all assignments. This cost
// is one of the pair costs, and `has_assignment_within()` is false below it and true from it
// on. The binary search over the sorted pair costs relies on that.
static float find_bottleneck_cost(float costs[][MAX_MEMBERS], int member_count) {
    float sorted_costs[MAX_MEMBERS * MAX_MEMBERS];
    int cost_count = 0;
    for (int member_index = 0; member_index < member_count; member_index++) {
        for (int slot_index = 0; slot_index < member_count; slot_index++) {
            sorted_costs[cost_count] = costs[member_index][slot_index];
            cost_count++;
        }
    }
    qsort(sorted_costs, (size_t)cost_count, sizeof sorted_costs[0], compare_costs);

    // The bottleneck cost stays between `low_index` and `high_index`.
    int low_index = 0;
    int high_index = cost_count - 1;
    while (low_index < high_index) {
        int middle_index = (low_index + high_index) / 2;
        if (has_assignment_within(costs, member_count, sorted_costs[middle_index]))
            high_index = middle_index;
        else
            low_index = middle_index + 1;
    }
    return sorted_costs[low_index];
}


// `formation_find_bottleneck_permutation` finds the bottleneck cost, and then the assignment with
// the smallest sum of squared costs among the pairs within it.
void formation_find_bottleneck_permutation(float costs[][MAX_MEMBERS], int member_count,
                                           int *permutation) {
    float limit = find_bottleneck_cost(costs, member_count);

    // Pairs above the bottleneck cost are forbidden.
    double pair_costs[MAX_MEMBERS][MAX_MEMBERS];
    for (int member_index = 0; member_index < member_count; member_index++) {
        for (int slot_index = 0; slot_index < member_count; slot_index++) {
            float cost = costs[member_index][slot_index];
            double cost_squared = (double)cost * cost;
            pair_costs[member_index][slot_index] =
                cost <= limit ? cost_squared : FORBIDDEN_PAIR_COST;
        }
    }
    solve_assignment(pair_costs, member_count, permutation);
}
