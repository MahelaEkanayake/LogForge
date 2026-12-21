#!/bin/sh

set -eu

APP=${1:-./build/logforge}
TMP_DIR=$(mktemp -d "${TMPDIR:-/tmp}/logforge-cli.XXXXXX")

cleanup()
{
    rm -rf "$TMP_DIR"
}

trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail()
{
    printf 'CLI TEST FAILURE: %s\n' "$1" >&2

    if [ -f "$TMP_DIR/stdout" ]; then
        printf '%s\n' '--- stdout ---' >&2
        cat "$TMP_DIR/stdout" >&2
    fi

    if [ -f "$TMP_DIR/stderr" ]; then
        printf '%s\n' '--- stderr ---' >&2
        cat "$TMP_DIR/stderr" >&2
    fi

    exit 1
}

assert_contains()
{
    file=$1
    expected=$2

    if ! grep -Fq -e "$expected" "$file"; then
        fail "expected '$expected' in $file"
    fi
}

assert_ranking_rows()
{
    file=$1
    expected=$2

    actual=$(
        awk '
            /^TOP ERROR-PRONE SERVICES$/ {
                in_ranking = 1
                next
            }

            in_ranking && /^Workers:/ {
                in_ranking = 0
            }

            in_ranking && $1 ~ /^[0-9]+$/ {
                print $1, $2, $3
            }
        ' "$file"
    )

    if [ "$actual" != "$expected" ]; then
        printf 'Expected ranking:\n%s\n' "$expected" >&2
        printf 'Actual ranking:\n%s\n' "$actual" >&2
        fail "service error ranking does not match expected order"
    fi
}

run_expect_status()
{
    expected_status=$1
    shift

    if "$APP" "$@" >"$TMP_DIR/stdout" 2>"$TMP_DIR/stderr"; then
        actual_status=0
    else
        actual_status=$?
    fi

    if [ "$actual_status" -ne "$expected_status" ]; then
        fail "expected exit status $expected_status, got $actual_status"
    fi
}

# ============================================================
# CLI HELP AND ARGUMENT VALIDATION
# ============================================================

run_expect_status 0 --help
assert_contains "$TMP_DIR/stdout" "Usage:"
assert_contains "$TMP_DIR/stdout" "--queue-capacity"

run_expect_status 0 -h
assert_contains "$TMP_DIR/stdout" "Usage:"

run_expect_status 2
assert_contains "$TMP_DIR/stderr" "an input path is required"

run_expect_status 2 --unknown
assert_contains "$TMP_DIR/stderr" "unknown option"

run_expect_status 2 --input --mode parallel
assert_contains "$TMP_DIR/stderr" "option --input requires a value"

run_expect_status 2 --input data/sample.log --mode invalid
assert_contains "$TMP_DIR/stderr" "invalid mode"

run_expect_status 2 --input data/sample.log --workers 2
assert_contains "$TMP_DIR/stderr" "require --mode parallel"

run_expect_status 2 --input data/sample.log --mode parallel --workers 0
assert_contains "$TMP_DIR/stderr" "worker count must be a positive integer"

run_expect_status 2 --input data/sample.log --mode parallel --queue-capacity 0
assert_contains "$TMP_DIR/stderr" "queue capacity must be a positive integer"

run_expect_status 2 --input data/sample.log --input data/sample.log
assert_contains "$TMP_DIR/stderr" "input path was specified more than once"

run_expect_status 2 --input data/sample.log --mode parallel --workers 184467440737095516160
assert_contains "$TMP_DIR/stderr" "worker count must be a positive integer"


# ============================================================
# BASIC SEQUENTIAL PROCESSING
# ============================================================

INPUT_FILE="$TMP_DIR/sample input.log"

printf '%s\n' \
    '2026-12-20T10:00:00Z|INFO|auth|First record' \
    'MALFORMED RECORD' \
    '2026-12-20T10:00:02Z|ERROR|database|Second record' \
    > "$INPUT_FILE"

run_expect_status 0 --input "$INPUT_FILE"

assert_contains "$TMP_DIR/stdout" "First record"
assert_contains "$TMP_DIR/stdout" "Second record"
assert_contains "$TMP_DIR/stdout" "Mode: sequential"
assert_contains "$TMP_DIR/stdout" "Lines read: 3"
assert_contains "$TMP_DIR/stdout" "Records accepted: 2"
assert_contains "$TMP_DIR/stdout" "Records processed: 2"
assert_contains "$TMP_DIR/stdout" "Invalid records: 1"
assert_contains "$TMP_DIR/stdout" "Distinct services: 2"
assert_contains "$TMP_DIR/stdout" "Service: auth | records=1"
assert_contains "$TMP_DIR/stdout" "Service: database | records=1"

# Only database has ERROR records.
# Verify that fewer than five eligible services are displayed.
assert_ranking_rows "$TMP_DIR/stdout" "1 database 1"


# ============================================================
# EXPLICIT SEQUENTIAL MODE
# ============================================================

run_expect_status 0 -i "$INPUT_FILE" -m sequential

assert_contains "$TMP_DIR/stdout" "Mode: sequential"
assert_contains "$TMP_DIR/stdout" "Records processed: 2"
assert_ranking_rows "$TMP_DIR/stdout" "1 database 1"


# ============================================================
# PARALLEL PROCESSING
# ============================================================

run_expect_status 0 \
    --input "$INPUT_FILE" \
    --mode parallel \
    --workers 2 \
    --queue-capacity 1

