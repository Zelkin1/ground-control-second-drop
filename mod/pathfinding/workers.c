// A pool of worker threads runs the route set-ups and route plans in parallel. Jobs go
// into a ring buffer; each thread, and the thread that waits for the jobs, claims the next
// unclaimed job with an atomic compare-and-swap. A semaphore wakes the sleeping threads.
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <windows.h>
#include <xmmintrin.h>

#include "workers.h"

#define MAX_JOBS 128                            // entries of the job ring
#define MAX_WAKE_COUNT 0x7fffffff               // largest count of a Windows semaphore
#define STOP_WAIT_MILLISECONDS 2000             // limit on the wait for the threads to end,
                                                // which keeps a stuck job from hanging the exit

// A queued job, with the floating-point control words of the thread that submitted it.
typedef struct {
    WorkerJob *function;
    void *argument;
    uint16_t x87_control;
    uint32_t sse_control;
} Job;

// Job number `n` lies in `jobs[n % MAX_JOBS]`. The counts only grow: jobs from `claimed_count`
// up to `submitted_count` wait for a thread, and `finished_count` jobs are done.
static Job jobs[MAX_JOBS];
static volatile LONG submitted_count;
static volatile LONG claimed_count;
static volatile LONG finished_count;

static HANDLE job_semaphore;
static int worker_count;
static bool are_workers_started;
static HANDLE worker_threads[MAXIMUM_WAIT_OBJECTS];

static volatile LONG is_stop_requested;
static LPTOP_LEVEL_EXCEPTION_FILTER previous_crash_filter;


// `read_x87_control` returns the x87 control word of the current thread, which holds its
// precision and rounding modes.
static uint16_t read_x87_control(void) {
    uint16_t control;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    return control;
}


// `write_x87_control` sets the x87 control word of the current thread.
static void write_x87_control(uint16_t control) {
    __asm__ volatile("fldcw %0" : : "m"(control));
}


// `run_job` runs a job with the floating-point modes of the thread that submitted it, then
// restores the modes of the running thread. A new thread starts with the default precision and
// rounding modes, which can differ from those of the submitting thread; the job results could
// then differ from those of the same job run there.
static void run_job(const Job *job) {
    uint16_t own_x87_control = read_x87_control();
    uint32_t own_sse_control = _mm_getcsr();
    write_x87_control(job->x87_control);
    _mm_setcsr(job->sse_control);
    job->function(job->argument);
    write_x87_control(own_x87_control);
    _mm_setcsr(own_sse_control);
}


// `run_unclaimed_jobs` claims and runs jobs until none is left unclaimed.
static void run_unclaimed_jobs(void) {
    while (true) {
        LONG job_number = claimed_count;
        if (job_number >= submitted_count)
            return;

        // Another thread may claim the same job first; the exchange then fails, and the loop
        // tries the next job.
        LONG seen_number = InterlockedCompareExchange(&claimed_count, job_number + 1, job_number);
        if (seen_number != job_number)
            continue;
        run_job(&jobs[job_number % MAX_JOBS]);
        InterlockedIncrement(&finished_count);
    }
}


// `run_worker` is the loop of each worker thread: it sleeps until a job comes, and ends when
// `stop_workers` asks it to.
static DWORD WINAPI run_worker(LPVOID unused) {
    (void)unused;
    while (true) {
        WaitForSingleObject(job_semaphore, INFINITE);
        if (is_stop_requested)
            return 0;
        run_unclaimed_jobs();
    }
}


static BOOL WINAPI handle_console_event(DWORD event_type);

// `stop_workers` ends the worker threads cleanly when the program exits, is closed, or
// crashes, and when the game mod unloads its core DLL. It also removes the console and crash
// handlers. Only the first call acts.
void stop_workers(void) {
    if (InterlockedExchange(&is_stop_requested, 1) != 0)
        return;
    ReleaseSemaphore(job_semaphore, worker_count, NULL);

    // A crash on a worker thread runs this function on that thread. The wait leaves out the
    // calling thread; otherwise, it would wait for itself and always use up the time limit.
    HANDLE waited[MAXIMUM_WAIT_OBJECTS];
    DWORD waited_count = 0;
    DWORD own_thread_id = GetCurrentThreadId();
    for (int worker_index = 0; worker_index < worker_count; worker_index++) {
        HANDLE thread = worker_threads[worker_index];
        if (GetThreadId(thread) == own_thread_id)
            continue;
        waited[waited_count] = thread;
        waited_count++;
    }
    if (waited_count > 0)
        WaitForMultipleObjects(waited_count, waited, TRUE, STOP_WAIT_MILLISECONDS);

    for (int worker_index = 0; worker_index < worker_count; worker_index++)
        CloseHandle(worker_threads[worker_index]);

    // After the game mod unloads its core DLL, Windows would call handlers left installed in
    // unloaded code. `start_workers` installs them only when it starts threads.
    if (worker_count > 0) {
        SetConsoleCtrlHandler(handle_console_event, FALSE);
        SetUnhandledExceptionFilter(previous_crash_filter);
    }
}


