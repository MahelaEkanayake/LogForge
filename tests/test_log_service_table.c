#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log_stats.h"

/* ============================================================
 * ALLOCATION FAILURE INJECTION
 * ============================================================ */

static size_t wrapped_malloc_calls;
static size_t fail_on_wrapped_malloc_call;

static size_t wrapped_calloc_calls;
static size_t fail_on_wrapped_calloc_call;

void *__real_malloc(size_t size);

void *__wrap_malloc(size_t size)
{
    wrapped_malloc_calls++;

    if (fail_on_wrapped_malloc_call != 0U &&
        wrapped_malloc_calls == fail_on_wrapped_malloc_call) {

        return NULL;
    }

    return __real_malloc(size);
}


void *__real_calloc(size_t count, size_t size);

void *__wrap_calloc(size_t count, size_t size)
{
    wrapped_calloc_calls++;

    if (fail_on_wrapped_calloc_call != 0U &&
        wrapped_calloc_calls == fail_on_wrapped_calloc_call) {

        return NULL;
    }

    return __real_calloc(count, size);
}


static void reset_allocation_failures(void)
{
    wrapped_malloc_calls = 0U;
    fail_on_wrapped_malloc_call = 0U;

    wrapped_calloc_calls = 0U;
    fail_on_wrapped_calloc_call = 0U;
}

/*
 * Test fixture helper.
 * Returns the hash produced by the production hash function.
 */
static size_t get_service_hash(const char *service_name)
{
    size_t hash = 0;

    assert(log_service_hash(service_name, &hash) == LOG_STATS_OK);

    return hash;
}

/*
 * Test fixtures use string literals as borrowed service names.
 * These tests only perform lookups; they do not free fixture names.
 */
static void set_entry(
    log_service_stats_t *entry,
    const char *service_name
)
{
    entry->service_name = (char *)service_name;
    entry->hash_value = get_service_hash(service_name);
}


/* ============================================================
 * SERVICE HASH TESTS
 * ============================================================ */

static void test_hash_known_values(void)
{
    size_t hash = 0;

    assert(log_service_hash("a", &hash) == LOG_STATS_OK);
    assert(hash == 177670U);

    assert(log_service_hash("abc", &hash) == LOG_STATS_OK);
    assert(hash == 193485963U);

    printf("[PASS] DJB2 hash produces expected values\n");
}

static void test_hash_is_deterministic(void)
{
    size_t first_hash = 0;
    size_t second_hash = 0;

    assert(log_service_hash("nginx", &first_hash) == LOG_STATS_OK);
    assert(log_service_hash("nginx", &second_hash) == LOG_STATS_OK);

    assert(first_hash == second_hash);

    printf("[PASS] Service hashing is deterministic\n");
}

static void test_hash_rejects_invalid_arguments(void)
{
    size_t hash = 12345U;

    assert(
        log_service_hash(NULL, &hash) ==
        LOG_STATS_INVALID_ARGUMENT
    );
    assert(hash == 12345U);

    assert(
        log_service_hash("", &hash) ==
        LOG_STATS_INVALID_ARGUMENT
    );
    assert(hash == 12345U);

    assert(
        log_service_hash("nginx", NULL) ==
        LOG_STATS_INVALID_ARGUMENT
    );

    printf("[PASS] Service hashing rejects invalid arguments\n");
}


/* ============================================================
 * SERVICE TABLE LOOKUP TESTS
 * ============================================================ */

static void test_lookup_existing_service(void)
{
    log_service_stats_t entries[5] = {0};

    const char *service_name = "nginx";
    size_t index = get_service_hash(service_name) % 5U;

    set_entry(&entries[index], service_name);
    entries[index].records_processed = 42U;

    log_service_table_t table = {
        .entries = entries,
        .capacity = 5U,
        .count = 1U
    };

    const log_service_stats_t *found = NULL;

    assert(
        log_service_table_find(
            &table,
            service_name,
            &found
        ) == LOG_STATS_OK
    );

    assert(found == &entries[index]);
    assert(found->records_processed == 42U);

    printf("[PASS] Existing service is found correctly\n");
}


static void test_lookup_missing_service(void)
{
    log_service_stats_t entries[5] = {0};

    set_entry(&entries[0], "nginx");

    log_service_table_t table = {
        .entries = entries,
        .capacity = 5U,
        .count = 1U
    };

    log_service_stats_t sentinel = {0};
    const log_service_stats_t *found = &sentinel;

    assert(
        log_service_table_find(
            &table,
            "apache",
            &found
        ) == LOG_STATS_NOT_FOUND
    );

    /* Failed lookup must not modify the output pointer. */
    assert(found == &sentinel);

    printf("[PASS] Missing service returns NOT_FOUND\n");
}


static void test_lookup_empty_table(void)
{
    log_service_table_t table = {0};

    log_service_stats_t sentinel = {0};
    const log_service_stats_t *found = &sentinel;

    assert(
        log_service_table_find(
            &table,
            "nginx",
            &found
        ) == LOG_STATS_NOT_FOUND
    );

    assert(found == &sentinel);

    printf("[PASS] Empty table returns NOT_FOUND\n");
}


