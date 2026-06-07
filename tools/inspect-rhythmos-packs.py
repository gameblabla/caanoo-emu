#!/usr/bin/env python3
"""Inspect/extract Rhythmos Play Caanoo resource packs.

These files are named .zip by the game but are custom flat packs, not ZIP files.
"""
from __future__ import annotations
import argparse
import struct
from pathlib import Path


def clean_name(raw: bytes) -> str:
    return raw.split(b"\0", 1)[0].decode("utf-8", "replace")


def safe_out(root: Path, name: str) -> Path:
    name = name.replace("\\", "/").lstrip("/")
    parts = [p for p in name.split("/") if p not in ("", ".", "..")]
    return root.joinpath(*parts)


def list_texture(game_dir: Path, extract: Path | None) -> None:
    idx = (game_dir / "textureindex.zip").read_bytes()
    pix = game_dir / "pixels.zip"
    rec_size = 276
    if len(idx) % rec_size:
        raise SystemExit(f"textureindex.zip size {len(idx)} is not divisible by {rec_size}")
    pixels = pix.read_bytes() if extract else b""
    print(f"texture records: {len(idx)//rec_size}")
    for i in range(len(idx)//rec_size):
        rec = idx[i*rec_size:(i+1)*rec_size]
        ident, width, height, offset, size = struct.unpack_from("<IHHII", rec, 0)
        name = clean_name(rec[16:272])
        group = struct.unpack_from("<I", rec, 272)[0]
        print(f"{i:03d} id={ident} {width}x{height} off={offset} size={size} group={group} {name}")
        if extract:
            # Dump raw RGB565 payload; conversion to PNG is intentionally left to external tooling.
            out = safe_out(extract / "textures-rgb565", name + ".rgb565")
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(pixels[offset:offset+size])


def list_sound(game_dir: Path, extract: Path | None) -> None:
    idx = (game_dir / "soundindex.zip").read_bytes()
    wavs = game_dir / "waves.zip"
    rec_size = 264
    if len(idx) % rec_size:
        raise SystemExit(f"soundindex.zip size {len(idx)} is not divisible by {rec_size}")
    payload = wavs.read_bytes() if extract else b""
    print(f"sound records: {len(idx)//rec_size}")
    for i in range(len(idx)//rec_size):
        rec = idx[i*rec_size:(i+1)*rec_size]
        offset, size = struct.unpack_from("<II", rec, 0)
        name = clean_name(rec[8:264])
        print(f"{i:03d} off={offset} size={size} {name}")
        if extract:
            out = safe_out(extract / "sounds", name)
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(payload[offset:offset+size])


def list_song_package(index_path: Path, extract: Path | None) -> None:
    idx = index_path.read_bytes()
    count = struct.unpack_from("<I", idx, 0)[0]
    rec_size = 268
    table_end = 4 + count * rec_size
    if table_end > len(idx):
        raise SystemExit(f"{index_path}: impossible table end {table_end} > file size {len(idx)}")
    bin_path = index_path.with_suffix(".bin")
    bin_data = bin_path.read_bytes() if extract and bin_path.exists() else b""
    print(f"{index_path}: {count} records")
    for i in range(count):
        off = 4 + i * rec_size
        name = clean_name(idx[off:off+256])
        payload_off, size, external = struct.unpack_from("<III", idx, off+256)
        location = bin_path.name if external else index_path.name
        print(f"{i:03d} {location} off={payload_off} size={size} {name}")
        if extract:
            src = bin_data if external else idx
            out = safe_out(extract / index_path.stem, name)
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(src[payload_off:payload_off+size])


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("game_dir", type=Path, help="Rhythmos Play game directory")
    ap.add_argument("--extract", type=Path, help="optional output directory")
    ap.add_argument("--song", type=str, help="inspect one package/<song>/<song>.index")
    args = ap.parse_args()
    if args.extract:
        args.extract.mkdir(parents=True, exist_ok=True)
    if args.song:
        list_song_package(args.game_dir / "package" / args.song / f"{args.song}.index", args.extract)
    else:
        list_texture(args.game_dir, args.extract)
        list_sound(args.game_dir, args.extract)
        for idx in sorted((args.game_dir / "package").glob("*/*.index")):
            list_song_package(idx, args.extract)


if __name__ == "__main__":
    main()
