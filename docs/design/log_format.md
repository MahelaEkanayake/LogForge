# Log Format Specification

## 1. Purpose

This document defines the initial text format accepted by the LogForge M1 parser. It is the contract between a log producer (or test input) and the parser.

## 2. Record syntax

The initial format contains four fields separated by the pipe character (`|`):

```text
timestamp|severity|service|message
```

Example:

```text
2026-12-17 17:20:00|ERROR|storage|Disk almost full
```

The first three pipe characters delimit the timestamp, severity, and service fields. The remainder of the input after the third delimiter is the message.

## 3. Fields

| Field | Required | Current parser rule | Example |
|---|---|---|---|
| Timestamp | Yes | Must not be empty; timestamp syntax is not validated | `2026-12-17 17:20:00` |
| Severity | Yes | Must exactly match one supported uppercase value | `ERROR` |
| Service | Yes | Must not be empty | `storage` |
| Message | Yes | Must not be empty | `Disk almost full` |

All four fields must be non-empty for a record to be accepted by the current implementation.

## 4. Supported severity values

| Text value | Enum constant | Current numeric value |
|---|---|---:|
| `DEBUG` | `LOG_DEBUG` | 0 |
| `INFO` | `LOG_INFO` | 1 |
| `WARNING` | `LOG_WARNING` | 2 |
| `ERROR` | `LOG_ERROR` | 3 |

Severity matching is case-sensitive. For example, `ERROR` is accepted but `error` and `TRACE` are rejected.

## 5. Delimiter rules

- The first three `|` characters delimit the first three fields.
- The timestamp, severity, and service fields therefore cannot contain a literal `|` in this format.
- The message is the remainder after the third delimiter. It may contain additional `|` characters; those characters are treated as message content.
- An empty timestamp, severity, service, or message is rejected.

## 6. Newline handling

The M1 parser does not trim line endings. A newline or carriage-return character supplied at the end of the input remains part of the message field. The future file-reader component must define and implement the chosen line-ending normalization policy before passing records to the parser. Until then, callers that require normalized messages must remove line endings themselves.

## 7. Timestamp validation

The current parser only checks that the timestamp field is non-empty. It does not validate date/time syntax, timezone, calendar validity, or timestamp ordering. Such validation is outside the current M1 scope.

## 8. Malformed input

The parser rejects:

- A null input pointer.
- A null output-record pointer.
- Input with fewer than three delimiters.
- An empty required field.
- A severity value outside the supported set.

The parser returns `-1` for these cases. It returns `0` when parsing succeeds.

## 9. Known limitations and future decisions

The initial format is intentionally simple. Future format revisions may specify escaping or quoting if delimiters must be allowed in timestamp, severity, or service fields; structured timestamp validation; optional fields; severity extensions; and a documented maximum record size. These changes must be reflected in both the parser tests and this specification.
