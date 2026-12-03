#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "evaluator.h"

#define MAX_REPAIR_ATTEMPTS 5
#define ACTION_MAX          32
#define PAYLOAD_MAX         512

static const char* DEFAULT_WINEDEBUG =
    "-all,err+module,err+actctx,err+msvcrt,err+ucrtbase,err+msvcp,"
    "err+vcruntime,err+mscoree,err+fusion,err+mshtml,err+urlmon,"
    "err+seh,err+environ,err+wow64,err+unixlib,+pid,+tid";

typedef struct {
    char category[CATEGORY_MAX];
    GPatternSpec* target_glob;
    char status[STATUS_MAX];
    char action[ACTION_MAX];
    char payload[PAYLOAD_MAX];
} SolutionRule;

typedef struct {
    bool found;
    bool is_automated;
    char action[ACTION_MAX];
    char payload[PAYLOAD_MAX];
} Solution;

static GArray* g_solution_rules = NULL;

int run_wine_cmd(const char* abs_prefix, const char* dll_overrides,
                 const char* winedebug, char* const argv[], int monitor, bool verbose);

void reclaim_wineserver(const char* abs_prefix) {
    if (abs_prefix == NULL) return;

    pid_t pid = fork();
    if (pid == 0) {
        if (setenv("WINEPREFIX", abs_prefix, 1) != 0) {
            _exit(127);
        }

        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }

        char* const kill_argv[] = { "wineserver", "-k", NULL };
        execvp(kill_argv[0], kill_argv);
        _exit(127);
    } else if (pid > 0) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }

    char* const wait_argv[] = { "wineserver", "-w", NULL };
    run_wine_cmd(abs_prefix, NULL, NULL, wait_argv, 0, false);
}

