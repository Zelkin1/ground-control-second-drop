// A pool of worker threads runs jobs in parallel, such as the grass build and the route set-ups.
// Jobs go into a ring buffer; each thread, and the thread that waits for the jobs, claims the next
// unclaimed job with an atomic compare-and-swap. A semaphore wakes the sleeping threads.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <thread>
#include <windows.h>
#include <xmmintrin.h>

#include "workers.h"

using namespace std;

namespace {

constexpr int maxWakeCount = 0x7fffffff;        // largest count of a Windows semaphore
constexpr int stopWaitMs = 2000;                // longest wait for the threads; a job may hang

// A queued job, with the floating-point control words of the thread that submitted it.
struct Job_ {
    workers::JobFunction *function;
    void *argument;
    uint16_t x87Control;
    uint32_t sseControl;
};

// The worker threads, with the counts of their jobs since the start, which only grow.
struct WorkerPool_ {
    volatile LONG submittedCount;        // jobs queued
    volatile LONG claimedCount;          // jobs taken by a thread; the later ones still wait
    volatile LONG finishedCount;         // jobs done
    HANDLE semaphore;                    // wakes one sleeping thread per count
    int threadCount;
    bool isStarted;
    HANDLE threads[MAXIMUM_WAIT_OBJECTS];
    volatile LONG isStopRequested;
};

constinit WorkerPool_ WorkerPool = {};
// Ring of queued jobs: job number `n` lies in `Jobs[n % workers::maxJobs]`.
constinit Job_ Jobs[workers::maxJobs] = {};

constinit LPTOP_LEVEL_EXCEPTION_FILTER PreviousCrashFilter = nullptr;


// `readX87Control` returns the x87 control word of the current thread, which sets the precision
// and the rounding mode of its x87 math.
uint16_t readX87Control() {
    uint16_t control;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    return control;
}


// `runJob` runs a job with the floating-point modes of the submitting thread, then restores those
// of the running thread, so that its results match a run there; new threads start with defaults.
void runJob(const Job_ &Job) {
    uint16_t ownX87Control = readX87Control();
    uint32_t ownSseControl = _mm_getcsr();
    __asm__ volatile("fldcw %0" : : "m"(Job.x87Control));
    _mm_setcsr(Job.sseControl);
    Job.function(Job.argument);
    __asm__ volatile("fldcw %0" : : "m"(ownX87Control));
    _mm_setcsr(ownSseControl);
}


// `runUnclaimedJobs` claims and runs jobs of the ring `QueuedJobs` until none is left unclaimed.
void runUnclaimedJobs(WorkerPool_ &Pool, span<const Job_, workers::maxJobs> QueuedJobs) {
    while (true) {
        LONG jobNumber = Pool.claimedCount;
        if (jobNumber >= Pool.submittedCount)
            return;

        // Once a job is claimed, a full round of later jobs could overwrite its entry.
        int jobIndex = jobNumber % workers::maxJobs;
        Job_ Job = QueuedJobs[jobIndex];

        // The exchange fails when another thread claims the same job first.
        LONG seenNumber = InterlockedCompareExchange(&Pool.claimedCount, jobNumber + 1, jobNumber);
        if (seenNumber != jobNumber)
            continue;

        runJob(Job);
        InterlockedIncrement(&Pool.finishedCount);
    }
}


// `runWorker` is the loop of each worker thread: it sleeps until a job comes, and ends when
// `workers::stop` asks it to.
DWORD WINAPI runWorker(LPVOID) {
    while (true) {
        WaitForSingleObject(WorkerPool.semaphore, INFINITE);
        if (WorkerPool.isStopRequested != 0)
            return 0;
        runUnclaimedJobs(WorkerPool, Jobs);
    }
}


// `handleConsoleEvent` stops the workers on Ctrl+C or a console close. It returns FALSE to
// pass the event on to the next handler, by default the one that ends the process.
BOOL WINAPI handleConsoleEvent(DWORD) {
    workers::stop();
    return FALSE;
}


// `handleCrash` stops the workers on an unhandled exception, then passes the exception on
// to the filter that was installed before it.
LONG WINAPI handleCrash(EXCEPTION_POINTERS *Exception) {
    workers::stop();
    if (PreviousCrashFilter == nullptr)
        return EXCEPTION_CONTINUE_SEARCH;

    LONG filterResult = PreviousCrashFilter(Exception);
    return filterResult;
}


// `startWorkers` starts the threads of `Pool`, one per logical processor but one, installs the
// handlers that stop them, and returns the replaced crash filter, `nullptr` without threads.
LPTOP_LEVEL_EXCEPTION_FILTER startWorkers(WorkerPool_ &Pool) {
    // The thread that waits for the jobs runs jobs too, and one Windows call waits for the rest.
    int processorCount = static_cast<int>(thread::hardware_concurrency());
    int targetCount = min(processorCount - 1, MAXIMUM_WAIT_OBJECTS);
    Pool.semaphore = CreateSemaphoreA(nullptr, 0, maxWakeCount, nullptr);
    while (Pool.threadCount < targetCount) {
        HANDLE thread = CreateThread(nullptr, 0, runWorker, nullptr, 0, nullptr);

        // With a null handle in the list, the wait in `workers::stop` would fail at once.
        if (!thread)
            break;
        Pool.threads[Pool.threadCount] = thread;
        Pool.threadCount++;
    }
    Pool.isStarted = true;

    // On one core there are no threads to stop, and the calling thread runs every job.
    if (Pool.threadCount == 0)
        return nullptr;

    // No handler runs on `TerminateProcess`, but Windows then ends the threads itself.
    atexit(workers::stop);
    SetConsoleCtrlHandler(handleConsoleEvent, TRUE);
    LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = SetUnhandledExceptionFilter(handleCrash);
    return previousFilter;
}

}        // --------------------- END namespace ---------------------


