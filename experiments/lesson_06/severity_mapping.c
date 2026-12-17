#include <stdio.h>
#include <string.h>

typedef enum {
    LOG_DEBUG,
    LOG_INFO,
    LOG_WARNING,
    LOG_ERROR
} log_level_t;

int parse_log_level(const char *text, log_level_t *level)
{
    if (strcmp(text, "DEBUG") == 0) {
        *level = LOG_DEBUG;
    }
    else if (strcmp(text, "INFO") == 0) {
        *level = LOG_INFO;
    }
    else if (strcmp(text, "WARNING") == 0) {
        *level = LOG_WARNING;
    }
    else if (strcmp(text, "ERROR") == 0) {
        *level = LOG_ERROR;
    }
    else {
        return -1;
    }

    return 0;
}

int main(void)
{
    const char *severity = "ERROR";
    log_level_t level;

    if (parse_log_level(severity, &level) == 0) {
        printf("Severity successfully identified.\n");
        printf("Numeric severity value: %d\n", level);
    }
    else {
        printf("Unknown severity: %s\n", severity);
    }

    return 0;
}