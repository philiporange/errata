#ifndef ERRATA_STRBUILDER_H
#define ERRATA_STRBUILDER_H

#include <stddef.h>

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} StrBuilder;

void sb_init(StrBuilder *sb);
void sb_append(StrBuilder *sb, const char *s);
void sb_append_len(StrBuilder *sb, const char *s, size_t n);
void sb_append_char(StrBuilder *sb, char c);
char *sb_finish(StrBuilder *sb);  /* Returns owned string, resets sb */
void sb_free(StrBuilder *sb);
const char *sb_str(const StrBuilder *sb);
size_t sb_length(const StrBuilder *sb);

#endif
