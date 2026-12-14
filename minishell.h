#ifndef MINISHELL_H
#define MINISHELL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <fcntl.h>
#include <limits.h>

/* Job states for background and stopped processes */
#define RUNNING 1
#define STOPPED 2

/* Linked list node to track background and stopped jobs */
struct job
{
    int job_id;             // Sequential job number ([1], [2], ...)
    pid_t pid;              // Process ID (and process group ID) of the job
    int state;              // Current state: RUNNING or STOPPED
    char cmd[256];          // Command string entered by the user
    struct job *next;       // Pointer to the next job in the list
};

/* Global variables shared across source files */
extern struct job *head;
extern int job_counter;
extern int last_status;
extern pid_t fg_pid;
extern pid_t shell_pgid;
extern char msh_path[PATH_MAX];
extern volatile sig_atomic_t child_done;

/* Shell setup and signal handling */
void setup_shell(char *argv0);
void sig_handler(int sig);
void chld_handler(int sig);
void check_bg_jobs(void);

/* Prompt and built-in command handlers */
int change_ps1(char *input, char *prompt);
void run_echo(char *input, int status);
int is_builtin(char *cmd);
void run_builtin(char *input, int *status);

/* Job control functions */
void add_job(pid_t pid, int state, char *cmd);
void remove_job(pid_t pid);
void show_jobs(void);
void run_fg(int *status);
void run_bg(void);

/* External command and pipeline execution */
void run_external(char *input, int bg, int *status);
void run_pipe(char *input, int *status);

#endif