// `workers::stop` ends the worker threads at program exit, close, or crash, and when the game mod
// unloads its core DLL, and removes the console and crash handlers. Only the first call acts.
void workers::stop() {
    if (InterlockedExchange(&WorkerPool.isStopRequested, 1) != 0)
        return;
    ReleaseSemaphore(WorkerPool.semaphore, WorkerPool.threadCount, nullptr);

    // After a crash on a worker thread, this function runs on it, and it must not await itself.
    HANDLE waitedThreads[MAXIMUM_WAIT_OBJECTS];
    int waitedCount = 0;
    DWORD ownThreadId = GetCurrentThreadId();
    for (int i = 0; i < WorkerPool.threadCount; i++) {
        if (GetThreadId(WorkerPool.threads[i]) == ownThreadId)
            continue;
        waitedThreads[waitedCount] = WorkerPool.threads[i];
        waitedCount++;
    }
    if (waitedCount > 0)
        WaitForMultipleObjects(static_cast<DWORD>(waitedCount), waitedThreads, TRUE, stopWaitMs);

    for (int i = 0; i < WorkerPool.threadCount; i++) {
        CloseHandle(WorkerPool.threads[i]);
    }
    if (WorkerPool.isStarted)
        CloseHandle(WorkerPool.semaphore);

    // Windows would call handlers left installed even after the core DLL with their code unloads.
    if (WorkerPool.threadCount > 0) {
        SetConsoleCtrlHandler(handleConsoleEvent, FALSE);
        SetUnhandledExceptionFilter(PreviousCrashFilter);
    }
    // A later `workers::submitJob` must not wake threads through the closed semaphore.
    WorkerPool.threadCount = 0;
}


// `workers::submitJob` stores the job in the next ring entry and wakes one sleeping thread for it.
// When the ring is full, it first waits for all queued jobs on the calling thread.
void workers::submitJob(workers::JobFunction *job, void *argument) {
    if (!WorkerPool.isStarted)
        PreviousCrashFilter = startWorkers(WorkerPool);

    // Grass build jobs stay queued during the scene draw, and route set-ups can fill the ring.
    if (WorkerPool.submittedCount - WorkerPool.finishedCount >= workers::maxJobs)
        workers::waitForJobs();

    int jobIndex = WorkerPool.submittedCount % workers::maxJobs;

    Jobs[jobIndex] = Job_{
        .function = job,
        .argument = argument,
        .x87Control = readX87Control(),
        .sseControl = _mm_getcsr(),
    };

    // The increment is a full memory barrier, so that no thread claims an incomplete job.
    InterlockedIncrement(&WorkerPool.submittedCount);
    if (WorkerPool.threadCount > 0)
        ReleaseSemaphore(WorkerPool.semaphore, 1, nullptr);
}


// `workers::waitForJobs` runs the unclaimed jobs on the calling thread, then yields its core
// until the jobs that other threads claimed are done.
void workers::waitForJobs() {
    runUnclaimedJobs(WorkerPool, Jobs);
    while (WorkerPool.finishedCount < WorkerPool.submittedCount) {
        SwitchToThread();
    }
    // Without the barrier, the caller could read job results from before the jobs wrote them.
    MemoryBarrier();
}
