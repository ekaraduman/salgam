#include <ctype.h>
#include <glib.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "evaluator.h"

#define MAX_TID_SLOTS 32
#define CATEGORY_MAX  32
#define TARGET_MAX    256
#define STATUS_MAX    16

typedef enum {
    ROLE_IMMEDIATE = 0,
    ROLE_GATE,
    ROLE_LEAF,
    ROLE_PROPAGATION
} ParserRole;

typedef struct {
    ParserRole role;
    char category[CATEGORY_MAX];
    char default_status[STATUS_MAX];
    GRegex* regex;
} ParserRule;

typedef struct {
    bool active;
    uint32_t proc_tid;     // Combined (pid << 16) | tid
    uint32_t seq;
    bool is_leaf;
    char category[CATEGORY_MAX];
    char root[TARGET_MAX];
    char status[STATUS_MAX];
} ThreadSlot;

static GArray* g_parser_rules = NULL;
static ThreadSlot g_slots[MAX_TID_SLOTS];
static uint32_t g_seq_counter = 0;
static ConfirmedError g_confirmed;

static int compare_rule_priority(const void* a, const void* b) {
    const ParserRule* ra = (const ParserRule*)a;
    const ParserRule* rb = (const ParserRule*)b;
    return (int)ra->role - (int)rb->role;
}

static bool parse_role(const char* str, ParserRole* out_role) {
    if (g_ascii_strcasecmp(str, "IMMEDIATE") == 0)   { *out_role = ROLE_IMMEDIATE;   return true; }
    if (g_ascii_strcasecmp(str, "GATE") == 0)        { *out_role = ROLE_GATE;        return true; }
    if (g_ascii_strcasecmp(str, "LEAF") == 0)        { *out_role = ROLE_LEAF;        return true; }
    if (g_ascii_strcasecmp(str, "PROPAGATION") == 0) { *out_role = ROLE_PROPAGATION; return true; }
    return false;
}

void free_parser_rules(void) {
    if (g_parser_rules == NULL) return;
    for (guint i = 0; i < g_parser_rules->len; i++) {
        ParserRule* rule = &g_array_index(g_parser_rules, ParserRule, i);
        if (rule->regex != NULL) {
            g_regex_unref(rule->regex);
        }
    }
    g_array_free(g_parser_rules, TRUE);
    g_parser_rules = NULL;
}

// Loads and compiles Stage 1 regex rules once at startup from <app_dir>/parsers.conf
// Format: ROLE | CATEGORY | STATUS | REGEX
bool load_parser_rules(const char* app_dir) {
    free_parser_rules();
    g_parser_rules = g_array_new(FALSE, TRUE, sizeof(ParserRule));

    char* path = g_build_filename(app_dir, "parsers.conf", NULL);
    char* contents = NULL;
    if (!g_file_get_contents(path, &contents, NULL, NULL)) {
        g_free(path);
        return false;
    }

    char** lines = g_strsplit(contents, "\n", -1);
    for (int i = 0; lines[i] != NULL; i++) {
        char* line = g_strstrip(lines[i]);
        if (line[0] == '\0' || line[0] == '#') continue;

        char** cols = g_strsplit(line, "|", 4);
        if (g_strv_length(cols) == 4) {
            char* r_role    = g_strstrip(cols[0]);
            char* r_cat     = g_strstrip(cols[1]);
            char* r_status  = g_strstrip(cols[2]);
            char* r_pattern = g_strstrip(cols[3]);

            ParserRole role;
            GError* err = NULL;
            if (parse_role(r_role, &role)) {
                GRegex* rx = g_regex_new(r_pattern, G_REGEX_OPTIMIZE, 0, &err);
                if (rx != NULL) {
                    ParserRule rule = {0};
                    rule.role = role;
                    g_strlcpy(rule.category, r_cat, sizeof(rule.category));
                    g_strlcpy(rule.default_status, r_status, sizeof(rule.default_status));
                    for (size_t k = 0; rule.default_status[k]; k++) {
                        rule.default_status[k] = (char)g_ascii_tolower(rule.default_status[k]);
                    }
                    rule.regex = rx;
                    g_array_append_val(g_parser_rules, rule);
                } else if (err != NULL) {
                    fprintf(stderr, "salgam: invalid regex on line %d: %s\n", i + 1, err->message);
                    g_error_free(err);
                }
            }
        }
        g_strfreev(cols);
    }

    // Ensure IMMEDIATE -> GATE -> LEAF -> PROPAGATION evaluation order
    if (g_parser_rules->len > 1) {
        g_array_sort(g_parser_rules, compare_rule_priority);
    }

    g_strfreev(lines);
    g_free(contents);
    g_free(path);
    return g_parser_rules->len > 0;
}

