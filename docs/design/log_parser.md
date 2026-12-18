# Log Parser Design

## 1. Purpose

The parser converts one mutable, null-terminated input line in the format described in [Log Format Specification](log_format.md) into a `log_record_t` structure.

## 2. Public interface

Declared across the public headers:

```c
/* include/log_parser.h */
int parse_log_level(const char *text, log_level_t *level);
int parse_log_line(char *line, log_record_t *record);

/* include/log_record.h */
const char *log_level_name(log_level_t level);
```

The implementations are in `src/log_parser.c`.

### `parse_log_level()`

- Input: a null-terminated severity string and a non-null output pointer.
- Success: writes the corresponding `log_level_t` and returns `0`.
- Failure: returns `-1` for null arguments or an unsupported severity.

### `parse_log_line()`

- Input: a mutable, null-terminated line and a non-null output structure.
- Success: populates the output record with pointers into the supplied line and returns `0`.
- Failure: returns `-1` for invalid arguments or malformed input.
- The function does not allocate or free memory.

## 3. Parsing algorithm

The parser performs the following operations:

1. Validate that both pointers are non-null.
2. Reset the output structure to a known zero-initialized state.
3. Locate the first three pipe delimiters without modifying the input.
4. Reject missing delimiters and empty required fields.
5. Temporarily replace the second delimiter with `\0` so the severity field is a standalone C string.
6. Convert the severity text to `log_level_t` using `parse_log_level()`.
7. If severity conversion fails, restore the temporarily replaced delimiter and return failure.
8. Replace the first and third delimiters with `\0`.
9. Populate the record's timestamp, severity, service, and message members.
10. Return success.

## 4. In-place parsing and memory layout

For input:

```text
2026-12-17 17:20:00|ERROR|storage|Disk almost full
```

the parser inserts null terminators at the first three delimiters. The same input buffer then contains four adjacent C strings:

```text
2026-12-17 17:20:00\0ERROR\0storage\0Disk almost full\0
```

The record members point to the starts of those fields. The strings are not separately allocated or copied.

## 5. Lifetime and mutability contract

The caller supplies and owns the input buffer. The buffer must be writable because parsing replaces delimiters with null terminators. The buffer must remain alive and unchanged while any record field is read.

The record's string members are declared as `const char *`, preventing callers from modifying characters through those member pointers. This does not make the original buffer intrinsically immutable; another writable alias could still modify it.

The parser does not take ownership of the input buffer and must not free it. A caller that needs independent lifetime should copy the input into storage it owns, as `create_log_task()` does.

## 6. Error behaviour

For non-null arguments, the output structure is reset before parsing. Missing delimiters and empty-field validation happen before permanent input modification. Severity conversion temporarily changes the second delimiter and restores it if conversion fails. On success, the three delimiters remain replaced with null terminators.

Callers must always check the return code. A record must not be treated as valid after a failed parse.

## 7. Complexity

The parser scans the input to find three delimiters and compares the severity against a small fixed set of strings. Its time complexity is O(n) in the input length. It uses O(1) additional space and performs no dynamic allocation.

## 8. Current limitations

- The input must be a valid null-terminated writable character array.
- Timestamp syntax is not validated beyond checking that the field is non-empty.
- Severity matching is uppercase and case-sensitive.
- Empty required fields are rejected.
- The parser does not trim newline or carriage-return characters.
- Additional `|` characters after the third delimiter are part of the message.
- No escaping mechanism is defined for delimiters in the first three fields.
