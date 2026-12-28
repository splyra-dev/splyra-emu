#!/usr/bin/env python3
"""Package Splyra Emu as a deterministic Plugin Protocol v1 hybrid ZIP archive."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
import zipfile
from pathlib import Path
from typing import List, Optional

ROOT_DIR = Path(__file__).resolve().parent.parent
ELF_MAGIC = b"\x7fELF"
FIXED_ZIP_DATE = (2026, 1, 1, 0, 0, 0)


def fail(msg: str) -> None:
    print(f"ERROR: {msg}", file=sys.stderr)
    raise SystemExit(1)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Pack splyra-emu into a Protocol v1 ZIP.")
    parser.add_argument(
        "--so",
        type=Path,
        default=ROOT_DIR / "build" / "android-arm64" / "libsplyra_emu.so",
        help="Path to stripped libsplyra_emu.so",
    )
    parser.add_argument("--abi", default="arm64-v8a", help="Android ABI directory name")
    parser.add_argument("--version", default=None, help="Override plugin.json version string")
    parser.add_argument("--out-dir", type=Path, default=ROOT_DIR / "dist", help="Output directory")
    args = parser.parse_args(argv)

    so_path = args.so.resolve()
    if not so_path.is_file():
        fail(f"Native library not found: {so_path}")
    with so_path.open("rb") as f:
        if f.read(4) != ELF_MAGIC:
            fail(f"Native library is not a valid ELF file: {so_path}")

    manifest_path = ROOT_DIR / "plugin.json"
    if not manifest_path.is_file():
        fail(f"Missing {manifest_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    version = str(args.version or manifest["version"]).lstrip("v")
    manifest["version"] = version
    manifest["abis"] = [args.abi]

    required_files = [
        ("lua/init.lua", ROOT_DIR / "lua" / "init.lua"),
        ("stubs/Emu.lua", ROOT_DIR / "stubs" / "Emu.lua"),
        ("ui/page.lua", ROOT_DIR / "ui" / "page.lua"),
    ]
    for arc, src in required_files:
        if not src.is_file():
            fail(f"Missing required plugin file: {arc}")

    optional_files = [
        ("LICENSE", ROOT_DIR / "LICENSE"),
        ("NOTICE", ROOT_DIR / "NOTICE"),
        ("README.md", ROOT_DIR / "README.md"),
    ]

    entries = list(required_files) + [(arc, src) for arc, src in optional_files if src.is_file()]
    entries.append((f"libs/{args.abi}/libsplyra_emu.so", so_path))
    entries.sort(key=lambda kv: kv[0])

    out_dir = args.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    zip_name = f"splyra-emu-{version}-{args.abi}.zip"
    zip_path = out_dir / zip_name
    out_so = out_dir / "libsplyra_emu.so"
    if out_so.resolve() != so_path:
        shutil.copy2(so_path, out_so)

    manifest_bytes = (json.dumps(manifest, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        info = zipfile.ZipInfo("plugin.json", date_time=FIXED_ZIP_DATE)
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16
        zf.writestr(info, manifest_bytes)
        for arc, src in entries:
            info = zipfile.ZipInfo(arc, date_time=FIXED_ZIP_DATE)
            info.compress_type = zipfile.ZIP_DEFLATED
            mode = 0o755 if arc.startswith(("libs/", "bin/")) else 0o644
            info.external_attr = mode << 16
            zf.writestr(info, src.read_bytes())

    sums = [
        f"{sha256_file(out_so)}  {out_so.name}",
        f"{sha256_file(zip_path)}  {zip_path.name}",
    ]
    (out_dir / "SHA256SUMS.txt").write_text("\n".join(sums) + "\n", encoding="utf-8")
    print(f"PACKED: {zip_path} ({zip_path.stat().st_size} bytes)")
    print(f"COPY:   {out_so} ({out_so.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
