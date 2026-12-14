#include "minishell.h"

struct job *head = NULL;                // Head pointer of the active job list
int job_counter = 0;                    // Counter to assign unique job numbers
int last_status = 0;                    // Exit status of the most recently executed command
pid_t fg_pid = 0;                       // PID of the current foreground process (0 if none)
pid_t shell_pgid = 0;                   // Process group ID of the minishell itself
char msh_path[PATH_MAX] = "./msh";      // Full path of the msh executable (for echo $SHELL)
volatile sig_atomic_t child_done = 0;   // Flag set by SIGCHLD handler when a child changes state

/* Convert raw waitpid() status into a standard shell exit code */
static int get_exit_code(int st)
{
    if (WIFEXITED(st))
        return WEXITSTATUS(st);         // Normal exit code (0-255)
    if (WIFSIGNALED(st))
        return 128 + WTERMSIG(st);      // Terminated by signal (128 + signal number)
    if (WIFSTOPPED(st))
        return 128 + WSTOPSIG(st);      // Stopped by signal (e.g., Ctrl+Z -> 128 + SIGTSTP)
    return 1;
}

/* Forward SIGINT (Ctrl+C) and SIGTSTP (Ctrl+Z) to the foreground process group */
void sig_handler(int sig)
{
    if (fg_pid > 0)
    {
        kill(-fg_pid, sig);             // Negative PID sends signal to entire process group
    }
    else if (sig == SIGINT)
    {
        write(STDOUT_FILENO, "\n", 1);  // Print newline if Ctrl+C pressed at empty prompt
    }
}

/* Async-signal-safe handler notifying the main loop that a child terminated/stopped */
void chld_handler(int sig)
{
    (void)sig;
    child_done = 1;
}

/* Initialize shell executable path, terminal process group, and signal handlers */
void setup_shell(char *argv0)
{
    /* Resolve and store the absolute path of the msh executable */
    if (argv0 && realpath(argv0, msh_path) == NULL)
    {
        strncpy(msh_path, argv0, sizeof(msh_path) - 1);
        msh_path[sizeof(msh_path) - 1] = '\0';
    }

    /* Ensure the shell is in the foreground process group of the terminal */
    shell_pgid = getpgrp();
    while (tcgetpgrp(STDIN_FILENO) != shell_pgid)
        kill(-shell_pgid, SIGTTIN);

    /* Register custom handlers for Ctrl+C (SIGINT) and Ctrl+Z (SIGTSTP) */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sig_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;           // Restart interrupted system calls like fgets()
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTSTP, &sa, NULL);

    /* Ignore terminal background read/write signals so shell does not stop on tcsetpgrp() */
    signal(SIGTTOU, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);

    /* Register SIGCHLD handler to reap finished background processes */
    struct sigaction sa_chld;
    memset(&sa_chld, 0, sizeof(sa_chld));
    sa_chld.sa_handler = chld_handler;
    sigemptyset(&sa_chld.sa_mask);
    sa_chld.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &sa_chld, NULL);
}

/* Validate and update prompt when user enters PS1=NEW_PROMPT (no spaces allowed) */
int change_ps1(char *input, char *prompt)
{
    if (strncmp(input, "PS1=", 4) != 0)
        return 0;                       // Not a PS1 assignment; treat as normal command

    char *val = input + 4;
    if (*val == '\0')
    {
        printf("Error: empty prompt\n");
        return 1;
    }
    if (strchr(val, ' ') != NULL || strchr(val, '\t') != NULL)
    {
        printf("Error: space not allowed in PS1\n");
        return 1;
    }

    snprintf(prompt, 64, "%s> ", val);  // Update prompt string
    return 1;
}

/* Handle echo command including special variables $?, $$, and $SHELL */
void run_echo(char *input, int status)
{
    char *arg = strchr(input, ' ');
    if (arg == NULL)
    {
        printf("\n");
        return;
    }
    while (*arg == ' ' || *arg == '\t')
        arg++;

    if (*arg == '\0')
        printf("\n");
    else if (strcmp(arg, "$?") == 0)
        printf("%d\n", status);         // Exit status of last executed command
    else if (strcmp(arg, "$$") == 0)
        printf("%d\n", getpid());       // PID of the minishell process
    else if (strcmp(arg, "$SHELL") == 0)
        printf("%s\n", msh_path);       // Executable path of minishell
    else
        printf("%s\n", arg);            // Regular string output
}

