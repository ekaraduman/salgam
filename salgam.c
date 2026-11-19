#include <glib.h>
#include <string.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

/* helper functions for the main program.
   these may as well be transferred to a different file. */

// directory initialization function, also copies the prefix directory path to the address given as input. 
int init_directory(char* prefix_dir_adr) {
    // Automatically checks XDG_DATA_HOME and falls back to ~/.local/share
    const char* data_home = g_get_user_data_dir();
    // Build the directory name.
    char* built_prefix = g_build_filename(data_home, "salgam", "prefix", NULL);
    
    // returns 0 on success (created or already exists)
    int status = g_mkdir_with_parents(built_prefix, 0755); // 0755: default permissions

    // duplicate the prefix directory to input address.
    if (g_strlcpy(prefix_dir_adr, built_prefix, PATH_MAX) >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return -1;
    }

    g_free(built_prefix);
    return status;
}

// saves the canonical version of a path to the output address argument.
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
int run_wine_cmd(const char* abs_prefix, const char* dll_overrides, char* const argv[]) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return -1;
    }

    // child process:
    if (pid == 0) {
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

        execvp(argv[0], argv);

        // below is executed if execvp fails.
        perror(argv[0]);
        _exit(127);
    }

    // parent process:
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
    if (run_wine_cmd(canonical_dir, "mscoree,mshtml=", init_argv) != 0) {
        fprintf(stderr, "failed to initialize prefix at %s\n", canonical_dir);
        return -1;
    }

    // block until wineserver finishes writing registry hives to disk
    char *const wait_argv[] = { "wineserver", "-w", NULL };
    if (run_wine_cmd(canonical_dir, NULL, wait_argv) != 0) {
        fprintf(stderr, "wineserver -w failed for %s\n", canonical_dir);
        return -1;
    }

    return 0;
}

//  Main code for Şalgam.

int main(int argc, char *argv[]) {
    
    // the prefix directory to be used.
    char prefix_dir[PATH_MAX];
    int status = -1;

    // initialize a folder for program data, and receive the directory path.
    status = init_directory(prefix_dir);
    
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
    // run the application using run_wine_cmd
    char *const program_argv[] = { "wine" , argv[1], NULL };
    int app_status = run_wine_cmd(canonical_dir, NULL, program_argv);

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
