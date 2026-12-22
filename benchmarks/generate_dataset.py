#!/usr/bin/env python3

"""
LogForge Synthetic Log Dataset Generator

Generates deterministic, valid pipe-delimited log records for
LogForge performance benchmarking.

Format:
    timestamp|severity|service|message

Example:
    2026-01-01T00:00:00Z|INFO|service-000001|Synthetic benchmark event

Only Python standard-library modules are required.
"""

from __future__ import annotations

import argparse
import os
import random
import tempfile

from collections import Counter
from datetime import datetime, timedelta, timezone
from pathlib import Path


# ============================================================
# CONFIGURATION
# ============================================================

DEFAULT_SEED = 20261221

BASE_TIMESTAMP = datetime(
    2026,
    1,
    1,
    0,
    0,
    0,
    tzinfo=timezone.utc,
)

MESSAGE = "Synthetic benchmark event"

# Exact severity distribution per 100 records.
SEVERITY_TEMPLATE = (
    ["DEBUG"] * 5
    + ["INFO"] * 70
    + ["WARNING"] * 20
    + ["ERROR"] * 5
)

SEVERITY_SEED_OFFSET = 0x5EED5EED


# ============================================================
# ARGUMENT VALIDATION
# ============================================================

def positive_integer(value: str) -> int:
    """Parse an integer that must be greater than zero."""

    try:
        result = int(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError(
            "must be an integer"
        ) from exc

    if result <= 0:
        raise argparse.ArgumentTypeError(
            "must be greater than zero"
        )

    return result


def non_negative_integer(value: str) -> int:
    """Parse an integer that must be zero or greater."""

    try:
        result = int(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError(
            "must be an integer"
        ) from exc

    if result < 0:
        raise argparse.ArgumentTypeError(
            "must not be negative"
        )

    return result


# ============================================================
# DATASET GENERATION
# ============================================================

def generate_dataset(
    record_count: int,
    service_count: int,
    seed: int,
    output_path: Path,
    overwrite: bool = False,
) -> dict[str, int]:
    """
    Generate a deterministic synthetic LogForge dataset.

    The first service_count records contain a shuffled permutation
    of all service identifiers. This guarantees that every requested
    service appears at least once.

    Remaining service identifiers are selected uniformly at random.

    Severity records are generated in independently shuffled
    blocks of 100, preserving the configured severity distribution.

    Output is first written to a temporary file in the destination
    directory and then moved into place after successful generation.
    """

    if record_count <= 0:
        raise ValueError("record_count must be positive")

    if service_count <= 0:
        raise ValueError("service_count must be positive")

    if service_count > record_count:
        raise ValueError(
            "service_count cannot exceed record_count"
        )

    if seed < 0:
        raise ValueError("seed must not be negative")

    output_path = output_path.expanduser()

    output_directory = output_path.parent

    output_directory.mkdir(
        parents=True,
        exist_ok=True,
    )

    if output_path.exists() and not overwrite:
        raise FileExistsError(
            f"output file already exists: {output_path}"
        )

    # Independent random generators prevent changes to one
    # distribution from affecting the other.
    service_rng = random.Random(seed)

    severity_rng = random.Random(
        seed ^ SEVERITY_SEED_OFFSET
    )

    # Guarantee that every requested service appears.
    service_order = list(range(service_count))

    service_rng.shuffle(service_order)

    severity_counts = Counter()

    current_timestamp = BASE_TIMESTAMP

    temporary_path = None

    try:

        # Create the temporary file in the destination directory.
        with tempfile.NamedTemporaryFile(
            mode="w",
            encoding="ascii",
            newline="\n",
            dir=output_directory,
            prefix=f".{output_path.name}.",
            suffix=".tmp",
            delete=False,
        ) as output:

            temporary_path = Path(output.name)

            generated_records = 0

            while generated_records < record_count:

                # Create a new severity block.
                severity_block = SEVERITY_TEMPLATE.copy()

                severity_rng.shuffle(severity_block)

                block_size = min(
                    100,
                    record_count - generated_records,
                )

                for offset in range(block_size):

                    record_index = generated_records + offset

                    severity = severity_block[offset]

                    # Ensure all requested services appear.
                    if record_index < service_count:

                        service_id = service_order[record_index]

                    else:

                        service_id = service_rng.randrange(
                            service_count
                        )

                    service_name = f"service-{service_id:06d}"

                    timestamp = current_timestamp.strftime(
                        "%Y-%m-%dT%H:%M:%SZ"
                    )

                    line = (
                        f"{timestamp}|"
                        f"{severity}|"
                        f"{service_name}|"
                        f"{MESSAGE}\n"
                    )

                    output.write(line)

                    severity_counts[severity] += 1

                    current_timestamp += timedelta(seconds=1)

                generated_records += block_size

        # Make generated data readable by other local users.
        os.chmod(temporary_path, 0o644)

        if overwrite:

            os.replace(
                temporary_path,
                output_path,
            )

            temporary_path = None

        else:

            # Hard-link creation fails atomically if the destination
            # already exists, preventing accidental replacement.
            os.link(
                temporary_path,
                output_path,
            )

            temporary_path.unlink()
            temporary_path = None

    finally:

        # Remove temporary output after any failure.
        if temporary_path is not None:

            try:
                temporary_path.unlink(missing_ok=True)
            except OSError:
                pass

    file_size = output_path.stat().st_size

    return {
        "records": record_count,
        "services": service_count,
        "bytes": file_size,
        "debug": severity_counts["DEBUG"],
        "info": severity_counts["INFO"],
        "warning": severity_counts["WARNING"],
        "error": severity_counts["ERROR"],
    }


# ============================================================
# COMMAND-LINE INTERFACE
# ============================================================

def parse_arguments() -> argparse.Namespace:

    parser = argparse.ArgumentParser(
        description=(
            "Generate deterministic synthetic LogForge log datasets."
        )
    )

    parser.add_argument(
        "--records",
        type=positive_integer,
        required=True,
        help="Number of records to generate.",
    )

    parser.add_argument(
        "--services",
        type=positive_integer,
        required=True,
        help="Number of distinct services.",
    )

    parser.add_argument(
        "--seed",
        type=non_negative_integer,
        default=DEFAULT_SEED,
        help=f"Random seed (default: {DEFAULT_SEED}).",
    )

    parser.add_argument(
        "--output",
        type=Path,
        required=True,
        help="Output log file.",
    )

    parser.add_argument(
        "--overwrite",
        action="store_true",
        help="Allow replacing an existing output file.",
    )

    return parser.parse_args()


# ============================================================
# MAIN
# ============================================================

def main() -> int:

    args = parse_arguments()

    try:

        summary = generate_dataset(
            record_count=args.records,
            service_count=args.services,
            seed=args.seed,
            output_path=args.output,
            overwrite=args.overwrite,
        )

    except (OSError, ValueError) as exc:

        print(
            f"Dataset generation failed: {exc}",
            file=__import__("sys").stderr,
        )

        return 1

    print("\nLogForge Synthetic Dataset Generated")
    print("----------------------------------------")

    print(f"Output:           {args.output}")
    print(f"Records:          {summary['records']:,}")
    print(f"Distinct services:{summary['services']:>8,}")
    print(f"Random seed:      {args.seed}")
    print(f"File size:        {summary['bytes']:,} bytes")

    print("\nSeverity Distribution")
    print("----------------------------------------")

    print(f"DEBUG:   {summary['debug']:>12,}")
    print(f"INFO:    {summary['info']:>12,}")
    print(f"WARNING: {summary['warning']:>12,}")
    print(f"ERROR:   {summary['error']:>12,}")

    print("\nDataset generation completed successfully.")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())