// `handle_console_event` stops the workers on Ctrl+C or a console close. It returns FALSE,
// which passes the event on to the next handler, by default the one that ends the process.
static BOOL WINAPI handle_console_event(DWORD event_type) {
    (void)event_type;
    stop_workers();
    return FALSE;
}


// `handle_crash` stops the workers on an unhandled exception, then passes the exception on
// to the filter that was installed before it.
static LONG WINAPI handle_crash(EXCEPTION_POINTERS *exception) {
    stop_workers();
    if (previous_crash_filter == NULL)
        return EXCEPTION_CONTINUE_SEARCH;
    return previous_crash_filter(exception);
}


// `read_clock_seconds` converts the performance counter of Windows to seconds.
double read_clock_seconds(void) {
    LARGE_INTEGER frequency;
    LARGE_INTEGER count;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&count);
    return (double)count.QuadPart / (double)frequency.QuadPart;
}


// `get_processor_count` returns the number of logical processors that Windows reports.
int get_processor_count(void) {
    SYSTEM_INFO system_info;
    GetSystemInfo(&system_info);
    return (int)system_info.dwNumberOfProcessors;
}


// `start_workers` starts one thread per logical processor but one, since the thread that waits
// for the jobs runs jobs too, and installs the handlers that stop the threads.
static void start_workers(void) {
    worker_count = get_processor_count() - 1;

    // `worker_threads` holds `MAXIMUM_WAIT_OBJECTS` threads, the most that one call to
    // `WaitForMultipleObjects` in `stop_workers` waits for. Without the cap, a machine with
    // more than 65 logical processors would write past the end of the array.
    if (worker_count > MAXIMUM_WAIT_OBJECTS)
        worker_count = MAXIMUM_WAIT_OBJECTS;
    job_semaphore = CreateSemaphoreA(NULL, 0, MAX_WAKE_COUNT, NULL);
    for (int worker_index = 0; worker_index < worker_count; worker_index++)
        worker_threads[worker_index] = CreateThread(NULL, 0, run_worker, NULL, 0, NULL);
    are_workers_started = true;

    // On one core there are no threads to stop, and the calling thread runs every job.
    if (worker_count == 0)
        return;

    // Exit, console events, and crashes stop the threads. Only `TerminateProcess` escapes
    // every handler; Windows then ends the threads itself.
    atexit(stop_workers);
    SetConsoleCtrlHandler(handle_console_event, TRUE);
    previous_crash_filter = SetUnhandledExceptionFilter(handle_crash);
}


// `submit_job` stores the job in the next ring entry and wakes one sleeping thread for it.
void submit_job(WorkerJob *function, void *argument) {
    if (!are_workers_started)
        start_workers();

    // The job is written before the count grows, and the interlocked increment is a full
    // memory barrier; otherwise, a thread could claim the job before it is complete.
    jobs[submitted_count % MAX_JOBS] = (Job){
        .function = function,
        .argument = argument,
        .x87_control = read_x87_control(),
        .sse_control = _mm_getcsr(),
    };
    InterlockedIncrement(&submitted_count);
    if (worker_count > 0)
        ReleaseSemaphore(job_semaphore, 1, NULL);
}


// `wait_for_jobs` runs the unclaimed jobs on the calling thread, then yields its core until
// the jobs that other threads claimed are done.
void wait_for_jobs(void) {
    run_unclaimed_jobs();
    while (finished_count < submitted_count)
        SwitchToThread();

    // Without the barrier, the caller could read job results from before the jobs wrote them.
    MemoryBarrier();
}
