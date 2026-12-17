#include <string.h>

#include "log_parser.h"


int parse_log_level(const char *text, log_level_t *level)
{
    if (text == NULL || level == NULL) {
        return -1;
    }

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


const char *log_level_name(log_level_t level)
{
    switch (level) {
        case LOG_DEBUG:
            return "DEBUG";

        case LOG_INFO:
            return "INFO";

        case LOG_WARNING:
            return "WARNING";

        case LOG_ERROR:
            return "ERROR";

        default:
            return "UNKNOWN";
    }
}


int parse_log_line(char *line, log_record_t *record)
{
    if (line == NULL || record == NULL) {
        return -1;
    }

    *record = (log_record_t){0};

    // Locate the three separators.
    char *first = strchr(line, '|');

    if (first == NULL) {
        return -1;
    }

    char *second = strchr(first + 1, '|');

    if (second == NULL) {
        return -1;
    }

    char *third = strchr(second + 1, '|');

    if (third == NULL) {
        return -1;
    }

    // Validate required fields.
    if (first == line ||
        second == first + 1 ||
        third == second + 1 ||
        third[1] == '\0') {
        return -1;
    }

    char *timestamp = line;
    char *severity = first + 1;
    char *service = second + 1;
    char *message = third + 1;

    // Temporarily terminate the severity string.
    *second = '\0';

    log_level_t level;

    if (parse_log_level(severity, &level) != 0) {
        *second = '|';
        return -1;
    }

    // Split the input into individual fields.
    *first = '\0';
    *third = '\0';

    // Populate the output structure.
    record->timestamp = timestamp;
    record->level = level;
    record->service = service;
    record->message = message;

    return 0;
}