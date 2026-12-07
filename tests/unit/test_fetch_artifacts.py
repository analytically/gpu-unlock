#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""The pinned NVIDIA input hashes: the fetcher must verify them, on download
and on a cache hit, and refuse anything that does not match."""
from __future__ import annotations

import hashlib
import importlib.util
import shutil
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("fetch_artifacts", ROOT / "firmware" / "fetch_artifacts.py")
fetch_artifacts = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fetch_artifacts)


class PinnedHashes(unittest.TestCase):
    def test_every_input_is_pinned(self) -> None:
        for entry in fetch_artifacts.INPUTS:
            with self.subTest(entry["filename"]):
                digest = entry.get("sha256", "")
                self.assertEqual(len(digest), 64, "sha256 must be pinned")
                int(digest, 16)

    def test_hashes_are_distinct(self) -> None:
        digests = [entry["sha256"] for entry in fetch_artifacts.INPUTS]
        self.assertEqual(len(set(digests)), len(digests))


class Verification(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.directory, ignore_errors=True)

    def write(self, name: str, payload: bytes) -> Path:
        path = self.directory / name
        path.write_bytes(payload)
        return path

    def test_accepts_the_matching_digest(self) -> None:
        path = self.write("ok.bin", b"nvidia firmware")
        fetch_artifacts.verify_sha256(path, hashlib.sha256(b"nvidia firmware").hexdigest())

    def test_rejects_a_mismatch(self) -> None:
        path = self.write("bad.bin", b"tampered")
        with self.assertRaises(ValueError):
            fetch_artifacts.verify_sha256(path, hashlib.sha256(b"original").hexdigest())

    def test_offline_cache_hit_is_verified(self) -> None:
        entry = {
            "filename": "cached.bin",
            "url": "https://example.invalid/cached.bin",
            "sha256": hashlib.sha256(b"cached bytes").hexdigest(),
        }
        self.write("cached.bin", b"cached bytes")
        self.assertEqual(fetch_artifacts.fetch(entry, self.directory, True),
                         self.directory / "cached.bin")

    def test_offline_cache_hit_with_wrong_bytes_fails(self) -> None:
        entry = {
            "filename": "cached.bin",
            "url": "https://example.invalid/cached.bin",
            "sha256": hashlib.sha256(b"expected").hexdigest(),
        }
        self.write("cached.bin", b"something else")
        with self.assertRaises(ValueError):
            fetch_artifacts.fetch(entry, self.directory, True)

    def test_offline_cache_miss_fails(self) -> None:
        entry = {
            "filename": "missing.bin",
            "url": "https://example.invalid/missing.bin",
            "sha256": hashlib.sha256(b"expected").hexdigest(),
        }
        with self.assertRaises(FileNotFoundError):
            fetch_artifacts.fetch(entry, self.directory, True)


if __name__ == "__main__":
    unittest.main()
