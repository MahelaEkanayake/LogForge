#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "log_parser.h"


static void test_valid_record(void)
{
    char line[] =
        "2026-12-17 17:20:00|ERROR|storage|Disk almost full";

    log_record_t record;

    assert(parse_log_line(line, &record) == 0);

    assert(strcmp(record.timestamp, "2026-12-17 17:20:00") == 0);
    assert(record.level == LOG_ERROR);
    assert(strcmp(record.service, "storage") == 0);
    assert(strcmp(record.message, "Disk almost full") == 0);

    printf("[PASS] Valid log record\n");
}


static void test_invalid_records(void)
{
    const char *invalid_inputs[] = {
        "invalid log",
        "|ERROR|storage|message",
        "timestamp||storage|message",
        "timestamp|ERROR||message",
        "timestamp|ERROR|storage|",
        "timestamp|TRACE|storage|message"
    };

    size_t count = sizeof(invalid_inputs) /
                   sizeof(invalid_inputs[0]);

    for (size_t i = 0; i < count; i++) {
        char line[256];

        snprintf(line, sizeof(line), "%s", invalid_inputs[i]);

        log_record_t record;

        assert(parse_log_line(line, &record) == -1);
    }

    assert(parse_log_line(NULL, &(log_record_t){0}) == -1);
    assert(parse_log_line("timestamp|INFO|storage|message", NULL) == -1);

    printf("[PASS] Invalid log records\n");
}


int main(void)
{
    test_valid_record();
    test_invalid_records();

    printf("\nAll parser tests passed.\n");

    return 0;
}