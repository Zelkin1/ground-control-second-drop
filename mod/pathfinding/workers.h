// This header declares a pool of worker threads (workers.cpp) that runs jobs in parallel. The
// first submitted job starts the threads.
#pragma once

namespace workers {

constexpr int maxJobs = 128;        // most jobs queued or running at once

// The function of a job: a worker or the waiting thread calls it with the submitted `argument`.
using JobFunction = void(void *argument);

// `workers::stop` ends the worker threads, waiting up to 2 seconds; only the first call acts.
// It also runs at exit, console close, Ctrl+C, or crash. Later jobs run in `workers::waitForJobs`.
void stop();

// `workers::submitJob` queues `job` with `argument` to run with the caller's floating-point modes.
// Call it from one thread only, not in a job; a full queue first runs `workers::waitForJobs`.
void submitJob(JobFunction *job, void *argument);

// `workers::waitForJobs` runs queued jobs on the calling thread too, and returns once all jobs
// are done. Do not call it in a job, which would wait for its own end.
void waitForJobs();

}
