#include <glib.h>
#include <string.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include "evaluator.h"

static const char* DEFAULT_WINEDEBUG =
    "-all,err+module,err+actctx,err+msvcrt,err+ucrtbase,err+msvcp,"
    "err+vcruntime,err+mscoree,err+fusion,err+mshtml,err+urlmon,"
    "err+seh,err+environ,err+wow64,err+unixlib,+tid";

// initializes the config.conf file within default app directory. currently holds just the WINEDEBUG flag.
int init_config(const char* app_dir) {
    if (app_dir == NULL) {
        errno = EINVAL;
        return -1;
    }

    char* config_path = g_build_filename(app_dir, "config.conf", NULL);

    // preserve existing user edits on subsequent runs
    if (g_file_test(config_path, G_FILE_TEST_EXISTS)) {
        g_free(config_path);
        return 0;
    }

    char* content = g_strdup_printf(
        "# Wine channels for static environment errors\n"
        "WINEDEBUG=%s\n",
        DEFAULT_WINEDEBUG
    );

    GError* err = NULL;
    gboolean ok = g_file_set_contents(config_path, content, -1, &err);

    if (!ok) {
        g_printerr("Failed to create config file '%s': %s\n", config_path, err->message);
        g_error_free(err);
        g_free(content);
        g_free(config_path);
        return -1;
    }

    g_free(content);
    g_free(config_path);
    return 0;
}

// reads WINEDEBUG from <app_dir>/config.conf into out_flag.
// falls back to DEFAULT_WINEDEBUG if the file or key is missing.
int load_winedebug_config(const char* app_dir, char* out_flag, size_t max_len) {
    if (app_dir == NULL || out_flag == NULL || max_len == 0) {
        errno = EINVAL;
        return -1;
    }

    char* config_path = g_build_filename(app_dir, "config.conf", NULL);
    char* contents = NULL;
    GError* err = NULL;
    gboolean found = FALSE;

    if (g_file_get_contents(config_path, &contents, NULL, &err)) {
        char** lines = g_strsplit(contents, "\n", -1);

        for (int i = 0; lines[i] != NULL; i++) {
            char* line = g_strstrip(lines[i]);

            // Skip empty lines and comments
            if (line[0] == '\0' || line[0] == '#') {
                continue;
            }

            char* eq = strchr(line, '=');
            if (eq == NULL) {
                continue;
            }

            *eq = '\0';
            char* key = g_strstrip(line);
            char* val = g_strstrip(eq + 1);

            if (g_strcmp0(key, "WINEDEBUG") == 0 && val[0] != '\0') {
                // Strip accidental outer quotes if present
                size_t len = strlen(val);
                if (len >= 2 && ((val[0] == '"' && val[len - 1] == '"') ||
                                 (val[0] == '\'' && val[len - 1] == '\''))) {
                    val[len - 1] = '\0';
                    val++;
                }

                if (g_strlcpy(out_flag, val, max_len) >= max_len) {
                    g_strfreev(lines);
                    g_free(contents);
                    g_free(config_path);
                    errno = ENAMETOOLONG;
                    return -1;
                }

                found = TRUE;
                break;
            }
        }

        g_strfreev(lines);
        g_free(contents);
    } else {
        g_error_free(err);
    }

    g_free(config_path);

    if (!found) {
        if (g_strlcpy(out_flag, DEFAULT_WINEDEBUG, max_len) >= max_len) {
            errno = ENAMETOOLONG;
            return -1;
        }
    }

    return 0;
}

// directory initialization function, copies the prefix directory path to prefix_dir_adr.
int init_directory(char* prefix_dir_adr, char* app_dir_adr) {
    // checks XDG_DATA_HOME and falls back to ~/.local/share
    const char* data_home = g_get_user_data_dir();

    // build the parent application directory once (~/.local/share/salgam)
    char* built_app_dir = g_build_filename(data_home, "salgam", NULL);
    char* built_prefix = g_build_filename(built_app_dir, "prefix", NULL);

    // creates both app_dir and built_prefix if they do not exist
    int status = g_mkdir_with_parents(built_prefix, 0755);
    if (status != 0) {
        g_free(built_prefix);
        g_free(built_app_dir);
        return status;
    }

    if (init_config(built_app_dir) != 0) {
        g_free(built_prefix);
        g_free(built_app_dir);
        return -1;
    }

    if (g_strlcpy(prefix_dir_adr, built_prefix, PATH_MAX) >= PATH_MAX) {
        g_free(built_prefix);
        g_free(built_app_dir);
        errno = ENAMETOOLONG;
        return -1;
    }

    if (g_strlcpy(app_dir_adr, built_app_dir, PATH_MAX) >= PATH_MAX) {
        g_free(built_prefix);
        g_free(built_app_dir);
        errno = ENAMETOOLONG;
        return -1;
    }

    g_free(built_prefix);
    g_free(built_app_dir);
    return 0;
}