static void test_lookup_collision_linear_probing(void)
{
    log_service_stats_t entries[5] = {0};

    size_t hash_a = get_service_hash("a");
    size_t hash_f = get_service_hash("f");

    /* These names deliberately map to the same initial bucket. */
    assert(hash_a % 5U == hash_f % 5U);

    size_t first_index = hash_a % 5U;
    size_t second_index = (first_index + 1U) % 5U;

    set_entry(&entries[first_index], "a");
    set_entry(&entries[second_index], "f");

    log_service_table_t table = {
        .entries = entries,
        .capacity = 5U,
        .count = 2U
    };

    const log_service_stats_t *found = NULL;

    assert(
        log_service_table_find(
            &table,
            "f",
            &found
        ) == LOG_STATS_OK
    );

    assert(found == &entries[second_index]);

    printf("[PASS] Linear probing resolves hash collisions\n");
}


static void test_lookup_wraparound(void)
{
    log_service_stats_t entries[5] = {0};

    size_t hash_e = get_service_hash("e");
    size_t hash_j = get_service_hash("j");

    /* Both names start probing at the final bucket. */
    assert(hash_e % 5U == 4U);
    assert(hash_j % 5U == 4U);

    set_entry(&entries[4], "e");
    set_entry(&entries[0], "j");

    log_service_table_t table = {
        .entries = entries,
        .capacity = 5U,
        .count = 2U
    };

    const log_service_stats_t *found = NULL;

    assert(
        log_service_table_find(
            &table,
            "j",
            &found
        ) == LOG_STATS_OK
    );

    assert(found == &entries[0]);

    printf("[PASS] Linear probing wraps around the table\n");
}


static void test_lookup_full_table(void)
{
    log_service_stats_t entries[2] = {0};

    size_t hash_a = get_service_hash("a");
    size_t hash_f = get_service_hash("f");
    size_t hash_k = get_service_hash("k");

    assert(hash_a % 2U == hash_k % 2U);

    set_entry(&entries[hash_a % 2U], "a");
    set_entry(&entries[hash_f % 2U], "f");

    log_service_table_t table = {
        .entries = entries,
        .capacity = 2U,
        .count = 2U
    };

    log_service_stats_t sentinel = {0};
    const log_service_stats_t *found = &sentinel;

    assert(
        log_service_table_find(
            &table,
            "k",
            &found
        ) == LOG_STATS_NOT_FOUND
    );

    assert(found == &sentinel);

    printf("[PASS] Full table lookup terminates safely\n");
}


static void test_lookup_is_case_sensitive(void)
{
    log_service_stats_t entries[5] = {0};

    size_t index = get_service_hash("nginx") % 5U;

    set_entry(&entries[index], "nginx");

    log_service_table_t table = {
        .entries = entries,
        .capacity = 5U,
        .count = 1U
    };

    const log_service_stats_t *found = NULL;

    assert(
        log_service_table_find(
            &table,
            "nginx",
            &found
        ) == LOG_STATS_OK
    );

    assert(found == &entries[index]);

    found = NULL;

    assert(
        log_service_table_find(
            &table,
            "Nginx",
            &found
        ) == LOG_STATS_NOT_FOUND
    );

    assert(found == NULL);

    printf("[PASS] Service lookup is case-sensitive\n");
}