void reset_error_tracker(void) {
    memset(g_slots, 0, sizeof(g_slots));
    memset(&g_confirmed, 0, sizeof(g_confirmed));
    g_seq_counter = 0;
}

const ConfirmedError* get_confirmed_error(void) {
    return g_confirmed.detected ? &g_confirmed : NULL;
}

// Parses "XXXX:YYYY:" prefix into combined (pid << 16) | tid
static bool parse_pid_tid_prefix(const char* line, uint32_t* out_proc_tid) {
    for (int i = 0; i < 9; i++) {
        if (i == 4) {
            if (line[i] != ':') return false;
        } else if (!isxdigit((unsigned char)line[i])) {
            return false;
        }
    }
    if (line[9] != ':') return false;

    char pid_str[5] = { line[0], line[1], line[2], line[3], '\0' };
    char tid_str[5] = { line[5], line[6], line[7], line[8], '\0' };
    uint32_t pid = (uint32_t)strtoul(pid_str, NULL, 16);
    uint32_t tid = (uint32_t)strtoul(tid_str, NULL, 16);
    *out_proc_tid = (pid << 16) | tid;
    return true;
}

// Strips L"...", directory paths, and lowercases filenames (e.g. L"C:\\foo\\D3DX9_43.DLL" -> "d3dx9_43.dll")
static void normalize_target(const char* raw, char* out, size_t out_size) {
    if (out_size == 0) return;
    out[0] = '\0';
    if (raw == NULL || raw[0] == '\0') return;

    if (raw[0] == 'L' && raw[1] == '"') raw += 2;
    else if (raw[0] == '"') raw += 1;

    const char* last_bslash = strrchr(raw, '\\');
    const char* last_fslash = strrchr(raw, '/');
    const char* base = raw;
    if (last_bslash && last_bslash + 1 > base) base = last_bslash + 1;
    if (last_fslash && last_fslash + 1 > base) base = last_fslash + 1;

    size_t i = 0;
    while (base[i] != '\0' && base[i] != '"' && i < out_size - 1) {
        out[i] = (char)g_ascii_tolower(base[i]);
        i++;
    }
    while (i > 0 && isspace((unsigned char)out[i - 1])) {
        i--;
    }
    out[i] = '\0';
}

static ThreadSlot* find_slot(uint32_t proc_tid) {
    for (int i = 0; i < MAX_TID_SLOTS; i++) {
        if (g_slots[i].active && g_slots[i].proc_tid == proc_tid) {
            return &g_slots[i];
        }
    }
    return NULL;
}

static ThreadSlot* acquire_slot(uint32_t proc_tid) {
    int free_idx = -1;
    int oldest_idx = 0;

    for (int i = 0; i < MAX_TID_SLOTS; i++) {
        if (g_slots[i].active && g_slots[i].proc_tid == proc_tid) {
            g_slots[i].seq = ++g_seq_counter;
            return &g_slots[i];
        }
        if (!g_slots[i].active && free_idx == -1) {
            free_idx = i;
        }
        if (g_slots[i].seq < g_slots[oldest_idx].seq) {
            oldest_idx = i;
        }
    }

    int idx = (free_idx != -1) ? free_idx : oldest_idx;
    memset(&g_slots[idx], 0, sizeof(ThreadSlot));
    g_slots[idx].active = true;
    g_slots[idx].proc_tid = proc_tid;
    g_slots[idx].seq = ++g_seq_counter;
    return &g_slots[idx];
}