assert_contains "$TMP_DIR/stdout" "First record"
assert_contains "$TMP_DIR/stdout" "Second record"
assert_contains "$TMP_DIR/stdout" "Mode: parallel"
assert_contains "$TMP_DIR/stdout" "Lines read: 3"
assert_contains "$TMP_DIR/stdout" "Records accepted: 2"
assert_contains "$TMP_DIR/stdout" "Records processed: 2"
assert_contains "$TMP_DIR/stdout" "Invalid records: 1"
assert_contains "$TMP_DIR/stdout" "Workers: 2"
assert_contains "$TMP_DIR/stdout" "Queue capacity: 1"
assert_contains "$TMP_DIR/stdout" "Distinct services: 2"
assert_contains "$TMP_DIR/stdout" "Service: auth | records=1"
assert_contains "$TMP_DIR/stdout" "Service: database | records=1"

# Verify fewer-than-five behaviour in parallel mode.
assert_ranking_rows "$TMP_DIR/stdout" "1 database 1"


# ============================================================
# PARALLEL DEFAULT CONFIGURATION
# ============================================================

run_expect_status 0 --input "$INPUT_FILE" --mode parallel

assert_contains "$TMP_DIR/stdout" "Workers: 4"
assert_contains "$TMP_DIR/stdout" "Queue capacity: 64"


# ============================================================
# INPUT ERROR HANDLING
# ============================================================

run_expect_status 1 --input "$TMP_DIR/does-not-exist.log"

assert_contains "$TMP_DIR/stderr" "could not open the input file"


# ============================================================
# SERVICE ERROR RANKING INTEGRATION TESTS
# ============================================================

RANKING_FILE="$TMP_DIR/ranking.log"

printf '%s\n' \
    '2026-12-20T11:00:00Z|ERROR|payment-api|Payment error 1' \
    '2026-12-20T11:00:01Z|ERROR|payment-api|Payment error 2' \
    '2026-12-20T11:00:02Z|ERROR|payment-api|Payment error 3' \
    '2026-12-20T11:00:03Z|ERROR|payment-api|Payment error 4' \
    '2026-12-20T11:00:04Z|ERROR|payment-api|Payment error 5' \
    '2026-12-20T11:00:05Z|ERROR|zeta-api|Zeta error 1' \
    '2026-12-20T11:00:06Z|ERROR|zeta-api|Zeta error 2' \
    '2026-12-20T11:00:07Z|ERROR|zeta-api|Zeta error 3' \
    '2026-12-20T11:00:08Z|ERROR|alpha-api|Alpha error 1' \
    '2026-12-20T11:00:09Z|ERROR|alpha-api|Alpha error 2' \
    '2026-12-20T11:00:10Z|ERROR|alpha-api|Alpha error 3' \
    '2026-12-20T11:00:11Z|ERROR|catalog-api|Catalog error 1' \
    '2026-12-20T11:00:12Z|ERROR|catalog-api|Catalog error 2' \
    '2026-12-20T11:00:13Z|ERROR|jobs-api|Jobs error 1' \
    '2026-12-20T11:00:14Z|ERROR|extra-api|Extra error 1' \
    '2026-12-20T11:00:15Z|INFO|healthy-api|Healthy record' \
    > "$RANKING_FILE"

EXPECTED_RANKING=$(printf '%s\n' \
    '1 payment-api 5' \
    '2 alpha-api 3' \
    '3 zeta-api 3' \
    '4 catalog-api 2' \
    '5 extra-api 1')


# ------------------------------------------------------------
# SEQUENTIAL RANKING
# ------------------------------------------------------------

run_expect_status 0 --input "$RANKING_FILE"

assert_contains "$TMP_DIR/stdout" "TOP ERROR-PRONE SERVICES"

assert_ranking_rows "$TMP_DIR/stdout" "$EXPECTED_RANKING"


# ------------------------------------------------------------
# PARALLEL RANKING
# ------------------------------------------------------------

run_expect_status 0 \
    --input "$RANKING_FILE" \
    --mode parallel \
    --workers 4 \
    --queue-capacity 2

assert_contains "$TMP_DIR/stdout" "TOP ERROR-PRONE SERVICES"

assert_ranking_rows "$TMP_DIR/stdout" "$EXPECTED_RANKING"


# ============================================================
# NO-ERROR SCENARIO
# ============================================================

NO_ERROR_FILE="$TMP_DIR/no-errors.log"

printf '%s\n' \
    '2026-12-20T12:00:00Z|INFO|auth|Authentication successful' \
    '2026-12-20T12:00:01Z|WARNING|database|Slow query' \
    > "$NO_ERROR_FILE"

run_expect_status 0 --input "$NO_ERROR_FILE"

assert_contains "$TMP_DIR/stdout" \
    "No services have recorded ERROR entries."

assert_ranking_rows "$TMP_DIR/stdout" ""


# ============================================================
# TEST RESULTS
# ============================================================

printf '%s\n' '[PASS] CLI help and argument validation'
printf '%s\n' '[PASS] Sequential CLI processing and partial-format accounting'
printf '%s\n' '[PASS] Parallel CLI processing with bounded queue'
printf '%s\n' '[PASS] CLI input-open error reporting'

printf '%s\n' '[PASS] Fewer-than-five sequential ranking'
printf '%s\n' '[PASS] Fewer-than-five parallel ranking'
printf '%s\n' '[PASS] Sequential service error ranking'
printf '%s\n' '[PASS] Parallel service error ranking'
printf '%s\n' '[PASS] Empty error ranking'

printf '%s\n' 'All CLI integration tests passed.'