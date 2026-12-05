// This header declares a pool of worker threads (workers.c) that runs jobs in parallel, and the
// clock that measures computation time. Both sim.h and workers.c include this header, and
// workers.c includes windows.h instead of sim.h. Without the shared header, the two would need
// separate copies of the `WorkerJob` typedef.
#ifndef WORKERS_H
#define WORKERS_H

// A job that a worker thread runs, with the `argument` given to `workers_submit_job`.
typedef void WorkerJob(void *argument);

// `workers_stop` ends the worker threads, and waits up to 2 seconds for them. Only the first
// call acts; it also runs at exit, on a console close or Ctrl+C event, and on a crash. Jobs
// submitted after it run on the thread that calls `workers_wait_for_jobs`.
void workers_stop(void);

// `workers_submit_job` queues `job` to run with `argument`, and at the first call starts one
// worker thread per logical processor but one. The job runs with the floating-point modes of the
// calling thread. At most 128 jobs may be queued between two calls to `workers_wait_for_jobs`;
// more could overwrite jobs that have not run yet.
void workers_submit_job(WorkerJob *job, void *argument);
// `workers_wait_for_jobs` runs queued jobs on the calling thread too, and returns once all jobs
// are done.
void workers_wait_for_jobs(void);

// `workers_read_clock_seconds` returns the time of a high-resolution clock in seconds, from an
// arbitrary start, and is meant for measuring computation time. Only differences between two
// readings are meaningful.
double workers_read_clock_seconds(void);

// `workers_get_processor_count` returns the number of logical processors that Windows reports.
int workers_get_processor_count(void);

#endif
