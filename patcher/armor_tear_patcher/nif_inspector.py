"""Pure-Python SSE/AE .nif binary header inspector.

Reads the Gamebryo/NetImmerse header (20.2.0.7, user_version=12, user_version2=100)
to extract block type tables without requiring external native libraries.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class NifInspection:
    path: str
    is_valid_nif: bool = False
    is_sse: bool = False
    version_hex: str = ""
    user_version: int = 0
    user_version2: int = 0
    num_blocks: int = 0
    block_types: list[str] = field(default_factory=list)
    has_tri_shape: bool = False
    has_lighting_shader: bool = False
    has_alpha_property: bool = False
    has_skin_instance: bool = False
    error: str = ""

    @property
    def needs_alpha_patch(self) -> bool:
        return self.is_sse and self.has_tri_shape and self.has_lighting_shader and not self.has_alpha_property


def _read_sized_string(data: bytes, offset: int) -> tuple[str, int]:
    if offset + 4 > len(data):
        raise ValueError("Unexpected EOF reading string length")
    (length,) = struct.unpack_from("<I", data, offset)
    offset += 4
    if length > 65536 or offset + length > len(data):
        raise ValueError(f"Invalid string length {length} at offset {offset - 4}")
    raw = data[offset : offset + length]
    return raw.decode("utf-8", errors="replace"), offset + length


def _read_short_string(data: bytes, offset: int) -> tuple[str, int]:
    if offset + 1 > len(data):
        raise ValueError("Unexpected EOF reading short string length")
    length = data[offset]
    offset += 1
    if offset + length > len(data):
        raise ValueError(f"Invalid short string length {length}")
    raw = data[offset : offset + length].rstrip(b"\x00")
    return raw.decode("utf-8", errors="replace"), offset + length


def inspect_nif(path: Path) -> NifInspection:
    """Inspect a Skyrim .nif file header and return its block-type summary."""
    result = NifInspection(path=str(path))
    try:
        # Header metadata for SSE NIFs is typically well within the first 64 KB.
        with path.open("rb") as f:
            data = f.read(131072)
    except OSError as exc:
        result.error = str(exc)
        return result

    nl = data.find(b"\n")
    if nl == -1 or nl > 128:
        result.error = "Missing NIF header line"
        return result

    header_str = data[:nl].decode("ascii", errors="replace")
    if "Gamebryo File Format" not in header_str and "NetImmerse File Format" not in header_str:
        result.error = f"Not a NIF file: {header_str[:40]}"
        return result

    result.is_valid_nif = True
    offset = nl + 1

    try:
        if offset + 14 > len(data):
            raise ValueError("Truncated NIF header")
        version, endian, user_version, num_blocks = struct.unpack_from("<IBII", data, offset)
        offset += 13
        result.version_hex = f"0x{version:08X}"
        result.user_version = user_version
        result.num_blocks = num_blocks

        if endian != 1:
            result.error = "Big-endian NIF not supported"
            return result

        # Skyrim LE/SE/AE (version 20.2.0.7, user_version >= 11) has user_version2 + 3 export strings
        if version == 0x14020007 and user_version >= 11:
            (user_version2,) = struct.unpack_from("<I", data, offset)
            offset += 4
            result.user_version2 = user_version2
            result.is_sse = (user_version == 12 and user_version2 == 100)
            # Export Info: author, process_script, export_script (3 short strings)
            for _ in range(3):
                _, offset = _read_short_string(data, offset)

        if offset + 2 > len(data):
            raise ValueError("Truncated block type count")
        (num_block_types,) = struct.unpack_from("<H", data, offset)
        offset += 2

        block_types: list[str] = []
        for _ in range(num_block_types):
            btype, offset = _read_sized_string(data, offset)
            block_types.append(btype)

        result.block_types = block_types
        bset = set(block_types)
        result.has_tri_shape = bool(bset & {"BSTriShape", "BSDynamicTriShape", "NiTriShape"})
        result.has_lighting_shader = "BSLightingShaderProperty" in bset
        result.has_alpha_property = "NiAlphaProperty" in bset
        result.has_skin_instance = bool(bset & {"BSDismemberSkinInstance", "NiSkinInstance"})
    except (ValueError, struct.error) as exc:
        result.error = str(exc)

    return result
