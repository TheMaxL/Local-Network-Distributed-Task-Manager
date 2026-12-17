#include "taskcfg.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) end--;
    *end = '\0';
    return s;
}

static int is_valid_filename(const char *name) {
    if (!name || !*name) return 0;
    if (strchr(name, '/')) return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;
    if (strlen(name) > MAX_FILENAME) return 0;
    return 1;
}

int taskcfg_parse(const char *path, taskcfg_t *out) {
    memset(out, 0, sizeof(*out));
    out->timeout_s = DEFAULT_TIMEOUT_S;

    FILE *fp = fopen(path, "r");
    if (!fp) return -1;

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        char *p = trim(line);
        if (*p == '\0' || *p == '#') continue;

        char *eq = strchr(p, '=');
        if (!eq) { fclose(fp); taskcfg_free(out); return -1; }
        *eq = '\0';
        char *key = trim(p);
        char *val = trim(eq + 1);

        if (strcmp(key, "CMD") == 0) {
            free(out->cmd);
            out->cmd = strdup(val);
        } else if (strcmp(key, "Inputs") == 0) {
            /* comma-separated */
            for (int i = 0; i < out->n_inputs; i++) free(out->inputs[i]);
            free(out->inputs);
            out->inputs = NULL;
            out->n_inputs = 0;

            if (*val == '\0') continue;
            /* count commas + 1 */
            int count = 1;
            for (char *c = val; *c; c++) if (*c == ',') count++;
            if (count > MAX_INPUTS) { fclose(fp); taskcfg_free(out); return -1; }

            out->inputs = calloc((size_t)count, sizeof(char *));
            int idx = 0;
            char *save = NULL;
            for (char *tok = strtok_r(val, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
                out->inputs[idx++] = strdup(trim(tok));
            }
            out->n_inputs = idx;
        } else if (strcmp(key, "Timeout") == 0) {
            int t = atoi(val);
            if (t > 0) out->timeout_s = t;
        }
        /* unknown keys: ignore silently (or reject — your call) */
    }
    fclose(fp);
    return 0;
}

int taskcfg_validate(const taskcfg_t *cfg) {
    if (!cfg || !cfg->cmd || !*cfg->cmd) return -1;
    if (cfg->timeout_s <= 0 || cfg->timeout_s > TASKCFG_MAX_TIMEOUT_S) return -1;
    if (cfg->n_inputs < 0 || cfg->n_inputs > MAX_INPUTS) return -1;
    for (int i = 0; i < cfg->n_inputs; i++) {
        if (!is_valid_filename(cfg->inputs[i])) return -1;
    }
    return 0;
}

void taskcfg_free(taskcfg_t *cfg) {
    if (!cfg) return;
    free(cfg->cmd);
    for (int i = 0; i < cfg->n_inputs; i++) free(cfg->inputs[i]);
    free(cfg->inputs);
    memset(cfg, 0, sizeof(*cfg));
}