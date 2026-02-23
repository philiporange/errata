#ifndef ERRATA_LOG_H
#define ERRATA_LOG_H

#include <stdio.h>

/* Log levels */
#define LOG_LEVEL_ERROR  3
#define LOG_LEVEL_WARN   4
#define LOG_LEVEL_INFO   6
#define LOG_LEVEL_DEBUG  7

extern int g_log_level;
extern const char *g_node_name;

void log_init(const char *node_name, int level);

#define LOG_ERROR(fmt, ...) do { \
    if (g_log_level >= LOG_LEVEL_ERROR) \
        fprintf(stderr, "[ERROR] %s: " fmt "\n", g_node_name, ##__VA_ARGS__); \
} while(0)

#define LOG_WARN(fmt, ...) do { \
    if (g_log_level >= LOG_LEVEL_WARN) \
        fprintf(stderr, "[WARN]  %s: " fmt "\n", g_node_name, ##__VA_ARGS__); \
} while(0)

#define LOG_INFO(fmt, ...) do { \
    if (g_log_level >= LOG_LEVEL_INFO) \
        fprintf(stdout, "[INFO]  %s: " fmt "\n", g_node_name, ##__VA_ARGS__); \
} while(0)

#define LOG_DEBUG(fmt, ...) do { \
    if (g_log_level >= LOG_LEVEL_DEBUG) \
        fprintf(stdout, "[DEBUG] %s: " fmt "\n", g_node_name, ##__VA_ARGS__); \
} while(0)

#endif
