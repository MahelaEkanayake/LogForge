# ADR-001: Parse log fields in place

- **Status:** Accepted for the initial M1 implementation
- **Date:** 2026-12-18
- **Decision owners:** LogForge project

## Context

The parser must convert a delimited input line into timestamp, severity, service, and message fields. One option is to allocate and copy each field separately. Another is to replace delimiters in a writable input buffer with null terminators and store pointers to the resulting strings.

## Decision

The initial parser performs in-place parsing. It locates and validates the first three delimiters, temporarily terminates the severity field for classification, then replaces the delimiters with null terminators and stores pointers into the original input buffer.

## Consequences

### Benefits

- No per-field dynamic allocations.
- No field-by-field copying.
- Constant additional parser storage.
- Simple record representation using pointers into one buffer.

### Costs and constraints

- The input must be writable and null-terminated.
- The input buffer must outlive every record field that points into it.
- The parser modifies the input on success.
- Callers that need independent lifetime must own or copy the input buffer.
- Escaping delimiters in the first three fields is not supported by the initial format.

## Alternatives considered

1. **Allocate each field separately:** provides independent field ownership but increases allocations, cleanup paths, and fragmentation risk.
2. **Keep offsets into an immutable input buffer:** avoids mutation but requires accessor logic and length/offset bookkeeping.

## Revisit when

Revisit this decision if immutable input is required, parsing becomes a shared API for untrusted buffers with stronger preservation guarantees, or profiling demonstrates that the current representation is a bottleneck.
