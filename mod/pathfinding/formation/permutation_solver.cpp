// These solvers assign members to slots. `form::findCheapestPermutation()` uses the
// Hungarian method, and its time grows in proportion to the cube of the member count; a search of
// every permutation would take too long for squads of 12 members.
// `form::findBottleneckPermutation()` first finds the smallest largest pair cost, with a
// binary search over the sorted pair costs, and then the smallest sum of squared costs among the
// pairs within it.
//
// Among assignments of equal cost, the result depends on the member order and on the strict
// comparisons in `findFreeSlot()`. Changing either could pick another of the tied assignments
// and give the members other slots.

#include <algorithm>

#include "sim.h"
#include "formation.h"
#include "fast_math.h"

using namespace std;

namespace {

// Pair costs given to `solveAssignment()`.
constexpr double allowedPairCost = 0.0;           // cost of a pair within the tested limit
constexpr double overLimitPairCost = 1.0;         // cost of a pair above the tested limit
constexpr double forbiddenPairCost = 1e30;        // cost of a pair above the bottleneck cost

// State of the Hungarian method in `solveAssignment()`; members and slots are numbered from 1.
struct Assignment_ {
    // Each reduced cost, the pair cost minus both potentials, is 0 or more, and 0 when assigned.
    double membersPotential[sim::maxMembers + 1];
    double slotsPotential[sim::maxMembers + 1];
    int slotsMember[sim::maxMembers + 1];             // 0 when free; [0] is the member being added
    int slotsPredecessor[sim::maxMembers + 1];        // slot before each slot on the search path
};


// `findFreeSlot` runs Dijkstra's algorithm on reduced costs (pair cost minus both potentials)
// from the added member to a free slot, returns it, stores the path, and updates the potentials.
int findFreeSlot(const double costs[][sim::maxMembers], int memberCount, Assignment_ &Assignment) {
    // The slack of a slot is the smallest reduced cost from a reached member to it.
    double slotsSlack[sim::maxMembers + 1];
    bool areSlotsReached[sim::maxMembers + 1];
    for (int i = 0; i <= memberCount; i++) {
        slotsSlack[i] = INFINITY;
        areSlotsReached[i] = false;
    }
    int currentSlot = 0;
    do {
        areSlotsReached[currentSlot] = true;
        int member = Assignment.slotsMember[currentSlot];
        double minSlack = INFINITY;
        int nextSlot = 0;

        // The strict `<` comparisons pick the lowest slot index among equal slacks.
        for (int i = 1; i <= memberCount; i++) {
            if (areSlotsReached[i])
                continue;

            double reducedCost = costs[member - 1][i - 1] - Assignment.membersPotential[member] -
                                 Assignment.slotsPotential[i];
            if (reducedCost < slotsSlack[i]) {
                slotsSlack[i] = reducedCost;
                Assignment.slotsPredecessor[i] = currentSlot;
            }
            if (slotsSlack[i] < minSlack) {
                minSlack = slotsSlack[i];
                nextSlot = i;
            }
        }
        // Reduced costs among reached slots do not change; the slack of `nextSlot` drops to 0.
        for (int i = 0; i <= memberCount; i++) {
            if (areSlotsReached[i]) {
                int reachedMember = Assignment.slotsMember[i];
                Assignment.membersPotential[reachedMember] += minSlack;
                Assignment.slotsPotential[i] -= minSlack;
            } else {
                slotsSlack[i] -= minSlack;
            }
        }
        currentSlot = nextSlot;
    } while (Assignment.slotsMember[currentSlot] != 0);

    return currentSlot;
}


// `shiftMembersAlongPath` moves each member on the path found by `findFreeSlot()` to the next
// slot, from `freeSlot` back to slot 0, whose added member moves to the first slot after it.
void shiftMembersAlongPath(Assignment_ &Assignment, int freeSlot) {
    int slot = freeSlot;
    do {
        int predecessor = Assignment.slotsPredecessor[slot];
        Assignment.slotsMember[slot] = Assignment.slotsMember[predecessor];
        slot = predecessor;
    } while (slot != 0);
}


// `solveAssignment` writes to `permutation` each member's slot in the assignment with the smallest
// total of `costs`, adding members in index order; each can move earlier ones to other slots.
void solveAssignment(const double costs[][sim::maxMembers],
                     int count,
                     span<int, sim::maxMembers> permutation) {

    Assignment_ Assignment = {};
    for (int i = 1; i <= count; i++) {
        Assignment.slotsMember[0] = i;
        int freeSlot = findFreeSlot(costs, count, Assignment);
        shiftMembersAlongPath(Assignment, freeSlot);
    }
    // `Assignment` numbers members and slots from 1, and `permutation` from 0.
    for (int i = 1; i <= count; i++) {
        int member = Assignment.slotsMember[i];
        permutation[member - 1] = i - 1;
    }
}


// `hasAssignmentWithin` returns whether some assignment has no pair cost above `limit`. Only such
// pairs cost anything in the solver run, so that the cheapest assignment avoids them if it can.
bool hasAssignmentWithin(const float costs[][sim::maxMembers], int count, float limit) {
    double pairCosts[sim::maxMembers][sim::maxMembers];
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < count; j++) {
            pairCosts[i][j] = costs[i][j] <= limit ? allowedPairCost : overLimitPairCost;
        }
    }
    int permutation[sim::maxMembers];
    solveAssignment(pairCosts, count, permutation);

    for (int i = 0; i < count; i++) {
        if (costs[i][permutation[i]] > limit)
            return false;
    }
    return true;
}