/* Check whether a command is handled internally by the shell */
int is_builtin(char *cmd)
{
    if (strcmp(cmd, "cd") == 0 ||
        strcmp(cmd, "pwd") == 0 ||
        strcmp(cmd, "echo") == 0 ||
        strcmp(cmd, "exit") == 0 ||
        strcmp(cmd, "jobs") == 0 ||
        strcmp(cmd, "fg") == 0 ||
        strcmp(cmd, "bg") == 0)
        return 1;
    return 0;
}

/* Insert a new background or stopped job at the front of the linked list */
void add_job(pid_t pid, int state, char *cmd)
{
    struct job *n = malloc(sizeof(struct job));
    if (!n)
        return;

    n->job_id = ++job_counter;
    n->pid = pid;
    n->state = state;
    strncpy(n->cmd, cmd, sizeof(n->cmd) - 1);
    n->cmd[sizeof(n->cmd) - 1] = '\0';
    n->next = head;
    head = n;
}

/* Remove a completed job from the linked list and free its memory */
void remove_job(pid_t pid)
{
    struct job *curr = head, *prev = NULL;
    while (curr)
    {
        if (curr->pid == pid)
        {
            if (prev)
                prev->next = curr->next;
            else
                head = curr->next;
            free(curr);
            if (head == NULL)
                job_counter = 0;        // Reset counter when no active jobs remain
            return;
        }
        prev = curr;
        curr = curr->next;
    }
}

/* Reap terminated background processes without blocking and print their exit status */
void check_bg_jobs(void)
{
    if (!child_done)
        return;
    child_done = 0;

    int st;
    pid_t pid;
    while ((pid = waitpid(-1, &st, WNOHANG | WUNTRACED)) > 0)
    {
        struct job *j = head;
        while (j && j->pid != pid)
            j = j->next;

        if (WIFEXITED(st) || WIFSIGNALED(st))
        {
            if (j)
            {
                printf("\n[%d] Done (status %d) %s [%d]\n",
                       j->job_id, get_exit_code(st), j->cmd, j->pid);
                fflush(stdout);
                remove_job(pid);
            }
        }
        else if (WIFSTOPPED(st) && j)
        {
            j->state = STOPPED;
        }
    }
}

/* Print all currently running or stopped background jobs */
void show_jobs(void)
{
    struct job *curr = head;
    while (curr)
    {
        printf("[%d] %-8s %s [%d]\n",
               curr->job_id,
               (curr->state == STOPPED) ? "Stopped" : "Running",
               curr->cmd,
               curr->pid);
        curr = curr->next;
    }
}

/* Bring the most recent background/stopped job to the foreground */
void run_fg(int *status)
{
    if (!head)
    {
        printf("fg: no current job\n");
        return;
    }

    struct job *j = head;
    pid_t pid = j->pid;
    char cmd_copy[256];
    strcpy(cmd_copy, j->cmd);

    fg_pid = pid;
    tcsetpgrp(STDIN_FILENO, pid);       // Hand terminal control to the job
    kill(-pid, SIGCONT);                // Resume process if it was stopped

    printf("%s %d\n", cmd_copy, pid);
    fflush(stdout);

    int st = 0;
    waitpid(pid, &st, WUNTRACED);       // Wait until job finishes or stops again

    tcsetpgrp(STDIN_FILENO, shell_pgid);// Return terminal control back to minishell
    fg_pid = 0;

    if (WIFSTOPPED(st))
    {
        j->state = STOPPED;             // Keep job in list if stopped again with Ctrl+Z
        printf("\nStopped %s [%d]\n", cmd_copy, pid);
        *status = get_exit_code(st);
    }
    else
    {
        remove_job(pid);                // Remove job once it terminates
        *status = get_exit_code(st);
    }
}

/* Resume the most recent stopped job in the background */
void run_bg(void)
{
    struct job *curr = head;
    while (curr && curr->state != STOPPED)
        curr = curr->next;

    if (!curr)
    {
        printf("bg: no stopped jobs\n");
        return;
    }

    kill(-curr->pid, SIGCONT);          // Send continue signal without taking terminal
    curr->state = RUNNING;
    printf("[%d]+ %s &\n", curr->job_id, curr->cmd);
}

