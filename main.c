/*
 * main.c - gshell, the Gaucho Shell
 *
 * This is the only file you edit and submit. main() and the prompt loop
 * are done for you. Every other function below has a comment describing
 * what it does. Work through the checkpoints in the writeup in order:
 *
 *   Checkpoint 1: tokenize, parse_pipeline, and the exit built-in
 *   Checkpoint 2: run_command and run_pipeline for a single command
 *   Checkpoint 3: input and output redirection
 *   Checkpoint 4: pipelines
 */

#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/** The longest input line is 100 characters, plus 1 for the '\0' */
#define MAX_LINE 101

/** A 100-character line has at most 50 whitespace-separated tokens */
#define MAX_TOKENS 50

/** A pipeline can never have more commands than the line has tokens */
#define MAX_COMMANDS MAX_TOKENS

/**
 * One command of a pipeline. For example, the line
 *
 *     /bin/sort -r < in.txt | /usr/bin/head -n 3
 *
 * is a pipeline of two commands. The first has argv {"/bin/sort", "-r",
 * NULL}, input_file "in.txt", and output_file NULL.
 */
typedef struct {
    /** The executable path and its arguments, followed by NULL (as execve expects) */
    char *argv[MAX_TOKENS + 1];
    /** The file named after <, or NULL if the command has no input redirection */
    char *input_file;
    /** The file named after >, or NULL if the command has no output redirection */
    char *output_file;
} command_t;

/**
 * Splits `line` into its whitespace-separated tokens and stores a pointer
 * to each one in `tokens`. Changes the contents of `line`.
 *
 * Returns the number of tokens.
 *
 * __attribute__((unused)) stops the compiler from warning that a function
 * is never called. You can remove it once you call the function.
 */

static int tokenize(char *line, char *tokens[]) {
    int count = 0;
    char *saveptr = NULL;
    char *token = strtok_r(line, " \t\n\r\f\v", &saveptr);

    while (token != NULL) {
        tokens[count] = token;
        token = strtok_r(NULL, " \t\n\r\f\v", &saveptr);
	count++;
    }

    return count;
}

/**
 * Groups `tokens` into the commands of a pipeline and fills in one
 * command_t per command in `commands`.
 *
 * Returns the number of commands, or -1 if the tokens are not a valid
 * pipeline.
 */

static int parse_pipeline(char *tokens[], int num_tokens, command_t commands[]) {
    if (num_tokens == 0) {
        return -1;
    }

    int command_index = 0;
    int argc = 0;

    commands[command_index] = (command_t){0};

    for (int i = 0; i < num_tokens; i++) {
        char *token = tokens[i];

	if (strcmp(token, "|") == 0) {
	    if (argc == 0) {
	        return -1;
	    }

	    commands[command_index].argv[argc] = NULL;

	    command_index++;
	    commands[command_index] = (command_t){0};
	    argc = 0;
	} else if (strcmp(token, "<") == 0 || strcmp(token, ">") == 0) {
	    int is_input = (strcmp(token, "<") == 0);

	    if (i+1 >= num_tokens) {
	        return -1;
	    }

	    char *filename = tokens[i + 1];

	    if (strcmp(filename, "<") == 0 || strcmp(filename, ">") == 0 || strcmp(filename, "|") == 0) {
	        return -1;
	    }

	    if (is_input) {
	        if (commands[command_index].input_file != NULL) {
		    return -1;
		}
		commands[command_index].input_file = filename;
	    } else {
	        if (commands[command_index].output_file != NULL) {
		    return -1;
		}
		commands[command_index].output_file = filename;
	    }

	    i++;
	} else {
	    commands[command_index].argv[argc] = token;
	    argc++;
	}
    }

    if (argc == 0) {
        return -1;
    }

    commands[command_index].argv[argc] = NULL;

    return command_index + 1;
}

/**
 * Starts `cmd` in a child process. The child reads its standard input
 * from `in_fd` and writes its standard output to `out_fd`, unless the
 * command redirects them to a file. Does not wait for the child.
 *
 * Returns the child's process ID, or -1 if no child was started.
 */

extern char **environ;

