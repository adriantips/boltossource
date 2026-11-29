#pragma once

enum { BCC_C = 0, BCC_CPP = 1, BCC_CSHARP = 2 };

const char *boltcc_lang_name(int lang);
const char *boltcc_version(void);

int  boltcc_run(int lang, const char *src);

int  boltcc_debug(int lang, const char *src);

int  boltcc_native(int lang, const char *src, char **asm_out);

int  boltcc_module(int lang, const char *src, char **asm_out);
