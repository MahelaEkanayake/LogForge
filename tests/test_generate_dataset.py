import sys
import tempfile
import unittest

from collections import Counter
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from benchmarks.generate_dataset import generate_dataset


class DatasetGeneratorTests(unittest.TestCase):

    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        self.output_dir = Path(self.temp_dir.name)

    def tearDown(self):
        self.temp_dir.cleanup()

    def generate(self, filename, **kwargs):
        output_path = self.output_dir / filename

        generate_dataset(
            record_count=kwargs.get("records", 1000),
            service_count=kwargs.get("services", 16),
            seed=kwargs.get("seed", 20261221),
            output_path=output_path,
            overwrite=kwargs.get("overwrite", False),
        )

        return output_path

    def test_generates_valid_dataset(self):
        path = self.generate("valid.log")

        lines = path.read_text(encoding="ascii").splitlines()

        self.assertEqual(len(lines), 1000)

        severities = Counter()
        services = set()
        timestamps = []

        for line in lines:
            fields = line.split("|")

            self.assertEqual(len(fields), 4)

            timestamp, severity, service, message = fields

            parsed_timestamp = datetime.strptime(
                timestamp, "%Y-%m-%dT%H:%M:%SZ"
            )

            self.assertIn(
                severity,
                {"DEBUG", "INFO", "WARNING", "ERROR"},
            )

            self.assertRegex(service, r"^service-\d{6}$")
            self.assertEqual(message, "Synthetic benchmark event")

            timestamps.append(parsed_timestamp)
            severities[severity] += 1
            services.add(service)

        self.assertEqual(len(services), 16)

        self.assertEqual(
            severities,
            Counter({
                "DEBUG": 50,
                "INFO": 700,
                "WARNING": 200,
                "ERROR": 50,
            }),
        )

        for previous, current in zip(timestamps, timestamps[1:]):
            self.assertEqual(
                (current - previous).total_seconds(),
                1,
            )

    def test_same_seed_produces_identical_files(self):
        first = self.generate("first.log", seed=12345)
        second = self.generate("second.log", seed=12345)

        self.assertEqual(first.read_bytes(), second.read_bytes())

    def test_existing_file_is_not_overwritten_by_default(self):
        path = self.output_dir / "existing.log"
        original_content = "keep this content\n"
        path.write_text(original_content)

        with self.assertRaises(FileExistsError):
            generate_dataset(
                record_count=100,
                service_count=4,
                seed=123,
                output_path=path,
            )

        self.assertEqual(path.read_text(), original_content)

    def test_overwrite_replaces_existing_file(self):
        path = self.output_dir / "overwrite.log"
        path.write_text("old content\n")

        generate_dataset(
            record_count=100,
            service_count=4,
            seed=123,
            output_path=path,
            overwrite=True,
        )

        lines = path.read_text(encoding="ascii").splitlines()

        self.assertEqual(len(lines), 100)
        self.assertNotIn("old content", lines)

    def test_rejects_invalid_configuration(self):
        invalid_cases = [
            (0, 1, 123),
            (100, 0, 123),
            (10, 11, 123),
            (100, 10, -1),
        ]

        for index, (records, services, seed) in enumerate(invalid_cases):
            with self.subTest(
                records=records,
                services=services,
                seed=seed,
            ):
                path = self.output_dir / f"invalid_{index}.log"

                with self.assertRaises(ValueError):
                    generate_dataset(
                        record_count=records,
                        service_count=services,
                        seed=seed,
                        output_path=path,
                    )

                self.assertFalse(path.exists())


if __name__ == "__main__":
    unittest.main()
