#ifndef EVALUATOR_H
#define EVALUATOR_H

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
bool load_parser_rules(const char* app_dir);

// Frees all compiled GRegex rules at program shutdown.
void free_parser_rules(void);

// Clears the per-thread staging table and confirmed error state.
void reset_error_tracker(void);

// Feeds one stripped stderr line into the state machine.
// Returns the matched role name ("IMMEDIATE", "GATE", "LEAF", "PROPAGATION")
// if a rule caught this line, or NULL otherwise.
const char* evaluate_line(const char* line);

// Returns a read-only pointer to the confirmed root-cause error,
// or NULL if no fatal error was confirmed during the run.
const ConfirmedError* get_confirmed_error(void);

#endif // EVALUATOR_H