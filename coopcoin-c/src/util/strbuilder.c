#include "util/strbuilder.h"
#include <stdlib.h>
#include <string.h>

#define SB_INIT_CAP 256

void sb_init(StrBuilder *sb) {
    sb->cap = SB_INIT_CAP;
    sb->len = 0;
    sb->buf = malloc(sb->cap);
    sb->buf[0] = '\0';
}

static void sb_grow(StrBuilder *sb, size_t needed) {
    if (sb->len + needed + 1 > sb->cap) {
        while (sb->len + needed + 1 > sb->cap)
            sb->cap *= 2;
        sb->buf = realloc(sb->buf, sb->cap);
    }
}

void sb_append(StrBuilder *sb, const char *s) {
    size_t slen = strlen(s);
    sb_grow(sb, slen);
    memcpy(sb->buf + sb->len, s, slen);
    sb->len += slen;
    sb->buf[sb->len] = '\0';
}

void sb_append_len(StrBuilder *sb, const char *s, size_t n) {
    sb_grow(sb, n);
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

void sb_append_char(StrBuilder *sb, char c) {
    sb_grow(sb, 1);
    sb->buf[sb->len++] = c;
    sb->buf[sb->len] = '\0';
}

char *sb_finish(StrBuilder *sb) {
    char *result = sb->buf;
    sb->buf = NULL;
    sb->len = 0;
    sb->cap = 0;
    return result;
}

void sb_free(StrBuilder *sb) {
    free(sb->buf);
    sb->buf = NULL;
    sb->len = 0;
    sb->cap = 0;
}

const char *sb_str(const StrBuilder *sb) {
    return sb->buf;
}

size_t sb_length(const StrBuilder *sb) {
    return sb->len;
}
