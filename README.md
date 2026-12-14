# Minishell

Description:
The Minishell project is a C-based Unix command-line interpreter (`msh`) that executes built-in and external commands, supports multi-stage pipelines, manages foreground and background jobs, and forwards terminal signals across process groups[cite: 10, 11, 12].
Key Features:
* Runs external programs in the foreground or background (`&`) using `fork()`, `execvp()`, and process groups
* Executes multi-stage pipelines (`|`) by chaining child processes with `pipe()` and `dup2()`
* Supports built-in commands (`cd`, `pwd`, `echo`, `jobs`, `fg`, `bg`, `exit`) and special variables (`$?`, `$$`, `$SHELL`)
* Allows custom prompt updates via `PS1=NEW_PROMPT` without spaces
* Handles job control and signal forwarding.
