import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    "collect_release_sources",
    Path(__file__).resolve().parents[1] / "tools" / "collect-release-sources.py",
)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class CollectReleaseSourcesTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.manifest = self.root / "manifest.json"
        self.out = self.root / "dist"
        self.data = b"reviewed test source"
        self.source = {
            "component": "test",
            "url": "https://repo.msys2.org/mingw/sources/mingw-w64-test-1.src.tar.zst",
            "sha256": hashlib.sha256(self.data).hexdigest(),
        }

    def write(self, sources):
        self.manifest.write_text(json.dumps({"sources": sources}))

    def test_verified_archive(self):
        self.write([self.source])
        with patch.object(module.urllib.request, "urlopen", return_value=io.BytesIO(self.data)):
            module.collect(self.manifest, self.out)
        files = list(self.out.iterdir())
        self.assertEqual(len(files), 1)
        self.assertEqual(files[0].read_bytes(), self.data)

    def test_mismatch_never_publishes(self):
        self.write([self.source])
        with patch.object(module.urllib.request, "urlopen", return_value=io.BytesIO(b"other")):
            with self.assertRaises(ValueError):
                module.collect(self.manifest, self.out)
        self.assertFalse(list(self.out.iterdir()))

    def test_external_url_rejected_before_fetch(self):
        self.write([dict(self.source, url="https://example.com/test.src.tar.zst")])
        with patch.object(module.urllib.request, "urlopen") as fetch:
            with self.assertRaises(ValueError):
                module.collect(self.manifest, self.out)
        fetch.assert_not_called()

    def test_empty_sources_rejected(self):
        self.write([])
        with self.assertRaises(ValueError):
            module.collect(self.manifest, self.out)


if __name__ == "__main__":
    unittest.main()