static void test_lookup_rejects_invalid_arguments(void)
{
    log_service_table_t table = {0};

    log_service_stats_t sentinel = {0};
    const log_service_stats_t *found = &sentinel;

    assert(
        log_service_table_find(
            NULL,
            "nginx",
            &found
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    assert(found == &sentinel);

    assert(
        log_service_table_find(
            &table,
            NULL,
            &found
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    assert(found == &sentinel);

    assert(
        log_service_table_find(
            &table,
            "",
            &found
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    assert(found == &sentinel);

    assert(
        log_service_table_find(
            &table,
            "nginx",
            NULL
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    printf("[PASS] Service lookup rejects invalid arguments\n");
}


static void test_lookup_rejects_invalid_table_states(void)
{
    log_service_stats_t entry = {0};

    /* Nonzero count with zero capacity. */
    log_service_table_t invalid_count = {
        .entries = NULL,
        .capacity = 0U,
        .count = 1U
    };

    /* Nonzero capacity without an entries array. */
    log_service_table_t missing_entries = {
        .entries = NULL,
        .capacity = 1U,
        .count = 0U
    };

    /* Zero capacity with a non-NULL entries array. */
    log_service_table_t unexpected_entries = {
        .entries = &entry,
        .capacity = 0U,
        .count = 0U
    };

    /* Occupied count cannot exceed capacity. */
    log_service_table_t excessive_count = {
        .entries = &entry,
        .capacity = 1U,
        .count = 2U
    };

    const log_service_table_t *invalid_tables[] = {
        &invalid_count,
        &missing_entries,
        &unexpected_entries,
        &excessive_count
    };

    log_service_stats_t sentinel = {0};

    for (size_t i = 0;
         i < sizeof(invalid_tables) / sizeof(invalid_tables[0]);
         i++) {

        const log_service_stats_t *found = &sentinel;

        assert(
            log_service_table_find(
                invalid_tables[i],
                "nginx",
                &found
            ) == LOG_STATS_INVALID_ARGUMENT
        );

        assert(found == &sentinel);
    }

    printf("[PASS] Invalid service table states are rejected\n");
}


/* ============================================================
 * SERVICE TABLE RECORDING TESTS
 * ============================================================ */

static log_record_t make_test_record(log_level_t level)
{
    log_record_t record = {
        .timestamp = "2026-12-21T10:00:00",
        .level = level,
        .service = "nginx",
        .message = "Test message"
    };

    return record;
}

static void record_service_level(
    log_service_table_t *table,
    const char *service_name,
    log_level_t level,
    size_t count
)
{
    log_record_t record = make_test_record(level);

    for (size_t i = 0; i < count; i++) {
        assert(
            log_service_table_record(
                table,
                service_name,
                &record
            ) == LOG_STATS_OK
        );
    }
}

static void test_record_first_service(void)
{
    log_service_table_t table = {0};
    char service_name[] = "nginx";
    log_record_t record = make_test_record(LOG_INFO);

    assert(log_service_table_record(&table, service_name, &record) == LOG_STATS_OK);
    assert(table.entries != NULL);
    assert(table.capacity == 16U);
    assert(table.count == 1U);

    const log_service_stats_t *found = NULL;
    assert(log_service_table_find(&table, "nginx", &found) == LOG_STATS_OK);
    assert(found != NULL);
    assert(strcmp(found->service_name, "nginx") == 0);
    assert(found->service_name != service_name);
    assert(found->records_processed == 1U);
    assert(found->severity_counts[LOG_INFO] == 1U);

    printf("[PASS] First service insertion initializes the table\n");
    log_service_table_destroy(&table);
}

static void test_record_copies_service_name(void)
{
    log_service_table_t table = {0};
    char service_name[] = "nginx";
    log_record_t record = make_test_record(LOG_INFO);

    assert(log_service_table_record(&table, service_name, &record) == LOG_STATS_OK);

    /* Mutating the caller's buffer must not change the stored key. */
    service_name[0] = 'X';

    const log_service_stats_t *found = NULL;
    assert(log_service_table_find(&table, "nginx", &found) == LOG_STATS_OK);
    assert(strcmp(found->service_name, "nginx") == 0);

    found = NULL;
    assert(log_service_table_find(&table, "Xginx", &found) == LOG_STATS_NOT_FOUND);
    assert(found == NULL);

    printf("[PASS] Service names are independently owned\n");
    log_service_table_destroy(&table);
}

static void test_record_updates_existing_service(void)
{
    log_service_table_t table = {0};
    log_record_t info_record = make_test_record(LOG_INFO);
    log_record_t error_record = make_test_record(LOG_ERROR);

    assert(log_service_table_record(&table, "nginx", &info_record) == LOG_STATS_OK);

    const log_service_stats_t *before_update = NULL;
    assert(log_service_table_find(&table, "nginx", &before_update) == LOG_STATS_OK);
    assert(before_update->records_processed == 1U);

    assert(log_service_table_record(&table, "nginx", &error_record) == LOG_STATS_OK);

    const log_service_stats_t *after_update = NULL;
    assert(log_service_table_find(&table, "nginx", &after_update) == LOG_STATS_OK);
    assert(table.count == 1U);
    assert(after_update->records_processed == 2U);
    assert(after_update->severity_counts[LOG_INFO] == 1U);
    assert(after_update->severity_counts[LOG_ERROR] == 1U);
    assert(before_update == after_update);

    printf("[PASS] Existing service statistics are updated\n");
    log_service_table_destroy(&table);
}

static void test_record_multiple_services(void)
{
    log_service_table_t table = {0};
    log_record_t record = make_test_record(LOG_INFO);

    assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_OK);
    assert(log_service_table_record(&table, "postgres", &record) == LOG_STATS_OK);
    assert(log_service_table_record(&table, "redis", &record) == LOG_STATS_OK);
    assert(table.count == 3U);

    const char *names[] = {"nginx", "postgres", "redis"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        const log_service_stats_t *found = NULL;
        assert(log_service_table_find(&table, names[i], &found) == LOG_STATS_OK);
        assert(found->records_processed == 1U);
        assert(found->severity_counts[LOG_INFO] == 1U);
    }

    printf("[PASS] Multiple services are stored independently\n");
    log_service_table_destroy(&table);
}

static void test_record_every_severity(void)
{
    log_service_table_t table = {0};
    const log_level_t levels[] = {LOG_DEBUG, LOG_INFO, LOG_WARNING, LOG_ERROR};

    for (size_t i = 0; i < sizeof(levels) / sizeof(levels[0]); i++) {
        log_record_t record = make_test_record(levels[i]);
        assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_OK);
    }

    const log_service_stats_t *found = NULL;
    assert(log_service_table_find(&table, "nginx", &found) == LOG_STATS_OK);
    assert(table.count == 1U);
    assert(found->records_processed == 4U);

    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(found->severity_counts[level] == 1U);
    }

    printf("[PASS] Service statistics track every severity\n");
    log_service_table_destroy(&table);
}

static void test_record_rejects_invalid_arguments(void)
{
    log_service_table_t table = {0};
    log_record_t record = make_test_record(LOG_INFO);

    assert(log_service_table_record(NULL, "nginx", &record) == LOG_STATS_INVALID_ARGUMENT);
    assert(log_service_table_record(&table, NULL, &record) == LOG_STATS_INVALID_ARGUMENT);
    assert(log_service_table_record(&table, "", &record) == LOG_STATS_INVALID_ARGUMENT);
    assert(log_service_table_record(&table, "nginx", NULL) == LOG_STATS_INVALID_ARGUMENT);

    assert(table.entries == NULL);
    assert(table.capacity == 0U);
    assert(table.count == 0U);

    printf("[PASS] Service recording rejects invalid arguments\n");
    log_service_table_destroy(&table);
}

static void test_record_rejects_invalid_severity(void)
{
    log_service_table_t table = {0};
    log_record_t record = make_test_record(LOG_INFO);

    record.level = (log_level_t)-1;
    assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_INVALID_LEVEL);
    assert(table.entries == NULL);
    assert(table.capacity == 0U);
    assert(table.count == 0U);

    record.level = LOG_LEVEL_COUNT;
    assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_INVALID_LEVEL);
    assert(table.entries == NULL);
    assert(table.capacity == 0U);
    assert(table.count == 0U);

    printf("[PASS] Invalid severity values are rejected\n");
    log_service_table_destroy(&table);
}

static void test_record_counter_overflow(void)
{
    log_service_table_t table = {0};
    log_record_t record = make_test_record(LOG_INFO);

    assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_OK);

    size_t index = get_service_hash("nginx") % table.capacity;
    log_service_stats_t *entry = &table.entries[index];

    assert(entry->service_name != NULL);
    assert(strcmp(entry->service_name, "nginx") == 0);

    entry->records_processed = SIZE_MAX;
    size_t original_severity_count = entry->severity_counts[LOG_INFO];

    assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_OVERFLOW);
    assert(entry->records_processed == SIZE_MAX);
    assert(entry->severity_counts[LOG_INFO] == original_severity_count);

    entry->records_processed = 0U;
    entry->severity_counts[LOG_INFO] = SIZE_MAX;

    assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_OVERFLOW);
    assert(entry->records_processed == 0U);
    assert(entry->severity_counts[LOG_INFO] == SIZE_MAX);
    assert(table.count == 1U);

    printf("[PASS] Service counter overflow preserves statistics\n");
    log_service_table_destroy(&table);
}

