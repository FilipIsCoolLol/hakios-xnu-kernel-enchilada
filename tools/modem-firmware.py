#!/usr/bin/env python3
"""Check a Qualcomm MDT and its segments against this device's modem memory region.

This is an offline size/address check, not firmware authentication or a device probe.
"""

import argparse
import importlib.util
import json
from pathlib import Path
import struct


def nodes_of(dtb):
    parser = Path(__file__).with_name("soc-args.py")
    spec = importlib.util.spec_from_file_location("soc_args", parser)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.nodes_of(dtb.read_bytes())


def inspect(dtb, firmware_dir, node):
    nodes = nodes_of(dtb)
    props = nodes.get(node)
    if props is None or len(props.get("memory-region", b"")) != 4:
        raise ValueError(f"{node}: missing modem memory-region")
    phandle = int.from_bytes(props["memory-region"], "big")
    matches = [p for p in nodes.values() if any(
        len(p.get(key, b"")) == 4 and int.from_bytes(p[key], "big") == phandle
        for key in ("phandle", "linux,phandle"))]
    if len(matches) != 1 or len(matches[0].get("reg", b"")) != 16:
        raise ValueError(f"{node}: modem reserved-memory region is missing or ambiguous")
    base, size = struct.unpack(">QQ", matches[0]["reg"])
    if not size:
        raise ValueError("empty modem reserved-memory region")

    header = (firmware_dir / "modem.mdt").read_bytes()
    if len(header) < 52 or header[:6] != b"\x7fELF\x01\x01":
        raise ValueError("modem.mdt is not little-endian ELF32")
    program_offset = struct.unpack_from("<I", header, 28)[0]
    entry_size, count = struct.unpack_from("<HH", header, 42)
    if entry_size != 32 or not 1 <= count <= 128 or program_offset + count * entry_size > len(header):
        raise ValueError("invalid MDT program header table")
    segments = []
    for index in range(count):
        kind, _, _, address, file_size, memory_size, flags, _ = struct.unpack_from(
            "<8I", header, program_offset + index * entry_size)
        if kind != 1 or (flags >> 24) & 7 == 2 or not memory_size:
            continue
        if file_size > memory_size or address < base or address + memory_size > base + size:
            raise ValueError(f"segment {index} exceeds modem reserved memory")
        if file_size:
            name = f"modem.b{index:02d}"
            actual = (firmware_dir / name).stat().st_size
            if actual != file_size:
                raise ValueError(f"{name}: {actual} bytes, MDT expects {file_size}")
        segments.append((index, address, file_size, memory_size))
    if not segments or min(item[1] for item in segments) != base:
        raise ValueError("no loadable segment begins at the modem memory base")
    return {"device_tree": str(dtb), "modem_memory_base": hex(base),
            "modem_memory_size": hex(size), "loadable_segments": len(segments)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dtb", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--node", default="/soc/qcom,mss@4080000")
    args = parser.parse_args()
    try:
        print(json.dumps(inspect(args.dtb, args.firmware_dir, args.node)))
    except (OSError, ValueError, struct.error, IndexError) as error:
        parser.exit(1, f"modem-firmware: {error}\n")


if __name__ == "__main__":
    main()