int init_config(const char* app_dir) {
    if (app_dir == NULL) {
        errno = EINVAL;
        return -1;
    }

    char* config_path = g_build_filename(app_dir, "config.conf", NULL);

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

void free_solution_rules(void) {
    if (g_solution_rules == NULL) return;
    for (guint i = 0; i < g_solution_rules->len; i++) {
        SolutionRule* rule = &g_array_index(g_solution_rules, SolutionRule, i);
        if (rule->target_glob != NULL) {
            g_pattern_spec_free(rule->target_glob);
        }
    }
    g_array_free(g_solution_rules, TRUE);
    g_solution_rules = NULL;
}

bool load_solution_rules(const char* app_dir) {
    free_solution_rules();
    g_solution_rules = g_array_new(FALSE, TRUE, sizeof(SolutionRule));

    char* path = g_build_filename(app_dir, "solutions.conf", NULL);
    char* contents = NULL;
    if (!g_file_get_contents(path, &contents, NULL, NULL)) {
        g_free(path);
        return false;
    }

    char** lines = g_strsplit(contents, "\n", -1);
    for (int i = 0; lines[i] != NULL; i++) {
        char* line = g_strstrip(lines[i]);
        if (line[0] == '\0' || line[0] == '#') continue;

        char** cols = g_strsplit(line, "|", 5);
        if (g_strv_length(cols) == 5) {
            char* s_cat     = g_strstrip(cols[0]);
            char* s_glob    = g_strstrip(cols[1]);
            char* s_status  = g_strstrip(cols[2]);
            char* s_action  = g_strstrip(cols[3]);
            char* s_payload = g_strstrip(cols[4]);

            SolutionRule rule = {0};
            g_strlcpy(rule.category, s_cat, sizeof(rule.category));

            char* lower_glob = g_ascii_strdown(s_glob, -1);
            rule.target_glob = g_pattern_spec_new(lower_glob);
            g_free(lower_glob);

            g_strlcpy(rule.status, s_status, sizeof(rule.status));
            for (size_t k = 0; rule.status[k]; k++) {
                rule.status[k] = (char)g_ascii_tolower(rule.status[k]);
            }

            g_strlcpy(rule.action, s_action, sizeof(rule.action));
            for (size_t k = 0; rule.action[k]; k++) {
                rule.action[k] = (char)g_ascii_tolower(rule.action[k]);
            }

            g_strlcpy(rule.payload, s_payload, sizeof(rule.payload));
            g_array_append_val(g_solution_rules, rule);
        }
        g_strfreev(cols);
    }

    g_strfreev(lines);
    g_free(contents);
    g_free(path);
    return g_solution_rules->len > 0;
}

Solution resolve_solution(const ConfirmedError* err) {
    Solution sol = {0};
    if (err == NULL || g_solution_rules == NULL) {
        return sol;
    }

    for (guint i = 0; i < g_solution_rules->len; i++) {
        const SolutionRule* rule = &g_array_index(g_solution_rules, SolutionRule, i);

        bool cat_ok = (strcmp(rule->category, "*") == 0) ||
                      (strcmp(rule->category, err->category) == 0);
        if (!cat_ok) continue;

        bool status_ok = (strcmp(rule->status, "*") == 0) ||
                         (err->status[0] != '\0' && strcmp(rule->status, err->status) == 0);
        if (!status_ok) continue;

        if (!g_pattern_spec_match_string(rule->target_glob, err->target)) {
            continue;
        }

        sol.found = true;
        g_strlcpy(sol.action, rule->action, sizeof(sol.action));
        g_strlcpy(sol.payload, rule->payload, sizeof(sol.payload));
        sol.is_automated = (strcmp(rule->action, "winetricks") == 0 ||
                            strcmp(rule->action, "override") == 0);
        return sol;
    }

    sol.found = false;
    sol.is_automated = false;
    g_strlcpy(sol.action, "unresolved", sizeof(sol.action));
    g_strlcpy(sol.payload, "No matching rule in solutions.conf", sizeof(sol.payload));
    return sol;
}

bool apply_solution(const char* canonical_dir, const Solution* sol,
                    char* dll_overrides, size_t overrides_size) {
    if (strcmp(sol->action, "winetricks") == 0) {
        printf("salgam: installing '%s' via winetricks...\n", sol->payload);

        char** verbs = g_strsplit(sol->payload, " ", -1);
        guint n_verbs = g_strv_length(verbs);
        char** wt_argv = g_new0(char*, n_verbs + 3);
        wt_argv[0] = "winetricks";
        wt_argv[1] = "-q";
        for (guint i = 0; i < n_verbs; i++) {
            wt_argv[i + 2] = verbs[i];
        }

        int rc = run_wine_cmd(canonical_dir, "winemenubuilder.exe=d", NULL, wt_argv, 0, false);
        g_free(wt_argv);
        g_strfreev(verbs);

        reclaim_wineserver(canonical_dir);
        return rc == 0;
    }

    if (strcmp(sol->action, "override") == 0) {
        printf("salgam: applying DLL override '%s'...\n", sol->payload);
        if (dll_overrides[0] != '\0') {
            g_strlcat(dll_overrides, ";", overrides_size);
        }
        return g_strlcat(dll_overrides, sol->payload, overrides_size) < overrides_size;
    }

    return false;
}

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

            if (line[0] == '\0' || line[0] == '#') {
                continue;
            }

            char* eq = strchr(line, '=');
            if (eq == NULL) {
                continue;
            }

            *eq = '\0';
            char* key = g_strstrip(line);
            if (g_str_has_prefix(key, "export") &&
                (key[6] == ' ' || key[6] == '\t')) {
                key = g_strstrip(key + 6);
            }

            if (g_strcmp0(key, "WINEDEBUG") != 0) {
                continue;
            }

            char* val = g_strstrip(eq + 1);

            if (val[0] == '"' || val[0] == '\'') {
                char quote = val[0];
                char* end_quote = strchr(val + 1, quote);
                if (end_quote != NULL) {
                    *end_quote = '\0';
                    val = val + 1;
                }
            } else {
                char* comment = strchr(val, '#');
                if (comment != NULL) {
                    *comment = '\0';
                }
                val = g_strstrip(val);
            }

            if (g_strlcpy(out_flag, val, max_len) >= max_len) {
                g_strfreev(lines);
                g_free(contents);
                g_free(config_path);
                errno = ENAMETOOLONG;
                return -1;
            }

            found = TRUE;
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

int init_directory(char* prefix_dir_adr, char* app_dir_adr) {
    const char* data_home = g_get_user_data_dir();

    char* built_app_dir = g_build_filename(data_home, "salgam", NULL);
    char* built_prefix = g_build_filename(built_app_dir, "prefix", NULL);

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

int is_valid_wine_prefix(const char *prefix_dir) {
    char path[PATH_MAX];
    struct stat st;

    snprintf(path, sizeof(path), "%s/drive_c", prefix_dir);
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return 0;
    }

    snprintf(path, sizeof(path), "%s/system.reg", prefix_dir);
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0) {
        return 0;
    }

    return 1;
}