static void test_record_resolves_collisions(void)
{
    log_service_table_t table = {0};
    log_record_t record = make_test_record(LOG_INFO);
    size_t first_hash = get_service_hash("svc1");
    size_t second_hash = get_service_hash("svc10");

    /* Both names share the same initial bucket in a 16-slot table. */
    assert(first_hash % 16U == second_hash % 16U);

    assert(log_service_table_record(&table, "svc1", &record) == LOG_STATS_OK);
    assert(log_service_table_record(&table, "svc10", &record) == LOG_STATS_OK);

    assert(table.capacity == 16U);
    assert(table.count == 2U);

    const log_service_stats_t *first = NULL;
    const log_service_stats_t *second = NULL;

    assert(log_service_table_find(&table, "svc1", &first) == LOG_STATS_OK);
    assert(log_service_table_find(&table, "svc10", &second) == LOG_STATS_OK);
    assert(first != second);
    assert(first->records_processed == 1U);
    assert(second->records_processed == 1U);

    printf("[PASS] Service insertion resolves hash collisions\n");
    log_service_table_destroy(&table);
}


static void test_record_service_names_are_case_sensitive(void)
{
    log_service_table_t table = {0};
    log_record_t record = make_test_record(LOG_INFO);

    assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_OK);
    assert(log_service_table_record(&table, "Nginx", &record) == LOG_STATS_OK);
    assert(table.count == 2U);

    const log_service_stats_t *lowercase = NULL;
    const log_service_stats_t *mixed_case = NULL;

    assert(log_service_table_find(&table, "nginx", &lowercase) == LOG_STATS_OK);
    assert(log_service_table_find(&table, "Nginx", &mixed_case) == LOG_STATS_OK);
    assert(lowercase != mixed_case);
    assert(strcmp(lowercase->service_name, "nginx") == 0);
    assert(strcmp(mixed_case->service_name, "Nginx") == 0);

    printf("[PASS] Service recording preserves case-sensitive identity\n");
    log_service_table_destroy(&table);
}


static void test_record_resizes_and_preserves_entries(void)
{
    enum { SERVICE_COUNT = 13, INITIAL_CAPACITY = 16 };

    log_service_table_t table = {0};
    char names[SERVICE_COUNT][24];
    const char *owned_names[SERVICE_COUNT] = {0};
    log_record_t record = make_test_record(LOG_WARNING);

    for (size_t i = 0; i < 12U; i++) {
        (void)snprintf(names[i], sizeof(names[i]), "service-%zu", i);
        assert(log_service_table_record(&table, names[i], &record) == LOG_STATS_OK);
    }

    assert(table.capacity == INITIAL_CAPACITY);
    assert(table.count == 12U);

    for (size_t i = 0; i < 12U; i++) {
        const log_service_stats_t *found = NULL;
        assert(log_service_table_find(&table, names[i], &found) == LOG_STATS_OK);
        owned_names[i] = found->service_name;
    }

    (void)snprintf(names[12], sizeof(names[12]), "service-%u", 12U);
    assert(log_service_table_record(&table, names[12], &record) == LOG_STATS_OK);

    assert(table.capacity == 32U);
    assert(table.count == SERVICE_COUNT);

    for (size_t i = 0; i < SERVICE_COUNT; i++) {
        const log_service_stats_t *found = NULL;
        assert(log_service_table_find(&table, names[i], &found) == LOG_STATS_OK);
        assert(found->records_processed == 1U);
        assert(found->severity_counts[LOG_WARNING] == 1U);
        assert(strcmp(found->service_name, names[i]) == 0);

        if (i < 12U) {
            /* Resizing moves slots, not the owned string allocations. */
            assert(found->service_name == owned_names[i]);
        }
    }

    printf("[PASS] Table growth preserves existing entries and name ownership\n");
    log_service_table_destroy(&table);
}

