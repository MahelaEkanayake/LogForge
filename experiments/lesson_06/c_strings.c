#include <stdio.h>
#include <string.h>

int main(void)
{
    char line[] =
        "2026-12-17 17:20:00|ERROR|storage|Disk almost full";

    char *timestamp = line;
    char *severity;
    char *service;
    char *message;
    char *separator;

    printf("Original log:\n%s\n\n", line);

    // Extract timestamp.
    separator = strchr(timestamp, '|');

    if (separator == NULL) {
        fprintf(stderr, "Invalid log: timestamp separator missing\n");
        return 1;
    }

    *separator = '\0';
    severity = separator + 1;

    // Extract severity.
    separator = strchr(severity, '|');

    if (separator == NULL) {
        fprintf(stderr, "Invalid log: severity separator missing\n");
        return 1;
    }

    *separator = '\0';
    service = separator + 1;

    // Extract service.
    separator = strchr(service, '|');

    if (separator == NULL) {
        fprintf(stderr, "Invalid log: service separator missing\n");
        return 1;
    }

    *separator = '\0';
    message = separator + 1;

    // Print extracted fields.
    printf("Timestamp: %s\n", timestamp);
    printf("Severity:  %s\n", severity);
    printf("Service:   %s\n", service);
    printf("Message:   %s\n", message);

    return 0;
}