// `findBottleneckCost` returns the smallest largest pair cost over all assignments: a binary
// search over the sorted pair costs finds where `hasAssignmentWithin()` turns from false to true.
float findBottleneckCost(const float costs[][sim::maxMembers], int memberCount) {
    float sortedCosts[squared(sim::maxMembers)];
    int costCount = 0;
    for (int i = 0; i < memberCount; i++) {
        for (int j = 0; j < memberCount; j++) {
            sortedCosts[costCount] = costs[i][j];
            costCount++;
        }
    }
    ranges::sort(span(sortedCosts, costCount));

    // The bottleneck cost is one of the sorted costs from `lowIndex` to `highIndex`.
    int lowIndex = 0;
    int highIndex = costCount - 1;
    while (lowIndex < highIndex) {
        int middleIndex = (lowIndex + highIndex) / 2;
        if (hasAssignmentWithin(costs, memberCount, sortedCosts[middleIndex]))
            highIndex = middleIndex;
        else
            lowIndex = middleIndex + 1;
    }
    return sortedCosts[lowIndex];
}

}        // --------------------- END namespace ---------------------


// `form::findCheapestPermutation` copies `costs` into the `double` array taken by
// `solveAssignment()`, and solves the assignment.
void form::findCheapestPermutation(const float costs[][sim::maxMembers],
                                   int count,
                                   span<int, sim::maxMembers> permutation) {

    double pairCosts[sim::maxMembers][sim::maxMembers];
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < count; j++) {
            pairCosts[i][j] = costs[i][j];
        }
    }
    solveAssignment(pairCosts, count, permutation);
}


// `form::findBottleneckPermutation` finds the bottleneck cost, and then the assignment with
// the smallest sum of squared costs among the pairs within it.
void form::findBottleneckPermutation(const float costs[][sim::maxMembers],
                                     int count,
                                     span<int, sim::maxMembers> permutation) {

    float limit = findBottleneckCost(costs, count);

    // A forbidden pair costs more than any sum of allowed costs, so that the solver takes none.
    double pairCosts[sim::maxMembers][sim::maxMembers];
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < count; j++) {
            double cost2 = squared(static_cast<double>(costs[i][j]));
            pairCosts[i][j] = costs[i][j] <= limit ? cost2 : forbiddenPairCost;
        }
    }
    solveAssignment(pairCosts, count, permutation);
}