static void test_service_table_destroy_resets_table(void)
{
    log_service_table_t table = {0};

    /* Destroying an empty table is safe. */
    log_service_table_destroy(&table);
    assert(table.entries == NULL);
    assert(table.capacity == 0U);
    assert(table.count == 0U);

    log_record_t record = make_test_record(LOG_ERROR);
    assert(log_service_table_record(&table, "nginx", &record) == LOG_STATS_OK);
    assert(log_service_table_record(&table, "postgres", &record) == LOG_STATS_OK);

    log_service_table_destroy(&table);
    assert(table.entries == NULL);
    assert(table.capacity == 0U);
    assert(table.count == 0U);

    /* Repeated destruction remains safe. */
    log_service_table_destroy(&table);
    log_service_table_destroy(NULL);

    printf("[PASS] Service table destruction releases and resets storage\n");
}


/* ============================================================
 * ALLOCATION FAILURE TESTS
 * ============================================================ */

#define RESIZE_TEST_SERVICE_COUNT 12U
#define RESIZE_TEST_NAME_SIZE 32U


static void populate_resize_test_table(
    log_service_table_t *table,
    char service_names[RESIZE_TEST_SERVICE_COUNT][RESIZE_TEST_NAME_SIZE]
)
{
    log_record_t record = make_test_record(LOG_WARNING);

    for (size_t i = 0; i < RESIZE_TEST_SERVICE_COUNT; i++) {

        snprintf(
            service_names[i],
            RESIZE_TEST_NAME_SIZE,
            "service-%02zu",
            i
        );

        assert(
            log_service_table_record(
                table,
                service_names[i],
                &record
            ) == LOG_STATS_OK
        );
    }

    assert(table->capacity == 16U);
    assert(table->count == RESIZE_TEST_SERVICE_COUNT);
}


static void capture_owned_service_names(
    const log_service_table_t *table,
    char *owned_names[RESIZE_TEST_SERVICE_COUNT],
    char service_names[RESIZE_TEST_SERVICE_COUNT][RESIZE_TEST_NAME_SIZE]
)
{
    for (size_t i = 0; i < RESIZE_TEST_SERVICE_COUNT; i++) {

        const log_service_stats_t *found = NULL;

        assert(
            log_service_table_find(
                table,
                service_names[i],
                &found
            ) == LOG_STATS_OK
        );

        owned_names[i] = found->service_name;
    }
}


static void assert_resize_test_table_unchanged(
    const log_service_table_t *table,
    char *owned_names[RESIZE_TEST_SERVICE_COUNT],
    char service_names[RESIZE_TEST_SERVICE_COUNT][RESIZE_TEST_NAME_SIZE]
)
{
    assert(table->capacity == 16U);
    assert(table->count == RESIZE_TEST_SERVICE_COUNT);

    for (size_t i = 0; i < RESIZE_TEST_SERVICE_COUNT; i++) {

        const log_service_stats_t *found = NULL;

        assert(
            log_service_table_find(
                table,
                service_names[i],
                &found
            ) == LOG_STATS_OK
        );

        assert(found != NULL);
        assert(found->service_name == owned_names[i]);
        assert(strcmp(found->service_name, service_names[i]) == 0);

        assert(found->records_processed == 1U);
        assert(found->severity_counts[LOG_WARNING] == 1U);
    }
}


/*
 * Test failure when copying a service name during initial insertion.
 */
static void test_initial_service_name_allocation_failure(void)
{
    log_service_table_t table = {0};

    log_record_t record = make_test_record(LOG_INFO);

    reset_allocation_failures();

    fail_on_wrapped_malloc_call = 1U;

    log_stats_status_t status =
        log_service_table_record(
            &table,
            "nginx",
            &record
        );

    size_t malloc_calls = wrapped_malloc_calls;
    size_t calloc_calls = wrapped_calloc_calls;

    reset_allocation_failures();

    assert(status == LOG_STATS_NO_MEMORY);

    assert(malloc_calls == 1U);
    assert(calloc_calls == 0U);

    assert(table.entries == NULL);
    assert(table.capacity == 0U);
    assert(table.count == 0U);

    log_service_table_destroy(&table);

    printf("[PASS] Initial service-name allocation failure\n");
}


/*
 * Test failure when allocating the initial entries array.
 *
 * The service-name copy succeeds, but calloc fails.
 * The temporary service-name allocation must be released.
 */
static void test_initial_table_allocation_failure(void)
{
    log_service_table_t table = {0};

    log_record_t record = make_test_record(LOG_INFO);

    reset_allocation_failures();

    fail_on_wrapped_calloc_call = 1U;

    log_stats_status_t status =
        log_service_table_record(
            &table,
            "nginx",
            &record
        );

    size_t malloc_calls = wrapped_malloc_calls;
    size_t calloc_calls = wrapped_calloc_calls;

    reset_allocation_failures();

    assert(status == LOG_STATS_NO_MEMORY);

    assert(malloc_calls == 1U);
    assert(calloc_calls == 1U);

    assert(table.entries == NULL);
    assert(table.capacity == 0U);
    assert(table.count == 0U);

    log_service_table_destroy(&table);

    printf("[PASS] Initial table allocation failure\n");
}


/*
 * Test service-name allocation failure when resizing.
 *
 * Twelve entries occupy the 75% load-factor threshold of
 * the initial 16-slot table.
 *
 * The next distinct insertion requires resizing.
 */
