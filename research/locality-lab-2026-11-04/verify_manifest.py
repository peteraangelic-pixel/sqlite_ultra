"""Create or verify the byte-exact publication manifest (standard library)."""
import argparse
import hashlib
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    manifest = root / "MANIFEST.json"
    files = sorted(p for p in root.rglob("*") if p.is_file()
                   and p != manifest and "__pycache__" not in p.parts)
    entries = [{"path": p.relative_to(root).as_posix(), "bytes": p.stat().st_size,
                "sha256": hashlib.sha256(p.read_bytes()).hexdigest()} for p in files]
    if args.write:
        if manifest.exists():
            raise SystemExit("Refusing to overwrite the frozen manifest")
        manifest.write_text(json.dumps({"date": "2026-11-04", "files": entries},
                                       indent=2) + "\n", encoding="utf-8")
    expected = json.loads(manifest.read_text(encoding="utf-8"))["files"]
    if entries != expected:
        raise SystemExit("Manifest mismatch: missing, extra or modified payload")
    print(f"Verified {len(entries)} files, {sum(e['bytes'] for e in entries)} bytes")


if __name__ == "__main__":
    main()
