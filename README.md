# LogForge

High-Performance Multithreaded Log Processing and Analytics Engine.

## Overview

LogForge is a Linux-based application written in C11 that processes
large application log files and extracts useful analytical information.

The project explores efficient systems programming, concurrency,
parallel processing, memory management, and performance optimization.

## Objectives

- Develop an efficient log parser.
- Implement sequential and parallel processing modes.
- Build a reusable POSIX thread pool.
- Implement producer-consumer architecture.
- Explore mutexes and condition variables.
- Study atomic operations and synchronization.
- Analyze memory usage and CPU utilization.
- Benchmark sequential versus parallel execution.

## Technology Stack

- C11
- GCC
- POSIX Threads (pthreads)
- Linux system calls
- GNU Make
- GDB
- AddressSanitizer
- UndefinedBehaviorSanitizer
- ThreadSanitizer
- Linux perf

## Project Structure

```text
LogForge/
├── include/
├── src/
├── tests/
├── data/
├── benchmarks/
├── docs/
├── Makefile
├── README.md
└── .gitignore