static void test_resize_service_name_allocation_failure(void)
{
    log_service_table_t table = {0};

    char service_names[RESIZE_TEST_SERVICE_COUNT]
                      [RESIZE_TEST_NAME_SIZE];

    char *owned_names[RESIZE_TEST_SERVICE_COUNT] = {0};

    populate_resize_test_table(&table, service_names);

    capture_owned_service_names(
        &table,
        owned_names,
        service_names
    );

    log_record_t record = make_test_record(LOG_ERROR);

    reset_allocation_failures();

    fail_on_wrapped_malloc_call = 1U;

    log_stats_status_t status =
        log_service_table_record(
            &table,
            "service-new",
            &record
        );

    size_t malloc_calls = wrapped_malloc_calls;
    size_t calloc_calls = wrapped_calloc_calls;

    reset_allocation_failures();

    assert(status == LOG_STATS_NO_MEMORY);

    assert(malloc_calls == 1U);
    assert(calloc_calls == 0U);

    assert_resize_test_table_unchanged(
        &table,
        owned_names,
        service_names
    );

    const log_service_stats_t *found = NULL;

    assert(
        log_service_table_find(
            &table,
            "service-new",
            &found
        ) == LOG_STATS_NOT_FOUND
    );

    log_service_table_destroy(&table);

    printf("[PASS] Service-name allocation failure during resizing\n");
}


/*
 * Test entries-array allocation failure during resizing.
 *
 * The new service-name copy succeeds, but allocation of the
 * replacement entries array fails.
 *
 * All old entries and their owned names must remain intact.
 */
static void test_resize_table_allocation_failure(void)
{
    log_service_table_t table = {0};

    char service_names[RESIZE_TEST_SERVICE_COUNT]
                      [RESIZE_TEST_NAME_SIZE];

    char *owned_names[RESIZE_TEST_SERVICE_COUNT] = {0};

    populate_resize_test_table(&table, service_names);

    capture_owned_service_names(
        &table,
        owned_names,
        service_names
    );

    log_record_t record = make_test_record(LOG_ERROR);

    reset_allocation_failures();

    fail_on_wrapped_calloc_call = 1U;

    log_stats_status_t status =
        log_service_table_record(
            &table,
            "service-new",
            &record
        );

    size_t malloc_calls = wrapped_malloc_calls;
    size_t calloc_calls = wrapped_calloc_calls;

    reset_allocation_failures();

    assert(status == LOG_STATS_NO_MEMORY);

    assert(malloc_calls == 1U);
    assert(calloc_calls == 1U);

    assert_resize_test_table_unchanged(
        &table,
        owned_names,
        service_names
    );

    const log_service_stats_t *found = NULL;

    assert(
        log_service_table_find(
            &table,
            "service-new",
            &found
        ) == LOG_STATS_NOT_FOUND
    );

    log_service_table_destroy(&table);

    printf("[PASS] Replacement-array allocation failure during resizing\n");
}




static void test_worker_record_allocation_failure_preserves_all_counters(void)
{
    log_worker_stats_t worker = {0};
    log_record_t record = make_test_record(LOG_ERROR);

    reset_allocation_failures();
    fail_on_wrapped_malloc_call = 1U;

    log_stats_status_t status = log_worker_stats_record(&worker, &record);

    size_t malloc_calls = wrapped_malloc_calls;
    reset_allocation_failures();

    assert(status == LOG_STATS_NO_MEMORY);
    assert(malloc_calls == 1U);
    assert(worker.records_processed == 0U);
    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(worker.severity_counts[level] == 0U);
    }
    assert(worker.service_stats.entries == NULL);
    assert(worker.service_stats.capacity == 0U);
    assert(worker.service_stats.count == 0U);

    log_service_table_destroy(&worker.service_stats);

    printf("[PASS] Worker severity counters remain unchanged when service allocation fails\n");
}


static void test_service_aggregation_preserves_partial_table_on_allocation_failure(void)
{
    log_worker_stats_t worker = {0};
    log_record_t record = make_test_record(LOG_INFO);

    assert(log_worker_stats_record(&worker, &record) == LOG_STATS_OK);
    record.service = "database";
    record.level = LOG_ERROR;
    assert(log_worker_stats_record(&worker, &record) == LOG_STATS_OK);

    const char *first_source_name = NULL;
    const char *second_source_name = NULL;

    for (size_t slot = 0; slot < worker.service_stats.capacity; slot++) {
        const log_service_stats_t *entry = &worker.service_stats.entries[slot];
        if (entry->service_name == NULL) {
            continue;
        }
        if (first_source_name == NULL) {
            first_source_name = entry->service_name;
        } else {
            second_source_name = entry->service_name;
        }
    }

    assert(first_source_name != NULL);
    assert(second_source_name != NULL);

    log_service_table_t aggregate = {0};
    reset_allocation_failures();
    fail_on_wrapped_malloc_call = 2U;

    log_stats_status_t status =
        log_service_table_aggregate(&worker, 1U, &aggregate);

    size_t malloc_calls = wrapped_malloc_calls;
    reset_allocation_failures();

    assert(status == LOG_STATS_NO_MEMORY);
    assert(malloc_calls == 2U);
    assert(aggregate.count == 1U);

    const log_service_stats_t *found = NULL;
    assert(log_service_table_find(
        &aggregate, first_source_name, &found
    ) == LOG_STATS_OK);
    assert(found->records_processed == 1U);

    assert(log_service_table_find(
        &aggregate, second_source_name, &found
    ) == LOG_STATS_NOT_FOUND);

    log_service_table_destroy(&worker.service_stats);
    log_service_table_destroy(&aggregate);

    printf("[PASS] Service aggregation preserves a valid partial result on allocation failure\n");
}

/* ============================================================
 * SERVICE ERROR RANKING TESTS
 * ============================================================ */

