#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "grass_random.h"
#include "check.h"

// With `DRAW_COUNT` draws, both tolerances are about 10 standard deviations of the measured
// mean and bin share.
#define DRAW_COUNT 100000
#define BIN_COUNT 10                    // equal bins from 0 to 1 for the spread check
#define MEAN_TOLERANCE 0.01f
#define BIN_SHARE_TOLERANCE 0.01f
#define FIRST_SEED 12345u               // any two different seeds
#define SECOND_SEED 54321u
#define TEST_SALT 0x9e3779b9u           // any two different salts
#define OTHER_SALT 0x7f4a7c15u
#define NOISE_STEP_COUNT 1000           // sample points along the noise path
#define NOISE_SPAN_CELLS 10.0f          // x length of the noise path, in lattice cells
#define NOISE_PATH_SLOPE 0.37f          // y change per x change on the path
#define NOISE_STEP_CELLS 1e-3f          // x distance between the two levels of each sample
#define MAX_NOISE_STEP_CHANGE 0.01f     // smooth noise changes at most 0.0015 per step


// `test_hash_cell` checks that `hash_cell` repeats for the same input, and changes with the
// salt, the coordinate order, and the coordinate sign.
static void test_hash_cell(void) {
    check(hash_cell(3, 5, TEST_SALT) == hash_cell(3, 5, TEST_SALT), "hash_cell repeats", 0);
    check(hash_cell(3, 5, TEST_SALT) != hash_cell(3, 5, OTHER_SALT), "hash_cell salt", 0);
    check(hash_cell(3, 5, TEST_SALT) != hash_cell(5, 3, TEST_SALT), "hash_cell order", 0);
    check(hash_cell(-3, 5, TEST_SALT) != hash_cell(3, 5, TEST_SALT), "hash_cell sign", 0);
}


// `test_random_sequence` checks that `grass_next_random` gives the same sequence for the same
// seed, and another sequence for another seed.
static void test_random_sequence(void) {
    uint32_t first_state = FIRST_SEED;
    uint32_t second_state = FIRST_SEED;
    uint32_t other_state = SECOND_SEED;
    bool is_repeated = true;
    bool is_other_different = false;
    for (int draw_index = 0; draw_index < DRAW_COUNT; draw_index++) {
        float first = grass_next_random(&first_state);
        float second = grass_next_random(&second_state);
        float other = grass_next_random(&other_state);
        is_repeated = is_repeated && first == second;
        is_other_different = is_other_different || first != other;
    }
    check(is_repeated, "random sequence repeats", 0);
    check(is_other_different, "random sequence seed", 0);
}


// `test_random_spread` checks the range of `grass_next_random` and `grass_next_signed_random`,
// and that the unsigned numbers spread evenly from 0 to 1.
static void test_random_spread(void) {
    uint32_t state = FIRST_SEED;
    int bin_counts[BIN_COUNT] = {0};
    double sum = 0;
    bool is_in_range = true;
    bool is_signed_in_range = true;

    // Both functions draw from one state, in turns.
    for (int draw_index = 0; draw_index < DRAW_COUNT; draw_index++) {
        float value = grass_next_random(&state);
        is_in_range = is_in_range && value >= 0 && value < 1;
        sum += value;
        int bin_index = (int)(value * BIN_COUNT);
        if (bin_index >= 0 && bin_index < BIN_COUNT)
            bin_counts[bin_index]++;
        float signed_value = grass_next_signed_random(&state);
        is_signed_in_range = is_signed_in_range && signed_value >= -1 && signed_value < 1;
    }

    // An even spread has a mean of 0.5 and the same share of numbers in each bin.
    check(is_in_range, "random range", 0);
    check(is_signed_in_range, "signed random range", 0);
    check(fabs(sum / DRAW_COUNT - 0.5) <= MEAN_TOLERANCE, "random mean", 0);
    for (int bin_index = 0; bin_index < BIN_COUNT; bin_index++) {
        float share = (float)bin_counts[bin_index] / DRAW_COUNT;
        check(fabsf(share - 1.0f / BIN_COUNT) <= BIN_SHARE_TOLERANCE, "random bins", bin_index);
    }
}


// `test_patch_noise` checks that `grass_find_patch_noise` stays from 0 to 1, changes smoothly,
// and equals the first random number of the cell hash at a lattice point.
static void test_patch_noise(void) {
    uint32_t corner_state = hash_cell(3, 5, TEST_SALT);
    float corner_level = grass_next_random(&corner_state);
    check(grass_find_patch_noise(3, 5, TEST_SALT) == corner_level, "patch noise corner", 0);

    // The slanted path crosses lattice cell edges along both x and y.
    bool is_in_range = true;
    bool is_smooth = true;
    for (int step_index = 0; step_index < NOISE_STEP_COUNT; step_index++) {
        float x = NOISE_SPAN_CELLS * (float)step_index / NOISE_STEP_COUNT;
        float y = x * NOISE_PATH_SLOPE;
        float level = grass_find_patch_noise(x, y, TEST_SALT);
        float next_level = grass_find_patch_noise(x + NOISE_STEP_CELLS, y, TEST_SALT);
        is_in_range = is_in_range && level >= 0 && level <= 1;
        is_smooth = is_smooth && fabsf(next_level - level) <= MAX_NOISE_STEP_CHANGE;
    }
    check(is_in_range, "patch noise range", 0);
    check(is_smooth, "patch noise smooth", 0);
}


int main(void) {
    test_hash_cell();
    test_random_sequence();
    test_random_spread();
    test_patch_noise();
    return report_checks("test_grass_random");
}