static void process_stderr_line(const char* line, bool verbose) {
    const char* matched_role = evaluate_line(line);
    if (!verbose) return;

    if (matched_role != NULL) {
        fprintf(stderr, "[CAUGHT:%s] %s\n", matched_role, line);
    } else {
        fprintf(stderr, "%s\n", line);
    }
}

int run_wine_cmd(const char* abs_prefix, const char* dll_overrides,
                 const char* winedebug, char* const argv[], int monitor, bool verbose) {
    int pipefd[2];
    if (monitor == 1) {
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

    if (pid == 0) {
        if (monitor == 1) {
            close(pipefd[0]);
            if (dup2(pipefd[1], STDERR_FILENO) == -1) {
                _exit(127);
            }
            close(pipefd[1]);
        }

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
            const char* dbg_val = (strncmp(winedebug, "WINEDEBUG=", 10) == 0)
                                      ? winedebug + 10
                                      : winedebug;
            if (setenv("WINEDEBUG", dbg_val, 1) != 0) {
                perror("setenv WINEDEBUG");
                _exit(127);
            }
        }

        execvp(argv[0], argv);
        perror(argv[0]);
        _exit(127);
    }

    if (monitor == 1) {
        close(pipefd[1]);

        char read_buf[4096];
        char line_buf[4096];
        size_t line_len = 0;
        ssize_t n;

        while ((n = read(pipefd[0], read_buf, sizeof(read_buf))) != 0) {
            if (n == -1) {
                if (errno == EINTR) {
                    continue;
                }
                perror("read");
                break;
            }

            for (ssize_t i = 0; i < n; i++) {
                if (read_buf[i] == '\n') {
                    if (line_len > 0 && line_buf[line_len - 1] == '\r') {
                        line_len--;
                    }
                    line_buf[line_len] = '\0';
                    process_stderr_line(line_buf, verbose);
                    line_len = 0;
                } else if (line_len < sizeof(line_buf) - 1) {
                    line_buf[line_len++] = read_buf[i];
                }
            }
        }

        if (line_len > 0) {
            line_buf[line_len] = '\0';
            process_stderr_line(line_buf, verbose);
        }

        close(pipefd[0]);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            perror("waitpid");
            return -1;
        }
    }

    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return -1;
}

int wine_prefix_init(const char *canonical_dir) {
    char *const init_argv[] = { "wineboot", "--init", NULL };
    if (run_wine_cmd(canonical_dir, "mscoree,mshtml,winemenubuilder.exe=", NULL, init_argv, 0, false) != 0) {
        fprintf(stderr, "failed to initialize prefix at %s\n", canonical_dir);
        return -1;
    }

    char *const wait_argv[] = { "wineserver", "-w", NULL };
    if (run_wine_cmd(canonical_dir, NULL, NULL, wait_argv, 0, false) != 0) {
        fprintf(stderr, "wineserver -w failed for %s\n", canonical_dir);
        return -1;
    }

    return 0;
}

static bool is_same_error(const ConfirmedError* a, const ConfirmedError* b) {
    return strcmp(a->category, b->category) == 0 &&
           strcmp(a->target, b->target) == 0 &&
           strcmp(a->status, b->status) == 0;
}

// Shows a blocking GUI pop-up window with an OK button (for hints and errors).
static void show_popup_dialog(const char* title, const char* message, bool is_warning) {
    // Skip GUI popups in headless / SSH sessions
    if (g_getenv("DISPLAY") == NULL && g_getenv("WAYLAND_DISPLAY") == NULL) {
        return;
    }

    char* zenity = g_find_program_in_path("zenity");
    if (zenity != NULL) {
        char* argv[] = {
            zenity,
            is_warning ? "--warning" : "--info",
            "--title", (char*)title,
            "--text", (char*)message,
            "--width=380",
            NULL
        };
        g_spawn_sync(NULL, argv, NULL,
                     G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                     NULL, NULL, NULL, NULL, NULL, NULL);
        g_free(zenity);
        return;
    }

    char* kdialog = g_find_program_in_path("kdialog");
    if (kdialog != NULL) {
        char* argv[] = {
            kdialog,
            "--title", (char*)title,
            is_warning ? "--sorry" : "--msgbox",
            (char*)message,
            NULL
        };
        g_spawn_sync(NULL, argv, NULL,
                     G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                     NULL, NULL, NULL, NULL, NULL, NULL);
        g_free(kdialog);
        return;
    }

    char* xmessage = g_find_program_in_path("xmessage");
    if (xmessage != NULL) {
        char* argv[] = {
            xmessage,
            "-center",
            "-buttons", "OK:0",
            (char*)message,
            NULL
        };
        g_spawn_sync(NULL, argv, NULL,
                     G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                     NULL, NULL, NULL, NULL, NULL, NULL);
        g_free(xmessage);
    }
}

