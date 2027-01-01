#!/usr/bin/env python3
"""
Compile HLSL shaders in ImguiMapEditor/shaders/src/ via SDL_shadercross into
SPIR-V (.spv), DXIL (.dxil), and Metal (.msl), and auto-generate
ImguiMapEditor/Rendering/Resources/ShaderMetadata.h from JSON reflection.

Usage:
  python tools/compile_shaders.py [--shadercross PATH]
  python tools/compile_shaders.py --check [--shadercross PATH]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHADER_SRC_DIR = ROOT / "ImguiMapEditor" / "shaders" / "src"
SHADER_OUT_DIR = ROOT / "ImguiMapEditor" / "shaders" / "compiled"
MANIFEST_PATH = SHADER_OUT_DIR / "manifest.json"
METADATA_PATH = ROOT / "ImguiMapEditor" / "Rendering" / "Resources" / "ShaderMetadata.h"

# Ordered list matching MapEditor::Rendering::ShaderId
SHADER_PROGRAMS: list[tuple[str, str]] = [
    ("color_overlay", "ColorOverlay"),
    ("light_overlay", "LightOverlay"),
    ("minimap", "Minimap"),
    ("silhouette_overlay", "SilhouetteOverlay"),
    ("sprite_batch", "SpriteBatch"),
    ("tile_batch", "TileBatch"),
    ("floor_fade", "FloorFade"),
    ("tile_mask_overlay", "TileMaskOverlay"),
]

# Ordered list matching MapEditor::Rendering::ComputeShaderId
COMPUTE_SHADERS: list[tuple[str, str]] = [
    ("tile_patch", "TilePatch"),
]

TARGETS: list[tuple[str, str, str]] = [
    ("SPIRV", "spv", "spv"),
    ("DXIL", "dxil", "dxil"),
    ("MSL", "msl", "msl"),
]

CBUFFER_RE = re.compile(
    r"\bcbuffer\s+[A-Za-z_][A-Za-z0-9_]*\s*:\s*register\s*\(\s*b\d+\s*,\s*space\d+\s*\)\s*\{([^}]*)\}\s*;",
    re.DOTALL,
)
COMMENT_RE = re.compile(r"//[^\n]*|/\*[\s\S]*?\*/")
FIELD_RE = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s+([A-Za-z_][A-Za-z0-9_]*)(?:\s*\[\s*(\d+)\s*\])?\s*;\s*$")

HLSL_TYPE_SIZES: dict[str, int] = {
    "float": 4,
    "int": 4,
    "uint": 4,
    "bool": 4,
    "float2": 8,
    "int2": 8,
    "uint2": 8,
    "float3": 12,
    "int3": 12,
    "uint3": 12,
    "float4": 16,
    "int4": 16,
    "uint4": 16,
    "float4x4": 64,
}


@dataclass
class StageReflection:
    name: str
    stage: str
    num_samplers: int
    num_storage_textures: int
    num_storage_buffers: int
    num_uniform_buffers: int
    ubo_size_bytes: int
    entry_point: str
    msl_entry_point: str


@dataclass
class ComputeReflection:
    name: str
    num_samplers: int
    num_readonly_storage_textures: int
    num_readonly_storage_buffers: int
    num_readwrite_storage_textures: int
    num_readwrite_storage_buffers: int
    num_uniform_buffers: int
    threadcount_x: int
    threadcount_y: int
    threadcount_z: int
    ubo_size_bytes: int
    entry_point: str
    msl_entry_point: str


def find_shadercross(explicit_path: str | None) -> Path | None:
    if explicit_path:
        p = Path(explicit_path)
        if p.is_file():
            return p
        raise FileNotFoundError(f"Explicit --shadercross path not found: {p}")

    for env_var in ("SHADERCROSS", "SHADERCROSS_PATH"):
        val = os.environ.get(env_var)
        if val:
            p = Path(val)
            if p.is_file():
                return p

    exe_names = ("shadercross.exe", "shadercross") if os.name == "nt" else ("shadercross", "shadercross.exe")
    search_roots: list[Path] = []
    for build_dir in sorted(ROOT.glob("build*")):
        if build_dir.is_dir():
            search_roots.append(build_dir / "vcpkg_installed")
    search_roots.append(ROOT / "vcpkg_installed")

    for vcpkg_dir in search_roots:
        if not vcpkg_dir.is_dir():
            continue
        for triplet_dir in sorted(vcpkg_dir.iterdir()):
            for exe_name in exe_names:
                candidate = triplet_dir / "tools" / "sdl3-shadercross" / exe_name
                if candidate.is_file():
                    return candidate

    for exe_name in exe_names:
        found = shutil.which(exe_name)
        if found:
            return Path(found)

    return None


def compute_cbuffer_size(hlsl_text: str) -> int:
    clean = COMMENT_RE.sub("", hlsl_text)
    total_size = 0
    for match in CBUFFER_RE.finditer(clean):
        body = match.group(1)
        offset = 0
        for raw_stmt in body.split(";"):
            stmt = raw_stmt.strip()
            if not stmt:
                continue
            m = FIELD_RE.match(stmt + ";")
            if not m:
                raise ValueError(f"Unsupported cbuffer field declaration: {stmt}")
            type_name = m.group(1)
            array_len = int(m.group(3)) if m.group(3) else 1
            if type_name not in HLSL_TYPE_SIZES:
                raise ValueError(f"Unknown HLSL cbuffer type: {type_name}")
            elem_size = HLSL_TYPE_SIZES[type_name]
            for _ in range(array_len):
                if elem_size >= 16:
                    offset = ((offset + 15) // 16) * 16
                    offset += elem_size
                else:
                    if (offset % 16) + elem_size > 16:
                        offset = ((offset + 15) // 16) * 16
                    offset += elem_size
        aligned = ((offset + 15) // 16) * 16
        total_size += aligned
    return total_size


def compute_source_hashes() -> dict[str, str]:
    hashes: dict[str, str] = {}
    for path in sorted(SHADER_SRC_DIR.iterdir()):
        if path.is_file() and path.suffix in {".hlsl", ".hlsli"}:
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            hashes[path.name] = digest
    return hashes


def iter_expected_artifact_rels() -> list[Path]:
    rels: list[Path] = []
    for shader_name, _ in SHADER_PROGRAMS:
        for ext_stage in ("vert", "frag"):
            for _fmt, subdir, out_ext in TARGETS:
                rels.append(Path(subdir) / f"{shader_name}.{ext_stage}.{out_ext}")
    for shader_name, _ in COMPUTE_SHADERS:
        for _fmt, subdir, out_ext in TARGETS:
            rels.append(Path(subdir) / f"{shader_name}.comp.{out_ext}")
    return sorted(rels, key=lambda p: p.as_posix())


def compute_artifact_hashes(out_root: Path) -> dict[str, str]:
    hashes: dict[str, str] = {}
    for rel in iter_expected_artifact_rels():
        artifact = out_root / rel
        hashes[rel.as_posix()] = hashlib.sha256(artifact.read_bytes()).hexdigest()
    return hashes


def build_manifest(out_root: Path, metadata_bytes: bytes) -> dict[str, object]:
    return {
        "version": 1,
        "sourceHashes": compute_source_hashes(),
        "metadataSha256": hashlib.sha256(metadata_bytes).hexdigest(),
        "artifacts": compute_artifact_hashes(out_root),
    }


def render_manifest_json(out_root: Path, metadata_bytes: bytes) -> str:
    return json.dumps(build_manifest(out_root, metadata_bytes), indent=2, sort_keys=True) + "\n"


def run_shadercross(
    shadercross: Path,
    src_path: Path,
    dest_format: str,
    stage: str,
    out_path: Path,
) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        str(shadercross),
        str(src_path),
        "-s",
        "HLSL",
        "-d",
        dest_format,
        "-t",
        stage,
        "-e",
        "main",
        "-I",
        str(SHADER_SRC_DIR),
        "-o",
        str(out_path),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip()
        raise RuntimeError(
            f"shadercross failed ({dest_format} {stage}) for {src_path.name}: {detail}"
        )


def compile_stage(
    shadercross: Path,
    shader_name: str,
    stage: str,
    out_root: Path,
    json_tmp_dir: Path,
) -> StageReflection:
    ext_stage = "vert" if stage == "vertex" else "frag"
    src_path = SHADER_SRC_DIR / f"{shader_name}.{ext_stage}.hlsl"
    if not src_path.is_file():
        raise FileNotFoundError(f"Missing HLSL source: {src_path}")

    hlsl_text = src_path.read_text(encoding="utf-8")
    ubo_size = compute_cbuffer_size(hlsl_text)
    if ubo_size % 16 != 0:
        raise ValueError(f"{src_path.name}: cbuffer size {ubo_size} is not 16-byte aligned")

    for dest_fmt, subdir, out_ext in TARGETS:
        out_path = out_root / subdir / f"{shader_name}.{ext_stage}.{out_ext}"
        run_shadercross(shadercross, src_path, dest_fmt, stage, out_path)
        if not out_path.is_file() or out_path.stat().st_size == 0:
            raise RuntimeError(f"Empty compiled output: {out_path}")
        if dest_fmt == "MSL":
            msl_text = out_path.read_text(encoding="utf-8", errors="replace")
            if "main0(" not in msl_text:
                raise RuntimeError(
                    f"MSL output for {src_path.name} does not contain expected entrypoint 'main0('"
                )

    json_path = json_tmp_dir / f"{shader_name}.{ext_stage}.json"
    run_shadercross(shadercross, src_path, "JSON", stage, json_path)
    meta = json.loads(json_path.read_text(encoding="utf-8"))

    num_samplers = int(meta.get("samplers", 0))
    num_storage_textures = int(meta.get("storage_textures", 0))
    num_storage_buffers = int(meta.get("storage_buffers", 0))
    num_uniform_buffers = int(meta.get("uniform_buffers", 0))

    if num_storage_textures != 0:
        raise RuntimeError(
            f"{src_path.name}: num_storage_textures must be 0, got {num_storage_textures}"
        )
    if (num_uniform_buffers > 0) and (ubo_size == 0):
        raise RuntimeError(
            f"{src_path.name}: reflection reports {num_uniform_buffers} UBO(s) but parsed ubo_size_bytes == 0"
        )

    return StageReflection(
        name=f"{shader_name}.{ext_stage}",
        stage=stage,
        num_samplers=num_samplers,
        num_storage_textures=num_storage_textures,
        num_storage_buffers=num_storage_buffers,
        num_uniform_buffers=num_uniform_buffers,
        ubo_size_bytes=ubo_size,
        entry_point="main",
        msl_entry_point="main0",
    )


def compile_compute_stage(
    shadercross: Path,
    shader_name: str,
    out_root: Path,
    json_tmp_dir: Path,
) -> ComputeReflection:
    src_path = SHADER_SRC_DIR / f"{shader_name}.comp.hlsl"
    if not src_path.is_file():
        raise FileNotFoundError(f"Missing HLSL compute source: {src_path}")

    hlsl_text = src_path.read_text(encoding="utf-8")
    ubo_size = compute_cbuffer_size(hlsl_text)
    if ubo_size % 16 != 0:
        raise ValueError(f"{src_path.name}: cbuffer size {ubo_size} is not 16-byte aligned")

    for dest_fmt, subdir, out_ext in TARGETS:
        out_path = out_root / subdir / f"{shader_name}.comp.{out_ext}"
        run_shadercross(shadercross, src_path, dest_fmt, "compute", out_path)
        if not out_path.is_file() or out_path.stat().st_size == 0:
            raise RuntimeError(f"Empty compiled compute output: {out_path}")
        if dest_fmt == "MSL":
            msl_text = out_path.read_text(encoding="utf-8", errors="replace")
            if "main0(" not in msl_text:
                raise RuntimeError(
                    f"MSL output for {src_path.name} does not contain expected entrypoint 'main0('"
                )

    json_path = json_tmp_dir / f"{shader_name}.comp.json"
    run_shadercross(shadercross, src_path, "JSON", "compute", json_path)
    meta = json.loads(json_path.read_text(encoding="utf-8"))

    num_samplers = int(meta.get("samplers", 0))
    ro_tex = int(meta.get("readonly_storage_textures", 0))
    ro_buf = int(meta.get("readonly_storage_buffers", 0))
    rw_tex = int(meta.get("readwrite_storage_textures", 0))
    rw_buf = int(meta.get("readwrite_storage_buffers", 0))
    num_ubo = int(meta.get("uniform_buffers", 0))
    tx = int(meta.get("threadcount_x", 1))
    ty = int(meta.get("threadcount_y", 1))
    tz = int(meta.get("threadcount_z", 1))

    if ro_tex != 0 or rw_tex != 0:
        raise RuntimeError(
            f"{src_path.name}: storage textures must be 0, got ro={ro_tex}, rw={rw_tex}"
        )
    if num_ubo > 0 and ubo_size == 0:
        raise RuntimeError(
            f"{src_path.name}: reflection reports {num_ubo} UBO(s) but parsed ubo_size_bytes == 0"
        )

    return ComputeReflection(
        name=f"{shader_name}.comp",
        num_samplers=num_samplers,
        num_readonly_storage_textures=ro_tex,
        num_readonly_storage_buffers=ro_buf,
        num_readwrite_storage_textures=rw_tex,
        num_readwrite_storage_buffers=rw_buf,
        num_uniform_buffers=num_ubo,
        threadcount_x=tx,
        threadcount_y=ty,
        threadcount_z=tz,
        ubo_size_bytes=ubo_size,
        entry_point="main",
        msl_entry_point="main0",
    )


def render_metadata_header(
    programs: list[tuple[str, str, StageReflection, StageReflection]],
    computes: list[tuple[str, str, ComputeReflection]],
    source_hashes: dict[str, str],
) -> str:
    lines: list[str] = [
        "#pragma once",
        "",
        "// Auto-generated by tools/compile_shaders.py. Do not hand-edit.",
        "// Source hashes:",
    ]
    for fname, digest in sorted(source_hashes.items()):
        lines.append(f"//   sha256:{fname}={digest}")
    lines.extend([
        "",
        "#include <array>",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <string_view>",
        "",
        "namespace MapEditor::Rendering {",
        "",
        "enum class ShaderId : uint8_t {",
    ])
    for idx, (_name, enum_name, _vs, _fs) in enumerate(programs):
        lines.append(f"  {enum_name} = {idx},")
    lines.extend([
        "  Count",
        "};",
        "",
        "struct ShaderStageMeta {",
        "  std::string_view name;",
        "  uint32_t num_samplers = 0;",
        "  uint32_t num_storage_textures = 0;",
        "  uint32_t num_storage_buffers = 0;",
        "  uint32_t num_uniform_buffers = 0;",
        "  uint32_t ubo_size_bytes = 0;",
        '  std::string_view entry_point = "main";',
        '  std::string_view msl_entry_point = "main0";',
        "};",
        "",
        "struct ShaderProgramMeta {",
        "  ShaderId id;",
        "  std::string_view name;",
        "  ShaderStageMeta vertex;",
        "  ShaderStageMeta fragment;",
        "};",
        "",
        "inline constexpr std::array<ShaderProgramMeta,",
        "                          static_cast<size_t>(ShaderId::Count)>",
        "    kShaderMetadata = {{",
    ])

    def fmt_stage(s: StageReflection) -> str:
        return (
            f'{{.name = "{s.name}", '
            f".num_samplers = {s.num_samplers}u, "
            f".num_storage_textures = {s.num_storage_textures}u, "
            f".num_storage_buffers = {s.num_storage_buffers}u, "
            f".num_uniform_buffers = {s.num_uniform_buffers}u, "
            f".ubo_size_bytes = {s.ubo_size_bytes}u, "
            f'.entry_point = "{s.entry_point}", '
            f'.msl_entry_point = "{s.msl_entry_point}"}}'
        )

    for idx, (name, enum_name, vs, fs) in enumerate(programs):
        comma = "," if idx + 1 < len(programs) else ""
        lines.append("        ShaderProgramMeta{")
        lines.append(f"            .id = ShaderId::{enum_name},")
        lines.append(f'            .name = "{name}",')
        lines.append(f"            .vertex = {fmt_stage(vs)},")
        lines.append(f"            .fragment = {fmt_stage(fs)},")
        lines.append(f"        }}{comma}")

    lines.extend([
        "    }};",
        "",
        "[[nodiscard]] constexpr const ShaderProgramMeta &",
        "getShaderMetadata(ShaderId id) noexcept {",
        "  return kShaderMetadata[static_cast<size_t>(id)];",
        "}",
        "",
        "enum class ComputeShaderId : uint8_t {",
    ])
    for idx, (_name, enum_name, _cs) in enumerate(computes):
        lines.append(f"  {enum_name} = {idx},")
    lines.extend([
        "  Count",
        "};",
        "",
        "struct ComputeShaderMeta {",
        "  ComputeShaderId id;",
        "  std::string_view name;",
        "  uint32_t num_samplers = 0;",
        "  uint32_t num_readonly_storage_textures = 0;",
        "  uint32_t num_readonly_storage_buffers = 0;",
        "  uint32_t num_readwrite_storage_textures = 0;",
        "  uint32_t num_readwrite_storage_buffers = 0;",
        "  uint32_t num_uniform_buffers = 0;",
        "  uint32_t threadcount_x = 1;",
        "  uint32_t threadcount_y = 1;",
        "  uint32_t threadcount_z = 1;",
        "  uint32_t ubo_size_bytes = 0;",
        '  std::string_view entry_point = "main";',
        '  std::string_view msl_entry_point = "main0";',
        "};",
        "",
        "inline constexpr std::array<ComputeShaderMeta,",
        "                          static_cast<size_t>(ComputeShaderId::Count)>",
        "    kComputeShaderMetadata = {{",
    ])
    for idx, (_name, enum_name, cs) in enumerate(computes):
        comma = "," if idx + 1 < len(computes) else ""
        lines.append(
            f"        ComputeShaderMeta{{.id = ComputeShaderId::{enum_name}, "
            f'.name = "{cs.name}", '
            f".num_samplers = {cs.num_samplers}u, "
            f".num_readonly_storage_textures = {cs.num_readonly_storage_textures}u, "
            f".num_readonly_storage_buffers = {cs.num_readonly_storage_buffers}u, "
            f".num_readwrite_storage_textures = {cs.num_readwrite_storage_textures}u, "
            f".num_readwrite_storage_buffers = {cs.num_readwrite_storage_buffers}u, "
            f".num_uniform_buffers = {cs.num_uniform_buffers}u, "
            f".threadcount_x = {cs.threadcount_x}u, "
            f".threadcount_y = {cs.threadcount_y}u, "
            f".threadcount_z = {cs.threadcount_z}u, "
            f".ubo_size_bytes = {cs.ubo_size_bytes}u, "
            f'.entry_point = "{cs.entry_point}", '
            f'.msl_entry_point = "{cs.msl_entry_point}"}}{comma}'
        )
    lines.extend([
        "    }};",
        "",
        "[[nodiscard]] constexpr const ComputeShaderMeta &",
        "getComputeShaderMetadata(ComputeShaderId id) noexcept {",
        "  return kComputeShaderMetadata[static_cast<size_t>(id)];",
        "}",
        "",
        "} // namespace MapEditor::Rendering",
        "",
    ])
    return "\n".join(lines)


def compile_all(
    shadercross: Path,
    out_root: Path,
) -> tuple[
    list[tuple[str, str, StageReflection, StageReflection]],
    list[tuple[str, str, ComputeReflection]],
    str,
]:
    programs: list[tuple[str, str, StageReflection, StageReflection]] = []
    computes: list[tuple[str, str, ComputeReflection]] = []
    with tempfile.TemporaryDirectory() as tmp_dir:
        json_tmp_dir = Path(tmp_dir)
        for shader_name, enum_name in SHADER_PROGRAMS:
            vs = compile_stage(shadercross, shader_name, "vertex", out_root, json_tmp_dir)
            fs = compile_stage(shadercross, shader_name, "fragment", out_root, json_tmp_dir)
            programs.append((shader_name, enum_name, vs, fs))
        for shader_name, enum_name in COMPUTE_SHADERS:
            cs = compile_compute_stage(shadercross, shader_name, out_root, json_tmp_dir)
            computes.append((shader_name, enum_name, cs))
    header_text = render_metadata_header(programs, computes, compute_source_hashes())
    return programs, computes, header_text


def check_only(shadercross: Path | None) -> int:
    errors: list[str] = []

    if not METADATA_PATH.is_file():
        errors.append(f"Missing generated metadata header: {METADATA_PATH}")
    for shader_name, _ in SHADER_PROGRAMS:
        for ext_stage in ("vert", "frag"):
            src = SHADER_SRC_DIR / f"{shader_name}.{ext_stage}.hlsl"
            if not src.is_file():
                errors.append(f"Missing HLSL source: {src}")
            for _fmt, subdir, out_ext in TARGETS:
                compiled = SHADER_OUT_DIR / subdir / f"{shader_name}.{ext_stage}.{out_ext}"
                if not compiled.is_file() or compiled.stat().st_size == 0:
                    errors.append(f"Missing or empty compiled shader: {compiled}")
                elif out_ext == "msl":
                    msl_text = compiled.read_text(encoding="utf-8", errors="replace")
                    if "main0(" not in msl_text:
                        errors.append(f"MSL missing main0 entrypoint: {compiled}")
    for shader_name, _ in COMPUTE_SHADERS:
        src = SHADER_SRC_DIR / f"{shader_name}.comp.hlsl"
        if not src.is_file():
            errors.append(f"Missing HLSL compute source: {src}")
        for _fmt, subdir, out_ext in TARGETS:
            compiled = SHADER_OUT_DIR / subdir / f"{shader_name}.comp.{out_ext}"
            if not compiled.is_file() or compiled.stat().st_size == 0:
                errors.append(f"Missing or empty compiled compute shader: {compiled}")
            elif out_ext == "msl":
                msl_text = compiled.read_text(encoding="utf-8", errors="replace")
                if "main0(" not in msl_text:
                    errors.append(f"MSL missing main0 entrypoint: {compiled}")

    if errors:
        for e in errors:
            print(f"ERROR: {e}", file=sys.stderr)
        return 1

    if shadercross is not None:
        with tempfile.TemporaryDirectory() as tmp_dir:
            tmp_out = Path(tmp_dir) / "compiled"
            _programs, _computes, expected_header = compile_all(shadercross, tmp_out)

            actual_header = METADATA_PATH.read_text(encoding="utf-8")
            if actual_header != expected_header:
                errors.append(f"Out-of-date metadata header: {METADATA_PATH}")

            for shader_name, _ in SHADER_PROGRAMS:
                for ext_stage in ("vert", "frag"):
                    for _fmt, subdir, out_ext in TARGETS:
                        rel = Path(subdir) / f"{shader_name}.{ext_stage}.{out_ext}"
                        actual_bytes = (SHADER_OUT_DIR / rel).read_bytes()
                        expected_bytes = (tmp_out / rel).read_bytes()
                        if actual_bytes != expected_bytes:
                            errors.append(f"Out-of-date compiled shader: {SHADER_OUT_DIR / rel}")
            for shader_name, _ in COMPUTE_SHADERS:
                for _fmt, subdir, out_ext in TARGETS:
                    rel = Path(subdir) / f"{shader_name}.comp.{out_ext}"
                    actual_bytes = (SHADER_OUT_DIR / rel).read_bytes()
                    expected_bytes = (tmp_out / rel).read_bytes()
                    if actual_bytes != expected_bytes:
                        errors.append(f"Out-of-date compiled compute shader: {SHADER_OUT_DIR / rel}")

            if not MANIFEST_PATH.is_file():
                errors.append(f"Missing shader artifact manifest: {MANIFEST_PATH}")
            else:
                expected_manifest = render_manifest_json(SHADER_OUT_DIR, METADATA_PATH.read_bytes())
                actual_manifest = MANIFEST_PATH.read_text(encoding="utf-8")
                if actual_manifest != expected_manifest:
                    errors.append(f"Out-of-date shader artifact manifest: {MANIFEST_PATH}")
    else:
        header_text = METADATA_PATH.read_text(encoding="utf-8")
        recorded_hashes: dict[str, str] = {}
        for m in re.finditer(r"^//\s+sha256:([^=]+)=([0-9a-f]{64})$", header_text, re.MULTILINE):
            recorded_hashes[m.group(1)] = m.group(2)
        current_hashes = compute_source_hashes()
        if recorded_hashes != current_hashes:
            errors.append(
                "Shader source hashes do not match ShaderMetadata.h (run tools/compile_shaders.py)"
            )
        if not MANIFEST_PATH.is_file():
            errors.append(f"Missing shader artifact manifest: {MANIFEST_PATH}")
        else:
            try:
                manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
            except Exception as exc:
                errors.append(f"Invalid shader artifact manifest {MANIFEST_PATH}: {exc}")
            else:
                if manifest.get("sourceHashes") != current_hashes:
                    errors.append("Manifest sourceHashes do not match current HLSL sources.")
                actual_meta_sha = hashlib.sha256(METADATA_PATH.read_bytes()).hexdigest()
                if manifest.get("metadataSha256") != actual_meta_sha:
                    errors.append("ShaderMetadata.h SHA-256 does not match manifest.json.")
                expected_artifacts = compute_artifact_hashes(SHADER_OUT_DIR)
                if manifest.get("artifacts") != expected_artifacts:
                    errors.append("Compiled shader artifact SHA-256 values do not match manifest.json.")

    if errors:
        for e in errors:
            print(f"ERROR: {e}", file=sys.stderr)
        return 1

    total_stages = len(SHADER_PROGRAMS) * 2 + len(COMPUTE_SHADERS)
    mode_note = "full recompile comparison" if shadercross is not None else "source + manifest SHA-256 check (shadercross not found)"
    print(f"OK: All {total_stages} shaders, ShaderMetadata.h, and manifest.json are up to date ({mode_note}).")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Compile SDL_GPU HLSL shaders via shadercross.")
    parser.add_argument("--shadercross", help="Explicit path to shadercross executable.")
    parser.add_argument("--check", action="store_true", help="Verify compiled shaders and metadata are up to date.")
    parser.add_argument(
        "--write-manifest",
        action="store_true",
        help="Verify existing shaders/metadata and write compiled/manifest.json without recompiling in place.",
    )
    args = parser.parse_args()

    try:
        shadercross = find_shadercross(args.shadercross)
    except FileNotFoundError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    if args.write_manifest:
        try:
            if not METADATA_PATH.is_file():
                raise FileNotFoundError(f"Missing generated metadata header: {METADATA_PATH}")
            if shadercross is not None:
                with tempfile.TemporaryDirectory() as tmp_dir:
                    tmp_out = Path(tmp_dir) / "compiled"
                    _programs, _computes, expected_header = compile_all(shadercross, tmp_out)
                    if METADATA_PATH.read_text(encoding="utf-8") != expected_header:
                        raise RuntimeError(f"Out-of-date metadata header: {METADATA_PATH}")
                    for rel in iter_expected_artifact_rels():
                        if (SHADER_OUT_DIR / rel).read_bytes() != (tmp_out / rel).read_bytes():
                            raise RuntimeError(f"Out-of-date compiled shader: {SHADER_OUT_DIR / rel}")
            else:
                header_text = METADATA_PATH.read_text(encoding="utf-8")
                recorded = {
                    m.group(1): m.group(2)
                    for m in re.finditer(r"^//\s+sha256:([^=]+)=([0-9a-f]{64})$", header_text, re.MULTILINE)
                }
                if recorded != compute_source_hashes():
                    raise RuntimeError("Shader source hashes do not match ShaderMetadata.h")
            manifest_text = render_manifest_json(SHADER_OUT_DIR, METADATA_PATH.read_bytes())
            MANIFEST_PATH.write_text(manifest_text, encoding="utf-8", newline="\n")
            mode = "after full shadercross verification" if shadercross is not None else "from source-hash check"
            print(f"Wrote {MANIFEST_PATH} ({mode}).")
            return 0
        except Exception as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return 1

    if args.check:
        try:
            return check_only(shadercross)
        except Exception as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return 1

    if shadercross is None:
        print(
            "ERROR: Could not locate shadercross executable. Pass --shadercross PATH or set SHADERCROSS.",
            file=sys.stderr,
        )
        return 1

    try:
        programs, computes, header_text = compile_all(shadercross, SHADER_OUT_DIR)
        METADATA_PATH.parent.mkdir(parents=True, exist_ok=True)
        METADATA_PATH.write_text(header_text, encoding="utf-8", newline="\n")
        MANIFEST_PATH.write_text(
            render_manifest_json(SHADER_OUT_DIR, METADATA_PATH.read_bytes()),
            encoding="utf-8",
            newline="\n",
        )
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    print(f"Compiled {len(programs) * 2 + len(computes)} HLSL stages to SPV, DXIL, and MSL using {shadercross}")
    print(f"Generated {METADATA_PATH}")
    print(f"Generated {MANIFEST_PATH}")
    print("Reflection summary:")
    for _name, _enum_name, vs, fs in programs:
        for s in (vs, fs):
            print(
                f"  {s.name:<24} samplers={s.num_samplers} "
                f"storage_textures={s.num_storage_textures} "
                f"storage_buffers={s.num_storage_buffers} "
                f"uniform_buffers={s.num_uniform_buffers} "
                f"ubo_bytes={s.ubo_size_bytes}"
            )
    for _name, _enum_name, cs in computes:
        print(
            f"  {cs.name:<24} samplers={cs.num_samplers} "
            f"ro_buf={cs.num_readonly_storage_buffers} "
            f"rw_buf={cs.num_readwrite_storage_buffers} "
            f"ubo={cs.num_uniform_buffers} "
            f"threads=({cs.threadcount_x},{cs.threadcount_y},{cs.threadcount_z})"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
