#ifndef CHECK_H
#define CHECK_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

// This header holds the check counter that the test programs share. Each test program includes
// it once, calls `check` for each tested case, and returns `report_checks` from `main`. The
// counters are `static`; each program that includes the header gets its own counts.

static int check_count;          // checks so far
static int failure_count;        // failed checks so far


// `check` counts one check, and prints the test name and case number when the check fails.
static void check(bool is_passed, const char *test_name, int case_index) {
    check_count++;
    if (is_passed)
        return;
    printf("FAIL %s, case %d\n", test_name, case_index);
    failure_count++;
}


// `report_checks` prints the check and failure counts after `program_name`. It returns the exit
// status for `main`: `EXIT_FAILURE` when any check failed, `EXIT_SUCCESS` otherwise.
static int report_checks(const char *program_name) {
    printf("%s: %d checks, %d failed\n", program_name, check_count, failure_count);
    return failure_count ? EXIT_FAILURE : EXIT_SUCCESS;
}

#endif