static pid_t run_command(command_t *cmd, int in_fd, int out_fd) {
    pid_t pid = fork();

    if (pid == -1) {
        perror("fork");
	return -1;
    }

    if (pid == 0) {
        if (in_fd != STDIN_FILENO) {
	    if (dup2(in_fd, STDIN_FILENO) == -1) {
	        perror("dup2");
		_exit(1);
	    }
	}

	if (out_fd != STDOUT_FILENO) {
	    if (dup2(out_fd, STDOUT_FILENO) == -1) {
	        perror("dup2");
		_exit(1);
	    }
	}

	if (in_fd > STDERR_FILENO) {
	    close(in_fd);
	}

	if (out_fd > STDERR_FILENO && out_fd != in_fd) {
	    close(out_fd);
	}

	if (cmd->input_file != NULL) {
	    int fd = open(cmd->input_file, O_RDONLY);

	    if (fd == -1) {
	        perror(cmd->input_file);
		_exit(1);
	    }

	    if (fd != STDIN_FILENO) {
	        if (dup2(fd, STDIN_FILENO) == -1) {
		    perror("dup2");
		    _exit(1);
		}
		close(fd);
	    }
	}

	if (cmd->output_file != NULL) {
	    int fd = open(cmd->output_file, O_WRONLY | O_CREAT | O_TRUNC, 0666);

	    if (fd == -1) {
	        perror(cmd->output_file);
		_exit(1);
	    }

	    if (fd != STDOUT_FILENO) {
	        if (dup2(fd, STDOUT_FILENO) == -1) {
		    perror("dup2");
		    _exit(1);
		}
		close(fd);
	    }
	}

	execve(cmd->argv[0], cmd->argv, environ);

	perror(cmd->argv[0]);
	_exit(1);
    }

    return pid;
}

/**
 * Runs the `num_commands` commands of a pipeline, with each command's
 * standard output connected to the next command's standard input. Then
 * waits for all of them and prints each one's exit status, in order.
 */

static void run_pipeline(command_t commands[], int num_commands) {
    pid_t pids[MAX_COMMANDS];
    int statuses[MAX_COMMANDS];
    int collected[MAX_COMMANDS] = {0};

    int started = 0;
    int in_fd = STDIN_FILENO;

    for (int i = 0; i < num_commands; i++) {
        int pipe_fds[2];
	int has_next = (i < num_commands - 1);
	int out_fd = STDOUT_FILENO;

	if (has_next) {
	    if (pipe(pipe_fds) == -1) {
	        perror("pipe");
		break;
	    }

	    if (fcntl(pipe_fds[0], F_SETFD, FD_CLOEXEC) == -1) {
	        perror("fcntl");
		close(pipe_fds[0]);
		close(pipe_fds[1]);
		break;
	    }

	    out_fd = pipe_fds[1];
	}

	pid_t pid = run_command(&commands[i], in_fd, out_fd);

	if (in_fd != STDIN_FILENO) {
	    close(in_fd);
	}
	in_fd = STDIN_FILENO;

	if (has_next) {
	    close(pipe_fds[1]);
	}

	if (pid == -1) {
	    if (has_next) {
	        close(pipe_fds[0]);
	    }
	    break;
	}

	pids[started] = pid;
	started++;

	if (has_next) {
	    in_fd = pipe_fds[0];
	}
    }

    if (in_fd != STDIN_FILENO) {
        close(in_fd);
    }

    for (int i = 0; i < started; i++) {
        if (waitpid(pids[i], &statuses[i], 0) == -1) {
	    perror("waitpid");
	} else {
	    collected[i] = 1;
	}
    }

    for (int i = 0; i < started; i++) {
        if (!collected[i]) {
	    continue;
	}

	int exit_status;

	if (WIFEXITED(statuses[i])) {
	    exit_status = WEXITSTATUS(statuses[i]);
	} else if (WIFSIGNALED(statuses[i])) {
	    exit_status = 128 + WTERMSIG(statuses[i]);
	} else {
	    continue;
	}

	printf("exit status: %d\n", exit_status);
    }
}

/**
 * Runs one line of input: either the exit built-in, or a pipeline of
 * commands. Prints "Invalid command" to stderr if the line is not a valid
 * pipeline.
 */
static void parse_and_run_command(char *line) {
    char *tokens[MAX_TOKENS];
    command_t commands[MAX_COMMANDS];

    int num_tokens = tokenize(line, tokens);

    if (num_tokens == 1 && strcmp(tokens[0], "exit") == 0) {
        exit(0);
    }

    int num_commands = parse_pipeline(tokens, num_tokens, commands);

    if (num_commands == -1) {
        fprintf(stderr, "Invalid command\n");
	return;
    }

    run_pipeline(commands, num_commands);
}

int main(void) {
    char line[MAX_LINE];

    while (1) {
        printf("> ");
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) == NULL)
            break;
        // fgets keeps the '\n' at the end of the line. strcspn(line, "\n")
        // returns the index of the first '\n' in line (or of the final '\0'
        // if there is none), so this replaces the newline with '\0'.
        line[strcspn(line, "\n")] = '\0';
        parse_and_run_command(line);
    }

    return 0;
}
