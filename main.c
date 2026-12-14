#include "minishell.h"

int main(int argc, char *argv[])
{
    char prompt[64] = "msh> ";          // Default shell prompt
    char input[1024];
    int status = 0;

    /* Initialize shell process group, path, and signal handlers */
    setup_shell((argc > 0 && argv[0]) ? argv[0] : "./msh");

    while (1)
    {
        check_bg_jobs();                // Reap any finished background jobs before prompt

        printf("%s", prompt);
        fflush(stdout);

        /* Read command line from user; exit cleanly on EOF (Ctrl+D) */
        if (fgets(input, sizeof(input), stdin) == NULL)
        {
            printf("\n");
            break;
        }

        check_bg_jobs();

        /* Strip trailing newline and skip leading spaces */
        input[strcspn(input, "\n")] = '\0';
        char *cmd_line = input;
        while (*cmd_line == ' ' || *cmd_line == '\t')
            cmd_line++;

        if (*cmd_line == '\0')
            continue;                   // Re-display prompt if user pressed Enter on empty line

        /* Handle PS1=NEW_PROMPT customization */
        if (change_ps1(cmd_line, prompt))
            continue;

        /* Detect trailing '&' for background execution */
        int bg = 0;
        size_t len = strlen(cmd_line);
        if (cmd_line[len - 1] == '&')
        {
            bg = 1;
            cmd_line[len - 1] = '\0';
            while (len > 1 && (cmd_line[strlen(cmd_line) - 1] == ' ' ||
                               cmd_line[strlen(cmd_line) - 1] == '\t'))
            {
                cmd_line[strlen(cmd_line) - 1] = '\0';
            }
        }

        /* Execute multi-stage pipeline if '|' is present */
        if (strchr(cmd_line, '|') != NULL)
        {
            run_pipe(cmd_line, &status);
            last_status = status;
            continue;
        }

        /* Extract first word to check whether command is built-in or external */
        char first_cmd[128];
        sscanf(cmd_line, "%127s", first_cmd);

        if (is_builtin(first_cmd))
            run_builtin(cmd_line, &status);
        else
            run_external(cmd_line, bg, &status);

        last_status = status;           // Update global exit status for echo $?
    }

    return last_status;
}
