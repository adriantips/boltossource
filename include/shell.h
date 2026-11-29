#pragma once
void shell_run(void);
void shell_exec_line(char *line);

void        sh_history_add(const char *line);
const char *sh_history_get(int back);
int         sh_history_count(void);
void        sh_history_load(void);
void        sh_history_save(void);
void        sh_history_reset(void);

int         sh_complete(char *line, int cap, int len, int *printed);

int         sh_run_script(const char *text, int argc, char **argv);
int         sh_exec_simple(char *seg);
int         sh_words(const char *text, char *buf, int cap, char **argv, int maxarg,
                     unsigned char *operators);
void        sh_script_reset(void);

const char *sh_var_get(const char *name);
int         sh_var_set(const char *name, const char *value);
void        sh_var_unset(const char *name);
int         sh_expand(const char *in, char *out, int cap);
void        sh_expand_at(const char **p, char *out, int cap, int *o);
int         sh_status(void);
void        sh_set_status(int status);
