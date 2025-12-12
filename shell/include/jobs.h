#ifndef JOBS_H
#define JOBS_H

#include <sys/types.h>
#include <stddef.h>

typedef enum { JOB_RUNNING=0, JOB_STOPPED=1 } job_state_t;

// Track background/stopped jobs
void jobs_init(void);
void jobs_check_and_report(void); // check for completed jobs, print status
int jobs_add(pid_t pid, const char *cmd_name); // returns job number
void jobs_set_state_by_pid(pid_t pid, job_state_t st);
int jobs_find_index_by_jobnum(int job_num); // -1 if not found
int jobs_find_index_by_pid(pid_t pid); // -1 if not found
int jobs_latest_job_index(void); // -1 if none
pid_t jobs_get_pid_by_index(int idx);
const char *jobs_get_name_by_index(int idx);
int jobs_get_jobnum_by_index(int idx);
job_state_t jobs_get_state_by_index(int idx);
size_t jobs_active_count(void);
// For activities listing: fill arrays of active jobs; returns number filled up to max
size_t jobs_list_active(pid_t *pids, const char **names, job_state_t *states, int *job_nums, size_t max);
void jobs_remove_by_pid(pid_t pid);
void jobs_kill_all(void);

#endif // JOBS_H