static void test_rank_services_by_error_count(void)
{
    log_service_table_t table = {0};

    record_service_level(&table, "payment-api", LOG_ERROR, 5);
    record_service_level(&table, "authentication", LOG_ERROR, 3);
    record_service_level(&table, "notification", LOG_ERROR, 1);

    /* This service has records but no errors. */
    record_service_level(&table, "inventory", LOG_INFO, 4);

    log_service_stats_t *original_entries = table.entries;
    size_t original_capacity = table.capacity;
    size_t original_count = table.count;

    log_service_error_rank_t *ranked = NULL;
    size_t ranked_count = 0U;

    assert(
        log_service_table_rank_errors(
            &table,
            10U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_OK
    );

    assert(ranked != NULL);
    assert(ranked_count == 3U);

    assert(strcmp(ranked[0].service->service_name, "payment-api") == 0);
    assert(ranked[0].error_count == 5U);

    assert(strcmp(ranked[1].service->service_name, "authentication") == 0);
    assert(ranked[1].error_count == 3U);

    assert(strcmp(ranked[2].service->service_name, "notification") == 0);
    assert(ranked[2].error_count == 1U);

    /* Services without errors must not appear. */
    for (size_t i = 0; i < ranked_count; i++) {
        assert(strcmp(ranked[i].service->service_name, "inventory") != 0);
    }

    /* Ranking must not modify the original table. */
    assert(table.entries == original_entries);
    assert(table.capacity == original_capacity);
    assert(table.count == original_count);

    const log_service_stats_t *inventory = NULL;

    assert(
        log_service_table_find(
            &table,
            "inventory",
            &inventory
        ) == LOG_STATS_OK
    );

    assert(inventory->records_processed == 4U);
    assert(inventory->severity_counts[LOG_INFO] == 4U);
    assert(inventory->severity_counts[LOG_ERROR] == 0U);

    printf("[PASS] Services are ranked by descending error count\n");

    free(ranked);
    log_service_table_destroy(&table);
}


static void test_rank_ties_alphabetically(void)
{
    log_service_table_t table = {0};

    record_service_level(&table, "zulu", LOG_ERROR, 2);
    record_service_level(&table, "alpha", LOG_ERROR, 2);
    record_service_level(&table, "bravo", LOG_ERROR, 2);
    record_service_level(&table, "API", LOG_ERROR, 2);

    log_service_error_rank_t *ranked = NULL;
    size_t ranked_count = 0U;

    assert(
        log_service_table_rank_errors(
            &table,
            10U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_OK
    );

    assert(ranked_count == 4U);

    /* strcmp() ordering is bytewise and case-sensitive. */
    assert(strcmp(ranked[0].service->service_name, "API") == 0);
    assert(strcmp(ranked[1].service->service_name, "alpha") == 0);
    assert(strcmp(ranked[2].service->service_name, "bravo") == 0);
    assert(strcmp(ranked[3].service->service_name, "zulu") == 0);

    printf("[PASS] Equal error counts are ranked alphabetically\n");

    free(ranked);
    log_service_table_destroy(&table);
}


static void test_rank_respects_result_limit(void)
{
    log_service_table_t table = {0};

    record_service_level(&table, "service-a", LOG_ERROR, 5);
    record_service_level(&table, "service-b", LOG_ERROR, 4);
    record_service_level(&table, "service-c", LOG_ERROR, 3);
    record_service_level(&table, "service-d", LOG_ERROR, 2);

    log_service_error_rank_t *ranked = NULL;
    size_t ranked_count = 0U;

    assert(
        log_service_table_rank_errors(
            &table,
            2U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_OK
    );

    assert(ranked != NULL);
    assert(ranked_count == 2U);

    assert(strcmp(ranked[0].service->service_name, "service-a") == 0);
    assert(ranked[0].error_count == 5U);

    assert(strcmp(ranked[1].service->service_name, "service-b") == 0);
    assert(ranked[1].error_count == 4U);

    printf("[PASS] Ranking respects the requested result limit\n");

    free(ranked);
    log_service_table_destroy(&table);
}


static void test_rank_empty_and_zero_error_tables(void)
{
    log_service_table_t empty_table = {0};

    log_service_error_rank_t sentinel = {0};
    log_service_error_rank_t *ranked = &sentinel;
    size_t ranked_count = 99U;

    /* A zero-initialized empty table is valid. */
    assert(
        log_service_table_rank_errors(
            &empty_table,
            5U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_OK
    );

    assert(ranked == NULL);
    assert(ranked_count == 0U);

    log_service_table_t table = {0};

    record_service_level(&table, "api", LOG_INFO, 3);
    record_service_level(&table, "database", LOG_WARNING, 2);

    ranked = &sentinel;
    ranked_count = 99U;

    /* Non-empty table, but no ERROR records. */
    assert(
        log_service_table_rank_errors(
            &table,
            5U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_OK
    );

    assert(ranked == NULL);
    assert(ranked_count == 0U);

    /* Zero result limit must also succeed. */
    record_service_level(&table, "payment-api", LOG_ERROR, 3);

    ranked = &sentinel;
    ranked_count = 99U;

    assert(
        log_service_table_rank_errors(
            &table,
            0U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_OK
    );

    assert(ranked == NULL);
    assert(ranked_count == 0U);

    printf("[PASS] Empty tables, zero-error tables and zero limits\n");

    log_service_table_destroy(&table);
}


static void test_rank_rejects_invalid_arguments(void)
{
    log_service_table_t table = {0};
    record_service_level(&table, "api", LOG_ERROR, 2);

    log_service_error_rank_t sentinel = {0};
    log_service_error_rank_t *ranked = &sentinel;
    size_t ranked_count = 77U;

    assert(
        log_service_table_rank_errors(
            NULL,
            5U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    assert(ranked == &sentinel);
    assert(ranked_count == 77U);

    assert(
        log_service_table_rank_errors(
            &table,
            5U,
            NULL,
            &ranked_count
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    assert(ranked_count == 77U);

    assert(
        log_service_table_rank_errors(
            &table,
            5U,
            &ranked,
            NULL
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    assert(ranked == &sentinel);
    assert(ranked_count == 77U);

    printf("[PASS] Ranking rejects invalid arguments safely\n");

    log_service_table_destroy(&table);
}


static void test_rank_rejects_invalid_table_states(void)
{
    log_service_stats_t entry = {0};

    entry.service_name = "api";
    entry.severity_counts[LOG_ERROR] = 1U;

    log_service_table_t invalid_table = {
        .entries = &entry,
        .capacity = 1U,
        .count = 0U
    };

    log_service_error_rank_t sentinel = {0};
    log_service_error_rank_t *ranked = &sentinel;
    size_t ranked_count = 55U;

    /* Occupied-slot count does not match table->count. */
    assert(
        log_service_table_rank_errors(
            &invalid_table,
            5U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    assert(ranked == &sentinel);
    assert(ranked_count == 55U);

    /* Table count cannot exceed capacity. */
    invalid_table.count = 2U;

    assert(
        log_service_table_rank_errors(
            &invalid_table,
            5U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    /* Occupied entries cannot have empty service names. */
    invalid_table.count = 1U;
    entry.service_name = "";

    assert(
        log_service_table_rank_errors(
            &invalid_table,
            5U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    /* A positive capacity requires a non-NULL slot array. */
    invalid_table.entries = NULL;
    invalid_table.capacity = 1U;
    invalid_table.count = 0U;

    assert(
        log_service_table_rank_errors(
            &invalid_table,
            5U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    /* A zero capacity requires a NULL slot array and zero count. */
    invalid_table.entries = &entry;
    invalid_table.capacity = 0U;
    invalid_table.count = 0U;

    assert(
        log_service_table_rank_errors(
            &invalid_table,
            5U,
            &ranked,
            &ranked_count
        ) == LOG_STATS_INVALID_ARGUMENT
    );

    assert(ranked == &sentinel);
    assert(ranked_count == 55U);

    printf("[PASS] Ranking rejects inconsistent service tables\n");
}


static void test_rank_allocation_failure_preserves_outputs(void)
{
    log_service_table_t table = {0};

    record_service_level(&table, "payment-api", LOG_ERROR, 5);
    record_service_level(&table, "authentication", LOG_ERROR, 3);

    log_service_error_rank_t sentinel = {0};
    log_service_error_rank_t *ranked = &sentinel;
    size_t ranked_count = 123U;

    reset_allocation_failures();
    fail_on_wrapped_malloc_call = 1U;

    log_stats_status_t status =
        log_service_table_rank_errors(
            &table,
            5U,
            &ranked,
            &ranked_count
        );

    size_t malloc_calls = wrapped_malloc_calls;

    reset_allocation_failures();

    assert(status == LOG_STATS_NO_MEMORY);
    assert(malloc_calls == 1U);

    /* Failed ranking must not overwrite caller outputs. */
    assert(ranked == &sentinel);
    assert(ranked_count == 123U);

    printf("[PASS] Ranking allocation failure preserves caller outputs\n");

    log_service_table_destroy(&table);
}


/* ============================================================
 * TEST RUNNER
 * ============================================================ */

int main(void)
{
    printf("========== SERVICE HASH TESTS ==========\n");

    test_hash_known_values();
    test_hash_is_deterministic();
    test_hash_rejects_invalid_arguments();

    printf("\n========== SERVICE TABLE LOOKUP TESTS ==========\n");

    test_lookup_existing_service();
    test_lookup_missing_service();
    test_lookup_empty_table();
    test_lookup_collision_linear_probing();
    test_lookup_wraparound();
    test_lookup_full_table();
    test_lookup_is_case_sensitive();
    test_lookup_rejects_invalid_arguments();
    test_lookup_rejects_invalid_table_states();

    printf("\n========== SERVICE TABLE RECORDING TESTS ==========\n");

    test_record_first_service();
    test_record_copies_service_name();
    test_record_updates_existing_service();
    test_record_multiple_services();
    test_record_every_severity();
    test_record_rejects_invalid_arguments();
    test_record_rejects_invalid_severity();
    test_record_counter_overflow();
    test_record_resolves_collisions();
    test_record_service_names_are_case_sensitive();
    test_record_resizes_and_preserves_entries();
    test_service_table_destroy_resets_table();

    printf("\n========== SERVICE TABLE ALLOCATION FAILURE TESTS ==========\n");

    test_initial_service_name_allocation_failure();
    test_initial_table_allocation_failure();
    test_resize_service_name_allocation_failure();
    test_resize_table_allocation_failure();
    test_worker_record_allocation_failure_preserves_all_counters();
    test_service_aggregation_preserves_partial_table_on_allocation_failure();

    printf("\n========== SERVICE ERROR RANKING TESTS ==========\n");

    test_rank_services_by_error_count();
    test_rank_ties_alphabetically();
    test_rank_respects_result_limit();
    test_rank_empty_and_zero_error_tables();
    test_rank_rejects_invalid_arguments();
    test_rank_rejects_invalid_table_states();
    test_rank_allocation_failure_preserves_outputs();

    printf("\nAll service table tests passed.\n");

    return 0;
}