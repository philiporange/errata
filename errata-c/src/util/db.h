#ifndef ERRATA_DB_H
#define ERRATA_DB_H

#include "cJSON.h"

/* Read a JSON file, returns cJSON object or NULL if file doesn't exist/empty */
cJSON *db_read(const char *filepath);

/* Write a cJSON object to a file (compact JSON, no formatting) */
int db_write(const char *filepath, const char *json_str);

/* Ensure directory for filepath exists */
void db_ensure_dir(const char *filepath);

#endif
