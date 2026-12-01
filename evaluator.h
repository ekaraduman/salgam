#ifndef SALGAM_EVAL_H
#define SALGAM_EVAL_H

#include <stdbool.h>

#define CATEGORY_MAX 32
#define TARGET_MAX   256
#define STATUS_MAX   16

typedef struct {
    bool detected;
    char category[CATEGORY_MAX];
    char target[TARGET_MAX];
    char status[STATUS_MAX];
} ConfirmedError;

// Loads and compiles Stage 1 regex rules from <app_dir>/parsers.conf.
// Call once at program startup before spawning Wine.
bool load_parser_rules(const char* app_dir);

// Frees all compiled GRegex rules at program shutdown.
void free_parser_rules(void);

// Clears the per-thread staging table and confirmed error state.
// Call before each monitored Wine launch.
void reset_error_tracker(void);

// Feeds one stripped stderr line from Wine into the state machine.
void evaluate_line(const char* line);

// Returns a read-only pointer to the confirmed root-cause error,
// or NULL if no fatal error was confirmed during the run.
const ConfirmedError* get_confirmed_error(void);

#endif
