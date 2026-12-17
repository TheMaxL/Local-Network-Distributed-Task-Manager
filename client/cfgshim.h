/*
 * cfgshim.h - TEMPORARY stand-in for M6's common/taskcfg (M5).
 *
 * Checks the text of a task.cfg and finds its input files. Once M6's parser
 * is merged: delete this file and call taskcfg_* in submit.c instead.
 *
 * Format: one "KEY = value" (or "KEY: value") per line. Blank lines and lines
 * starting with # are skipped. Keys: CMD (required), Inputs, Timeout.
 */
#ifndef LANTASKER_CLIENT_CFGSHIM_H
#define LANTASKER_CLIENT_CFGSHIM_H

#include <stdio.h>
#include <string.h>

#include "config.h"
#include "taskcfg.h"

typedef struct {
    int  has_command;
    int  has_inputs;
    int  has_timeout;
    int  input_count;
    int  timeout_s;
    char inputs[MAX_INPUTS][MAX_FILENAME + 1]; /* bare file names */
} task_cfg_t;

/* Cut spaces off both ends. Changes text and returns its new start. */
static inline char *cfg_trim(char *text)
{
    size_t length;

    text += strspn(text, " \t\r");
    length = strlen(text);
    while (length > 0 && strchr(" \t\r", text[length - 1]))
        length--;
    text[length] = '\0';
    return text;
}

/* The server refuses the same names. Returns NULL if ok, or what is wrong. */
static inline const char *cfg_add_input(task_cfg_t *cfg, const char *name)
{
    if (name[0] == '\0')
        return "empty file name in Inputs";
    if (strchr(name, '/') || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return "Inputs must be plain file names, next to the task file";
    if (strcmp(name, "task.cfg") == 0)
        return "task.cfg is always sent; do not list it in Inputs";
    if (strlen(name) > MAX_FILENAME)
        return "file name too long in Inputs";
    for (int i = 0; i < cfg->input_count; i++) {
        if (strcmp(cfg->inputs[i], name) == 0)
            return "the same file is listed twice in Inputs";
    }
    if (cfg->input_count == MAX_INPUTS)
        return "too many files in Inputs";
    strcpy(cfg->inputs[cfg->input_count++], name);
    return NULL;
}

/* Split "a.txt, b.txt" at the commas. */
static inline const char *cfg_read_inputs(task_cfg_t *cfg, char *list)
{
    int is_last = *list == '\0'; /* "Inputs =" means no files */

    while (!is_last) {
        size_t name_len = strcspn(list, ",");
        const char *problem;

        is_last = list[name_len] == '\0';
        list[name_len] = '\0';
        problem = cfg_add_input(cfg, cfg_trim(list));
        if (problem)
            return problem;
        if (!is_last)
            list += name_len + 1;
    }
    return NULL;
}

static inline const char *cfg_read_line(task_cfg_t *cfg, char *line)
{
    char *key = cfg_trim(line), *value;
    size_t key_len = strcspn(key, "=:");

    if (key[0] == '\0' || key[0] == '#')
        return NULL;
    if (key[key_len] == '\0')
        return "expected KEY = value";
    value = cfg_trim(key + key_len + 1);
    key[key_len] = '\0';
    key = cfg_trim(key);

    if (strcmp(key, "CMD") == 0) {
        if (cfg->has_command++)
            return "CMD is given twice";
        return value[0] == '\0' ? "CMD is empty" : NULL;
    }
    if (strcmp(key, "Inputs") == 0) {
        if (cfg->has_inputs++)
            return "Inputs is given twice";
        return cfg_read_inputs(cfg, value);
    }
    if (strcmp(key, "Timeout") == 0) {
        size_t digit_count = strspn(value, "0123456789");

        if (cfg->has_timeout++)
            return "Timeout is given twice";
        if (digit_count == 0 || digit_count > 9 || value[digit_count] != '\0' ||
            strspn(value, "0") == digit_count)
            return "Timeout must be a whole number of seconds, 1 or more";

        cfg->timeout_s = atoi(value);
        if (cfg->timeout_s > TASKCFG_MAX_TIMEOUT_S)
            return "Timeout is over 86400 seconds";
        return NULL;
    }
    return "unknown key (use CMD, Inputs or Timeout)";
}

/* text must end in '\0'. Returns 0, or -1 after printing what is wrong. */
static inline int cfg_parse(const char *cfg_path, const char *text,
                            task_cfg_t *cfg)
{
    char line[MAX_CFG_SIZE + 1];

    memset(cfg, 0, sizeof *cfg);
    for (int line_number = 1; *text != '\0'; line_number++) {
        size_t line_len = strcspn(text, "\n");
        const char *problem;

        if (line_len > MAX_CFG_SIZE)
            return -1; /* cannot happen: the whole file is smaller */
        memcpy(line, text, line_len);
        line[line_len] = '\0';
        text += line_len;
        if (*text == '\n')
            text++;

        problem = cfg_read_line(cfg, line);
        if (problem) {
            fprintf(stderr, "client: %s line %d: %s\n", cfg_path, line_number,
                    problem);
            return -1;
        }
    }
    if (!cfg->has_command) {
        fprintf(stderr, "client: %s has no CMD\n", cfg_path);
        return -1;
    }
    return 0;
}

#endif /* LANTASKER_CLIENT_CFGSHIM_H */