typedef struct {
    GPid pid;
    int stdin_fd;
} ProgressWindow;

// Opens a non-blocking pop-up window that stays on screen while winetricks runs.
// This only works when Zenity is present. TODO: idk find a fix
static ProgressWindow open_progress_window(const char* title, const char* message) {
    ProgressWindow win = { .pid = 0, .stdin_fd = -1 };
    if (g_getenv("DISPLAY") == NULL && g_getenv("WAYLAND_DISPLAY") == NULL) {
        return win;
    }

    char* zenity = g_find_program_in_path("zenity");
    if (zenity == NULL) {
        return win;
    }

    char* argv[] = {
        zenity,
        "--progress",
        "--pulsate",
        "--no-cancel",
        "--auto-close",
        "--title", (char*)title,
        "--text", (char*)message,
        "--width=380",
        NULL
    };

    if (!g_spawn_async_with_pipes(NULL, argv, NULL,
                                  G_SPAWN_DO_NOT_REAP_CHILD |
                                  G_SPAWN_STDOUT_TO_DEV_NULL |
                                  G_SPAWN_STDERR_TO_DEV_NULL,
                                  NULL, NULL, &win.pid,
                                  &win.stdin_fd, NULL, NULL, NULL)) {
        win.pid = 0;
        win.stdin_fd = -1;
    }

    g_free(zenity);
    return win;
}

// Closes the progress window as soon as the repair step finishes.
static void close_progress_window(ProgressWindow* win) {
    if (win->stdin_fd >= 0) {
        close(win->stdin_fd); // Sends EOF to zenity --auto-close
        win->stdin_fd = -1;
    }
    if (win->pid > 0) {
        int status = 0;
        while (waitpid(win->pid, &status, 0) < 0 && errno == EINTR) {
        }
        g_spawn_close_pid(win->pid);
        win->pid = 0;
    }
}

int launch_with_repair(const char* canonical_dir, const char* winedebug,
                       char* const wine_argv[], bool verbose) {
    ConfirmedError history[MAX_REPAIR_ATTEMPTS] = {0};
    char dll_overrides[1024] = "winemenubuilder.exe=d";
    int attempt = 0;
    int exit_code = 0;

    while (attempt < MAX_REPAIR_ATTEMPTS) {
        reclaim_wineserver(canonical_dir);
        reset_error_tracker();

        exit_code = run_wine_cmd(canonical_dir, dll_overrides, winedebug, wine_argv, 1, verbose);

        reclaim_wineserver(canonical_dir);

        // Clean exit: ignore any non-fatal mid-run or child-process noise
        if (exit_code == 0) {
            break;
        }

        const ConfirmedError* err = get_confirmed_error();
        if (err == NULL) {
            break;
        }

        for (int i = 0; i < attempt; i++) {
            if (is_same_error(&history[i], err)) {
                char* msg = g_strdup_printf("Error persists after repair attempt:\n%s (%s [%s])",
                                            err->target, err->category, err->status);
                fprintf(stderr, "salgam: %s\n", msg);
                show_popup_dialog("Şalgam — Repair Failed", msg, true);
                g_free(msg);
                return exit_code;
            }
        }
        history[attempt++] = *err;

        Solution sol = resolve_solution(err);
        if (!sol.is_automated) {
            char* msg = g_strdup_printf("Missing or broken dependency: %s (%s)\n\n%s",
                                        err->target, err->category, sol.payload);
            fprintf(stderr, "salgam: [%s] %s (%s) -> %s\n",
                    err->category, err->target, err->status, sol.payload);
            show_popup_dialog("Şalgam — Manual Action Required", msg, true);
            g_free(msg);
            break;
        }

        char* progress_msg = g_strdup_printf("Missing %s (%s).\nApplying fix: %s...",
                                             err->target, err->category, sol.payload);
        ProgressWindow win = open_progress_window("Şalgam — Repairing Prefix", progress_msg);
        g_free(progress_msg);

        bool applied = apply_solution(canonical_dir, &sol, dll_overrides, sizeof(dll_overrides));
        close_progress_window(&win);

        if (!applied) {
            char* msg = g_strdup_printf("Failed to apply automated fix: %s", sol.payload);
            fprintf(stderr, "salgam: %s\n", msg);
            show_popup_dialog("Şalgam — Repair Failed", msg, true);
            g_free(msg);
            break;
        }
    }

    if (attempt == MAX_REPAIR_ATTEMPTS && get_confirmed_error() != NULL) {
        const char* msg = "Reached maximum repair attempts (5). Check terminal output for details.";
        fprintf(stderr, "salgam: %s\n", msg);
        show_popup_dialog("Şalgam — Repair Limit Reached", msg, true);
    }

    return exit_code;
}

