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

# Help and argument validation.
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

# Create a path containing spaces and a mix of valid and malformed records.
INPUT_FILE="$TMP_DIR/sample input.log"
printf '%s\n' \
    '2026-12-20T10:00:00Z|INFO|auth|First record' \
    'MALFORMED RECORD' \
    '2026-12-20T10:00:02Z|ERROR|database|Second record' \
    > "$INPUT_FILE"

# Sequential processing is the default mode.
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

# Short options and explicit sequential mode.
run_expect_status 0 -i "$INPUT_FILE" -m sequential
assert_contains "$TMP_DIR/stdout" "Mode: sequential"
assert_contains "$TMP_DIR/stdout" "Records processed: 2"

# Parallel processing with a small bounded queue exercises backpressure.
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

# Parallel mode defaults are applied when worker options are omitted.
run_expect_status 0 --input "$INPUT_FILE" --mode parallel
assert_contains "$TMP_DIR/stdout" "Workers: 4"
assert_contains "$TMP_DIR/stdout" "Queue capacity: 64"

# Input-open errors are processing failures, not CLI syntax failures.
run_expect_status 1 --input "$TMP_DIR/does-not-exist.log"
assert_contains "$TMP_DIR/stderr" "could not open the input file"

printf '%s\n' '[PASS] CLI help and argument validation'
printf '%s\n' '[PASS] Sequential CLI processing and partial-format accounting'
printf '%s\n' '[PASS] Parallel CLI processing with bounded queue'
printf '%s\n' '[PASS] CLI input-open error reporting'
printf '%s\n' 'All CLI integration tests passed.'