// saves the canonical version of a given path to the output address argument.
int store_canonical_dir(const char* prefix_dir, char* canonical_out) {
    char canonical[PATH_MAX];
    if (realpath(prefix_dir, canonical) == NULL) {
        perror("realpath");
        return -1;
    }
    if (strlen(canonical) >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return -1;
    }
    strcpy(canonical_out, canonical);
    return 0;
}

// check if the prefix contains files that prove the prefix was initialized.
int is_valid_wine_prefix(const char *prefix_dir) {
    char path[PATH_MAX];
    struct stat st;

    // check drive_c directory
    snprintf(path, sizeof(path), "%s/drive_c", prefix_dir); // write prefix_dir to the path array
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return 0;
    }

    // check non-empty system.reg
    snprintf(path, sizeof(path), "%s/system.reg", prefix_dir);
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0) {
        return 0;
    }

    return 1;
}

// Spawns a Wine command inside a specific prefix and blocks until it exits.
// Returns the child's exit code on success, or -1 on fork/exec/signal error.
// If the monitor flag is 1, stderr output of Wine processes are piped to the parent,
// and are evaluated line by line. 
// ----
// abs_prefix: canonical absolute directory path of the prefix as a string, a wine environment variable.
// dll_overrides: dll overrides as a string, a wine environment variable (or NULL).
// winedebug: WINEDEBUG flag string (accepts either "-all,..." or "WINEDEBUG=-all,...", or NULL).
// argv[]: list of all command arguments, where argv[0] should be "wine" to run wine.
// monitor: whether the cmd output will be monitored or not. 1 if monitored, everything else if not.
int run_wine_cmd(const char* abs_prefix, const char* dll_overrides, const char* winedebug, char* const argv[], int monitor) {

    // file descriptor and pipe initialization
    int pipefd[2];
    if (monitor == 1) { // do not pipe if not monitoring
        if (pipe(pipefd) == -1) {
            perror("pipe");
            return -1;
        }
    }
   
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        if (monitor == 1) {
            close(pipefd[0]);
            close(pipefd[1]);
        }
        return -1;
    }

    // child process:
    if (pid == 0) {
        if (monitor == 1) {
            close(pipefd[0]); // close the read side of the pipe
            
            // point stderr of the child process to the write side of our pipe.
            if (dup2(pipefd[1], STDERR_FILENO) == -1) {
                _exit(127);
            }

            // stderr now points to it so we don't need it
            close(pipefd[1]);
        }

        // the argument 1 allows it to set the variable even if it already exists.
        if (setenv("WINEPREFIX", abs_prefix, 1) != 0) { 
            perror("setenv WINEPREFIX");
            _exit(127);
        }

        if (dll_overrides != NULL) {
            if (setenv("WINEDLLOVERRIDES", dll_overrides, 1) != 0) {
                perror("setenv WINEDLLOVERRIDES");
                _exit(127);
            }
        }

        if (winedebug != NULL) {
            // strip "WINEDEBUG=" if caller passed the pre-prefixed buffer
            const char* dbg_val = (strncmp(winedebug, "WINEDEBUG=", 10) == 0)
                                      ? winedebug + 10
                                      : winedebug;
            if (setenv("WINEDEBUG", dbg_val, 1) != 0) {
                perror("setenv WINEDEBUG");
                _exit(127);
            }
        }

        execvp(argv[0], argv);

        // below is executed if execvp fails.
        perror(argv[0]);
        _exit(127);
    }

    // parent process:
    // TODO: catching runtime errors from winedbg.
    if (monitor == 1) {
        close(pipefd[1]); // close the write end of the pipe
        
        char read_buf[4096];
        char line_buf[4096];
        size_t line_len = 0;
        ssize_t n;

        // drain the kernel pipe buffer until write reference count reaches 0
        while ((n = read(pipefd[0], read_buf, sizeof(read_buf))) != 0) {
            if (n == -1) {
                if (errno == EINTR) {
                    continue; // interrupted by signal, retry read
                }
                perror("read");
                break;
            }

            // reassemble bytes into complete lines
            for (ssize_t i = 0; i < n; i++) {
                if (read_buf[i] == '\n') {
                    if (line_len > 0 && line_buf[line_len - 1] == '\r') {
                        line_len--;
                    }
                    line_buf[line_len] = '\0';
                    evaluate_line(line_buf);
                    line_len = 0;
                } else if (line_len < sizeof(line_buf) - 1) {
                    line_buf[line_len++] = read_buf[i];
                }
            }
        }

        // flush any trailing output that lacked a final newline before EOF
        if (line_len > 0) {
            line_buf[line_len] = '\0';
            evaluate_line(line_buf);
        }

        close(pipefd[0]);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        // ignore and continue if interrupted by signal/system call, else raise an error
        if (errno != EINTR) {
            perror("waitpid");
            return -1;
        }
    }
    
    // if it wasn't killed by a signal
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status); // return the exit code of child process
    }
    return -1;
}