int main(int argc, char *argv[]) {
    bool verbose = false;
    int arg_idx = 1;

    // Parse salgam flags only before the executable path so target app flags pass through untouched
    while (arg_idx < argc && argv[arg_idx][0] == '-') {
        if (strcmp(argv[arg_idx], "--") == 0) {
            arg_idx++;
            break;
        } else if (strcmp(argv[arg_idx], "-v") == 0 || strcmp(argv[arg_idx], "--verbose") == 0) {
            verbose = true;
            arg_idx++;
        } else {
            fprintf(stderr, "salgam: unknown option '%s'\nUsage: salgam [-v|--verbose] <program.exe> [args...]\n",
                    argv[arg_idx]);
            return -1;
        }
    }

    char prefix_dir[PATH_MAX];
    char app_dir[PATH_MAX];
    int status = -1;

    status = init_directory(prefix_dir, app_dir);
    if (status != 0) {
        fprintf(stderr, "init_directory: very descriptive error text\n");
        return -1;
    }
    printf("initialized program data folder.\n");

    char canonical_dir[PATH_MAX];
    status = store_canonical_dir(prefix_dir, canonical_dir);
    if (status != 0) {
        fprintf(stderr, "store_canonical_dir: very descriptive error text\n");
        return -1;
    }

    reclaim_wineserver(canonical_dir);

    if (!is_valid_wine_prefix(prefix_dir)) {
        status = wine_prefix_init(canonical_dir);
        if (status != 0) {
            fprintf(stderr, "is_valid_wine_prefix: very descriptive error text\n");
            return -1;
        }
        printf("prefix initialized.\n");
    } else {
        printf("prefix already initialized.\n");
    }

    if (arg_idx >= argc) {
        fprintf(stderr, "file argument is missing.\n");
        return -1;
    }

    char flag_out[4096];
    if (load_winedebug_config(app_dir, flag_out, sizeof(flag_out)) != 0) {
        fprintf(stderr, "WINEDEBUG flag from the config file could not be loaded, falling back to default.\n");
    } else {
        printf("WINEDEBUG config loaded.\n");
    }

    if (!load_parser_rules(app_dir)) {
        fprintf(stderr, "parsers.conf could not be loaded from %s\n", app_dir);
    } else {
        printf("parsers.conf loaded.\n");
    }

    if (!load_solution_rules(app_dir)) {
        fprintf(stderr, "solutions.conf could not be loaded from %s\n", app_dir);
    } else {
        printf("solutions.conf loaded.\n");
    }

    int target_argc = argc - arg_idx;
    char **program_argv = g_new0(char*, target_argc + 2);
    program_argv[0] = "wine";
    for (int i = 0; i < target_argc; i++) {
        program_argv[i + 1] = argv[arg_idx + i];
    }

    int app_status = launch_with_repair(canonical_dir, flag_out, program_argv, verbose);

    if (app_status != 0) {
        fprintf(stderr, "wine returned with exit code: %d\n", app_status);
    }

    g_free(program_argv);
    free_solution_rules();
    free_parser_rules();
    return 0;
}
