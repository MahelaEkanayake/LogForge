#include <stdio.h>
#include <string.h>

// Supported log severities.
typedef enum {
    LOG_DEBUG,
    LOG_INFO,
    LOG_WARNING,
    LOG_ERROR
} log_level_t;


// Parsed log record.
typedef struct {
    char *timestamp;
    log_level_t level;
    char *service;
    char *message;
} log_record_t;


// Convert severity text into an enum value.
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


// Convert enum value back into readable text.
const char *log_level_name(log_level_t level)
{
    switch (level) {
        case LOG_DEBUG:   return "DEBUG";
        case LOG_INFO:    return "INFO";
        case LOG_WARNING: return "WARNING";
        case LOG_ERROR:   return "ERROR";
        default:          return "UNKNOWN";
    }
}


// Parse a complete log line.
int parse_log_line(char *line, log_record_t *record)
{
    if (line == NULL || record == NULL) {
        return -1;
    }

    char *separator;

    // Extract timestamp.
    separator = strchr(line, '|');

    if (separator == NULL) {
        return -1;
    }

    *separator = '\0';
    record->timestamp = line;


    // Extract severity.
    char *severity = separator + 1;

    separator = strchr(severity, '|');

    if (separator == NULL) {
        return -1;
    }

    *separator = '\0';

    if (parse_log_level(severity, &record->level) != 0) {
        return -1;
    }


    // Extract service.
    char *service = separator + 1;

    separator = strchr(service, '|');

    if (separator == NULL) {
        return -1;
    }

    *separator = '\0';
    record->service = service;


    // Everything remaining belongs to the message.
    record->message = separator + 1;

    return 0;
}


int main(void)
{
    char line[] =
        "2026-12-17 17:20:00|ERROR|storage|Disk almost full";

    log_record_t record;

    if (parse_log_line(line, &record) != 0) {
        printf("Failed to parse log record.\n");
        return 1;
    }

    printf("Successfully parsed log record:\n\n");

    printf("Timestamp: %s\n", record.timestamp);
    printf("Severity:  %s\n", log_level_name(record.level));
    printf("Service:   %s\n", record.service);
    printf("Message:   %s\n", record.message);

    return 0;
}