void evaluate_line(const char* line) {
    if (g_confirmed.detected || line == NULL || line[0] == '\0' || g_parser_rules == NULL) {
        return;
    }

    uint32_t proc_tid = 0;
    bool has_tid = parse_pid_tid_prefix(line, &proc_tid);
    const char* body = has_tid ? (line + 10) : line;

    for (guint i = 0; i < g_parser_rules->len; i++) {
        const ParserRule* rule = &g_array_index(g_parser_rules, ParserRule, i);

        // Thread-buffered roles require a valid pid:tid prefix
        if (rule->role != ROLE_IMMEDIATE && !has_tid) {
            continue;
        }

        GMatchInfo* match_info = NULL;
        if (!g_regex_match(rule->regex, body, 0, &match_info)) {
            g_match_info_free(match_info);
            continue;
        }

        char* raw_target = g_match_info_fetch_named(match_info, "target");
        char* raw_status = g_match_info_fetch_named(match_info, "status");

        char target[TARGET_MAX];
        normalize_target(raw_target, target, sizeof(target));

        char status[STATUS_MAX] = {0};
        if (raw_status != NULL && raw_status[0] != '\0') {
            for (size_t k = 0; raw_status[k] && k < sizeof(status) - 1; k++) {
                status[k] = (char)g_ascii_tolower(raw_status[k]);
            }
        } else if (strcmp(rule->default_status, "*") != 0) {
            g_strlcpy(status, rule->default_status, sizeof(status));
        }

        g_free(raw_target);
        g_free(raw_status);
        g_match_info_free(match_info);

        switch (rule->role) {
            case ROLE_IMMEDIATE:
                g_confirmed.detected = true;
                g_strlcpy(g_confirmed.category, rule->category, sizeof(g_confirmed.category));
                g_strlcpy(g_confirmed.target, target[0] ? target : "unknown", sizeof(g_confirmed.target));
                g_strlcpy(g_confirmed.status, status, sizeof(g_confirmed.status));
                break;

            case ROLE_GATE: {
                ThreadSlot* slot = find_slot(proc_tid);
                g_confirmed.detected = true;

                bool slot_matches = (slot != NULL) &&
                                    (status[0] == '\0' || slot->status[0] == '\0' ||
                                     strcmp(slot->status, status) == 0);

                if (slot_matches) {
                    g_strlcpy(g_confirmed.category, slot->category, sizeof(g_confirmed.category));
                    g_strlcpy(g_confirmed.target, slot->root[0] ? slot->root : "unknown", sizeof(g_confirmed.target));
                    g_strlcpy(g_confirmed.status, slot->status[0] ? slot->status : status, sizeof(g_confirmed.status));
                } else {
                    g_strlcpy(g_confirmed.category, rule->category, sizeof(g_confirmed.category));
                    g_strlcpy(g_confirmed.target, target[0] ? target : "main_exe", sizeof(g_confirmed.target));
                    g_strlcpy(g_confirmed.status, status, sizeof(g_confirmed.status));
                }

                if (slot != NULL) {
                    slot->active = false;
                }
                break;
            }

            case ROLE_LEAF: {
                ThreadSlot* slot = acquire_slot(proc_tid);
                slot->is_leaf = true;
                g_strlcpy(slot->category, rule->category, sizeof(slot->category));
                g_strlcpy(slot->root, target, sizeof(slot->root));
                g_strlcpy(slot->status, status, sizeof(slot->status));
                break;
            }

            case ROLE_PROPAGATION: {
                ThreadSlot* slot = acquire_slot(proc_tid);
                bool protected_leaf = slot->is_leaf &&
                                      slot->status[0] != '\0' &&
                                      strcmp(slot->status, status) == 0;
                if (!protected_leaf) {
                    slot->is_leaf = false;
                    g_strlcpy(slot->category, rule->category, sizeof(slot->category));
                    g_strlcpy(slot->root, target, sizeof(slot->root));
                    g_strlcpy(slot->status, status, sizeof(slot->status));
                }
                break;
            }
        }
        return;
    }
}
