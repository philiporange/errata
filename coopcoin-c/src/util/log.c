#include "util/log.h"

int g_log_level = LOG_LEVEL_INFO;
const char *g_node_name = "node";

void log_init(const char *node_name, int level) {
    g_node_name = node_name;
    g_log_level = level;
}