// initializes the Wine prefix silently, and waits for wineserver to flush.
int wine_prefix_init(const char *canonical_dir) {

    // initialize prefix silently (skip Mono and Gecko GUI prompts)
    char *const init_argv[] = { "wineboot", "--init", NULL };
    if (run_wine_cmd(canonical_dir, "mscoree,mshtml=", NULL, init_argv, 0) != 0) {
        fprintf(stderr, "failed to initialize prefix at %s\n", canonical_dir);
        return -1;
    }

    // block until wineserver finishes writing registry hives to disk
    char *const wait_argv[] = { "wineserver", "-w", NULL };
    if (run_wine_cmd(canonical_dir, NULL, NULL, wait_argv, 0) != 0) {
        fprintf(stderr, "wineserver -w failed for %s\n", canonical_dir);
        return -1;
    }

    return 0;
}

//  Main code for Şalgam.

int main(int argc, char *argv[]) {
    
    // the prefix directory to be used.
    char prefix_dir[PATH_MAX];
    char app_dir[PATH_MAX];
    int status = -1;

    // initialize a folder for program data, and receive the directory path.
    status = init_directory(prefix_dir, app_dir);
    
    if (status != 0) { // returns 0 if succeeded
        fprintf(stderr, "init_directory: very descriptive error text\n"); return -1;
    }
    printf("initialized program data folder.\n");
    
    // the canonical path of the prefix directory, needed for wine commands
    char canonical_dir[PATH_MAX];
    // get the canonical path
    status = store_canonical_dir(prefix_dir, canonical_dir);

    if (status != 0) { // returns 0 if succeeded
        fprintf(stderr, "store_canonical_dir: very descriptive error text\n"); return -1;
    }
    
    // if ran for the first time or the prefix is not valid, initialize the prefix.
    // TODO: i'm not sure if this can damage prefixes with missing files instead of properly repairing them.
    // look into it. 
    if (!is_valid_wine_prefix(prefix_dir)) {
        status = wine_prefix_init(canonical_dir);
            if (status != 0) { // returns 0 if succeeded
                fprintf(stderr, "is_valid_wine_prefix: very descriptive error text\n"); return -1;
            }
            printf("prefix initialized.\n");
    }
    else printf("prefix already initialized.\n");
    
    // once the prefix is ready, run a wine server under that prefix,
    // executing the windows program given as an argument.

    // Şalgam called without an argument.
    // Currently just prints a warning. 
    // This probably should be translated based on locale.
    if (argc == 1) {
        fprintf(stderr, "file argument is missing.\n");
        return -1;
    }
    
    char flag_out[4096];

    if (load_winedebug_config(app_dir, flag_out, sizeof(flag_out)) != 0) 
        g_strlcpy(flag_out, DEFAULT_WINEDEBUG, sizeof(flag_out));

    // run the application using run_wine_cmd (huge flag for filtering )
    char *const program_argv[] = { "wine", argv[1], NULL };
    int app_status = run_wine_cmd(canonical_dir, NULL, flag_out, program_argv, 1);

    // if the wine program fails, print the error and quit (for now, later, we will actually handle these.)
    // TODO: currently, wineserver does not terminate if Şalgam is killed via a signal.

    // for now, simply print the output.
    // TODO: this is stupid. app_status can return false negatives/positives,
    // and is not really informative on its own.
    if (app_status != 0) {
        fprintf(stderr, "wine returned with exit code: %d\n", app_status);
    } 
    // TODO: implement handler functions that patch the errors.

    return 0;
}
