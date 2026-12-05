from __future__ import annotations

import hashlib
import tempfile
from pathlib import Path

import pyinframe


def main() -> None:
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        log = root / "app.log"
        log.write_text("started\nERROR 42\n", encoding="utf-8")

        log_dir = root
        expected_hash = hashlib.sha256(log.read_bytes()).hexdigest()

        report = pyinframe.run(
            Path(__file__).with_name("basic.xml"),
            locals(),
        )

        print(f"ok={report.ok}")
        for result in report.results:
            print(f"{result.id} [{result.type}] ok={result.ok}: {result.message}")


if __name__ == "__main__":
    main()