/* Execute built-in commands directly in the parent shell process */
void run_builtin(char *input, int *status)
{
    if (strncmp(input, "cd", 2) == 0 && (input[2] == ' ' || input[2] == '\0'))
    {
        char *dir = input + 2;
        while (*dir == ' ')
            dir++;
        if (*dir == '\0')
            dir = getenv("HOME");       // Default to HOME directory if no path given

        if (!dir || chdir(dir) != 0)
        {
            perror("cd");
            *status = 1;
        }
        else
            *status = 0;
    }
    else if (strcmp(input, "pwd") == 0)
    {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)))
        {
            printf("%s\n", cwd);
            *status = 0;
        }
        else
        {
            perror("pwd");
            *status = 1;
        }
    }
    else if (strncmp(input, "echo", 4) == 0 && (input[4] == ' ' || input[4] == '\0'))
    {
        run_echo(input, *status);
        *status = 0;
    }
    else if (strcmp(input, "jobs") == 0)
    {
        show_jobs();
        *status = 0;
    }
    else if (strcmp(input, "fg") == 0)
    {
        run_fg(status);
    }
    else if (strcmp(input, "bg") == 0)
    {
        run_bg();
        *status = 0;
    }
    else if (strcmp(input, "exit") == 0)
    {
        exit(*status);                  // Terminate the shell with last exit status
    }
}

/* Fork and execute external commands in foreground or background (&) */
void run_external(char *input, int bg, int *status)
{
    char copy[1024];
    strcpy(copy, input);

    /* Tokenize command string into NULL-terminated argument array */
    char *args[64];
    int i = 0;
    char *tok = strtok(copy, " \t");
    while (tok && i < 63)
    {
        args[i++] = tok;
        tok = strtok(NULL, " \t");
    }
    args[i] = NULL;
    if (!args[0])
        return;

    pid_t pid = fork();
    if (pid < 0)
    {
        perror("fork");
        *status = 1;
        return;
    }

    if (pid == 0)
    {
        /* Child process: create its own process group and restore default signals */
        setpgid(0, 0);
        signal(SIGINT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        execvp(args[0], args);          // Replace child image with target executable
        perror("execvp");
        exit(127);
    }

    /* Parent process: set child process group to avoid race conditions */
    setpgid(pid, pid);

    if (bg)
    {
        /* Background execution: record job and return prompt immediately */
        add_job(pid, RUNNING, input);
        printf("[%d] %d\n", head->job_id, pid);
        *status = 0;
        return;
    }

    /* Foreground execution: give terminal to child and wait for completion or stop */
    fg_pid = pid;
    tcsetpgrp(STDIN_FILENO, pid);

    int st = 0;
    waitpid(pid, &st, WUNTRACED);

    tcsetpgrp(STDIN_FILENO, shell_pgid);// Reclaim terminal for the shell
    fg_pid = 0;

    if (WIFSTOPPED(st))
    {
        add_job(pid, STOPPED, input);   // Save stopped process when Ctrl+Z is pressed
        printf("\nStopped %s [%d]\n", input, pid);
    }
    *status = get_exit_code(st);
}

/* Create N-1 pipes and N child processes to execute multi-stage pipelines */
void run_pipe(char *input, int *status)
{
    char copy[1024];
    strcpy(copy, input);

    /* Split pipeline into individual command segments separated by '|' */
    char *cmds[16];
    int n = 0;
    char *p = strtok(copy, "|");
    while (p && n < 16)
    {
        while (*p == ' ')
            p++;
        cmds[n++] = p;
        p = strtok(NULL, "|");
    }

    /* Create n - 1 pipes connecting adjacent commands */
    int fd[15][2];
    for (int i = 0; i < n - 1; i++)
    {
        if (pipe(fd[i]) < 0)
        {
            perror("pipe");
            return;
        }
    }

    pid_t pids[16];
    for (int i = 0; i < n; i++)
    {
        pid_t pid = fork();
        if (pid == 0)
        {
            signal(SIGINT, SIG_DFL);
            signal(SIGTSTP, SIG_DFL);

            /* Redirect stdin from previous pipe and stdout to next pipe */
            if (i > 0)
                dup2(fd[i - 1][0], STDIN_FILENO);
            if (i < n - 1)
                dup2(fd[i][1], STDOUT_FILENO);

            /* Close all pipe file descriptors in the child */
            for (int j = 0; j < n - 1; j++)
            {
                close(fd[j][0]);
                close(fd[j][1]);
            }

            char *args[32];
            int k = 0;
            char *tok = strtok(cmds[i], " \t");
            while (tok && k < 31)
            {
                args[k++] = tok;
                tok = strtok(NULL, " \t");
            }
            args[k] = NULL;

            execvp(args[0], args);
            perror("execvp");
            exit(127);
        }
        pids[i] = pid;
    }

    /* Parent closes all pipe ends so children receive EOF properly */
    for (int j = 0; j < n - 1; j++)
    {
        close(fd[j][0]);
        close(fd[j][1]);
    }

    /* Wait for all pipeline stages and capture exit status of the last command */
    int last_st = 0;
    for (int i = 0; i < n; i++)
    {
        int st;
        waitpid(pids[i], &st, 0);
        if (i == n - 1)
            last_st = st;
    }
    *status = get_exit_code(last_st);
}
