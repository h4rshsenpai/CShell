#include "jobs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>

#define MAX_JOBS 128

struct job {
    pid_t pid;
    char name[128];
    int job_num;
    int active;
    job_state_t state;
};

static struct job jobs[MAX_JOBS];
static int next_job_num = 1;

void jobs_init(void) {
    memset(jobs, 0, sizeof(jobs));
    next_job_num = 1;
}

int jobs_add(pid_t pid, const char *cmd_name) {
    for (int i = 0; i < MAX_JOBS; ++i) {
        if (!jobs[i].active) {
            jobs[i].pid = pid;
            strncpy(jobs[i].name, cmd_name ? cmd_name : "?", sizeof(jobs[i].name)-1);
            jobs[i].name[sizeof(jobs[i].name)-1] = '\0';
            jobs[i].job_num = next_job_num++;
            jobs[i].active = 1;
            jobs[i].state = JOB_RUNNING;
            return jobs[i].job_num;
        }
    }
    return -1;
}

void jobs_set_state_by_pid(pid_t pid, job_state_t st) {
    for (int i = 0; i < MAX_JOBS; ++i) {
        if (jobs[i].active && jobs[i].pid == pid) { jobs[i].state = st; return; }
    }
}

int jobs_find_index_by_jobnum(int job_num) {
    for (int i = 0; i < MAX_JOBS; ++i) if (jobs[i].active && jobs[i].job_num == job_num) return i;
    return -1;
}

int jobs_find_index_by_pid(pid_t pid) {
    for (int i = 0; i < MAX_JOBS; ++i) if (jobs[i].active && jobs[i].pid == pid) return i;
    return -1;
}

int jobs_latest_job_index(void) {
    int best = -1; int best_jobnum = -1;
    for (int i = 0; i < MAX_JOBS; ++i) {
        if (jobs[i].active && jobs[i].job_num > best_jobnum) { best_jobnum = jobs[i].job_num; best = i; }
    }
    return best;
}

pid_t jobs_get_pid_by_index(int idx) { return (idx >= 0 && idx < MAX_JOBS && jobs[idx].active) ? jobs[idx].pid : -1; }
const char *jobs_get_name_by_index(int idx) { return (idx >= 0 && idx < MAX_JOBS && jobs[idx].active) ? jobs[idx].name : NULL; }
int jobs_get_jobnum_by_index(int idx) { return (idx >= 0 && idx < MAX_JOBS && jobs[idx].active) ? jobs[idx].job_num : -1; }
job_state_t jobs_get_state_by_index(int idx) { return (idx >= 0 && idx < MAX_JOBS && jobs[idx].active) ? jobs[idx].state : JOB_RUNNING; }

size_t jobs_active_count(void) {
    size_t n = 0; for (int i = 0; i < MAX_JOBS; ++i) if (jobs[i].active) n++; return n;
}

size_t jobs_list_active(pid_t *pids, const char **names, job_state_t *states, int *job_nums, size_t max) {
    size_t n = 0;
    for (int i = 0; i < MAX_JOBS && n < max; ++i) {
        if (jobs[i].active) {
            if (pids) pids[n] = jobs[i].pid;
            if (names) names[n] = jobs[i].name;
            if (states) states[n] = jobs[i].state;
            if (job_nums) job_nums[n] = jobs[i].job_num;
            n++;
        }
    }
    return n;
}

void jobs_remove_by_pid(pid_t pid) {
    for (int i = 0; i < MAX_JOBS; ++i) if (jobs[i].active && jobs[i].pid == pid) { jobs[i].active = 0; return; }
}

void jobs_kill_all(void) {
    for (int i = 0; i < MAX_JOBS; ++i) if (jobs[i].active) kill(jobs[i].pid, SIGKILL);
}

void jobs_check_and_report(void) {
    for (int i = 0; i < MAX_JOBS; ++i) {
        if (jobs[i].active) {
            int status = 0;
            pid_t res = waitpid(jobs[i].pid, &status, WNOHANG);
            if (res == jobs[i].pid) {
                if (WIFEXITED(status)) {
                    // Match test expectation: "<cmd> & with pid <pid> exited normally"
                    printf("%s & with pid %d exited normally\n", jobs[i].name, jobs[i].pid);
                } else {
                    printf("%s & with pid %d exited abnormally\n", jobs[i].name, jobs[i].pid);
                }
                jobs[i].active = 0;
            } else if (res == 0) {
                // still running or stopped; update state via WUNTRACED/WCONTINUED peek
                int st2 = 0;
                res = waitpid(jobs[i].pid, &st2, WNOHANG | WUNTRACED | WCONTINUED);
                if (res == jobs[i].pid) {
                    if (WIFSTOPPED(st2)) jobs[i].state = JOB_STOPPED;
                    if (WIFCONTINUED(st2)) jobs[i].state = JOB_RUNNING;
                }
            }
        }
    }
}
