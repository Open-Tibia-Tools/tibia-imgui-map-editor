#!/usr/bin/env python3
"""
Visual proof screenshot comparison & GL/SDL_GPU parity verification tool.

Compares 18 deterministic 1920x1080 screenshots between --before and --after
directories, generates 18 triptych PNGs (BEFORE | AFTER | 8x AMPLIFIED DIFF),
computes SSIM / MAE / RMSE / max_delta / diff_pixels + Nearest sharpness on UI
frames, verifies cached==dynamic zero-diff parity (01a==01b, 04a==04b), and
writes a structured JSON report.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image, ImageDraw, ImageFont

EXPECTED_IMAGES: list[tuple[str, str]] = [
    ("01a_thais_cached.png", "tier1"),
    ("01b_thais_dynamic.png", "tier1"),
    ("02_alai_flats_z5.png", "tier2"),
    ("03a_kazordoon_light_z11.png", "tier2_blend"),
    ("03b_sewers_light_z8.png", "tier2_blend"),
    ("04a_thais_lod_cached.png", "tier1"),
    ("04b_thais_lod_dynamic.png", "tier1"),
    ("05_abdendriel_walls_ghost.png", "tier2_wall"),
    ("06_thais_silhouette_preview.png", "tier2_blend"),
    ("07a_minimap_1to1.png", "tier2"),
    ("07b_minimap_1to16.png", "tier2"),
    ("07c_ingame_preview.png", "tier2_blend"),
    ("07d_teleport_preview.png", "tier2"),
    ("08a_ui_100.png", "tier3_ui"),
    ("08b_ui_150.png", "tier3_ui"),
    ("08c_ui_200.png", "tier3_ui"),
    ("09_tibia1098_night.png", "tier2"),
    ("10_tibia740.png", "tier2"),
]

UI_IMAGES = {"08a_ui_100.png", "08b_ui_150.png", "08c_ui_200.png"}


def load_rgba(path: Path) -> np.ndarray:
    with Image.open(path) as img:
        return np.asarray(img.convert("RGBA"), dtype=np.uint8)


def box_blur_2d(arr: np.ndarray, k: int = 11) -> np.ndarray:
    pad = k // 2
    padded = np.pad(arr, ((pad, pad), (pad, pad)), mode="edge")
    cs = np.cumsum(padded, axis=0, dtype=np.float64)
    cs = np.pad(cs, ((1, 0), (0, 0)), mode="constant")
    vert = cs[k:, :] - cs[:-k, :]
    cs2 = np.cumsum(vert, axis=1, dtype=np.float64)
    cs2 = np.pad(cs2, ((0, 0), (1, 0)), mode="constant")
    return (cs2[:, k:] - cs2[:, :-k]) / float(k * k)


def compute_ssim(a_rgba: np.ndarray, b_rgba: np.ndarray) -> float:
    a = a_rgba[..., :3].astype(np.float64)
    b = b_rgba[..., :3].astype(np.float64)
    lum_a = 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]
    lum_b = 0.2126 * b[..., 0] + 0.7152 * b[..., 1] + 0.0722 * b[..., 2]

    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2

    mu_a = box_blur_2d(lum_a)
    mu_b = box_blur_2d(lum_b)
    mu_a2 = mu_a * mu_a
    mu_b2 = mu_b * mu_b
    mu_ab = mu_a * mu_b

    sigma_a2 = np.maximum(0.0, box_blur_2d(lum_a * lum_a) - mu_a2)
    sigma_b2 = np.maximum(0.0, box_blur_2d(lum_b * lum_b) - mu_b2)
    sigma_ab = box_blur_2d(lum_a * lum_b) - mu_ab

    num = (2.0 * mu_ab + c1) * (2.0 * sigma_ab + c2)
    den = (mu_a2 + mu_b2 + c1) * (sigma_a2 + sigma_b2 + c2)
    ssim_map = num / np.maximum(den, 1e-12)
    return float(np.mean(ssim_map))


def compute_nearest_sharpness(rgba: np.ndarray) -> float:
    """Measure pixel-edge sharpness in the palette/map regions (higher = crisper Nearest)."""
    h, w, _ = rgba.shape
    # Sample center+left UI/map/palette region excluding window title bars
    roi = rgba[int(h * 0.12) : int(h * 0.90), int(w * 0.02) : int(w * 0.80), :3].astype(np.float64)
    lum = 0.2126 * roi[..., 0] + 0.7152 * roi[..., 1] + 0.0722 * roi[..., 2]
    dx = np.abs(np.diff(lum, axis=1))
    dy = np.abs(np.diff(lum, axis=0))
    # Sharp transitions have strong gradient concentrated in 1-px steps vs 2-px blurred ramps
    lap = np.abs(
        -4.0 * lum[1:-1, 1:-1]
        + lum[:-2, 1:-1]
        + lum[2:, 1:-1]
        + lum[1:-1, :-2]
        + lum[1:-1, 2:]
    )
    grad_energy = float(np.mean(dx) + np.mean(dy))
    lap_energy = float(np.mean(lap))
    return lap_energy / max(grad_energy, 1e-6)


def compute_pair_metrics(a: np.ndarray, b: np.ndarray) -> dict[str, Any]:
    diff_i16 = np.abs(a.astype(np.int16) - b.astype(np.int16))
    rgb_diff = diff_i16[..., :3]
    pix_diff_mask = np.any(diff_i16 > 0, axis=-1)
    diff_pixels = int(np.count_nonzero(pix_diff_mask))
    total_pixels = int(a.shape[0] * a.shape[1])
    max_delta = int(np.max(diff_i16))
    mae = float(np.mean(rgb_diff))
    rmse = float(np.sqrt(np.mean(rgb_diff.astype(np.float64) ** 2)))
    ssim = 1.0 if diff_pixels == 0 else compute_ssim(a, b)
    return {
        "width": int(a.shape[1]),
        "height": int(a.shape[0]),
        "ssim": round(ssim, 6),
        "mae": round(mae, 6),
        "rmse": round(rmse, 6),
        "max_delta": max_delta,
        "diff_pixels": diff_pixels,
        "total_pixels": total_pixels,
        "diff_percent": round(100.0 * diff_pixels / max(total_pixels, 1), 6),
    }


def make_triptych(
    before: np.ndarray,
    after: np.ndarray,
    filename: str,
    metrics: dict[str, Any],
    out_path: Path,
) -> None:
    h, w, _ = before.shape
    header_h = 44
    gap = 4
    total_w = w * 3 + gap * 2
    total_h = h + header_h

    diff_rgb = np.abs(before[..., :3].astype(np.int16) - after[..., :3].astype(np.int16))
    amplified = np.clip(diff_rgb * 8, 0, 255).astype(np.uint8)
    diff_rgba = np.empty((h, w, 4), dtype=np.uint8)
    diff_rgba[..., :3] = amplified
    diff_rgba[..., 3] = 255

    canvas = Image.new("RGBA", (total_w, total_h), (24, 24, 28, 255))
    canvas.paste(Image.fromarray(before, "RGBA"), (0, header_h))
    canvas.paste(Image.fromarray(after, "RGBA"), (w + gap, header_h))
    canvas.paste(Image.fromarray(diff_rgba, "RGBA"), ((w + gap) * 2, header_h))

    draw = ImageDraw.Draw(canvas)
    font = ImageFont.load_default()
    summary = (
        f"{filename} | SSIM={metrics['ssim']:.5f} MAE={metrics['mae']:.3f} "
        f"RMSE={metrics['rmse']:.3f} max={metrics['max_delta']} "
        f"diff={metrics['diff_pixels']}px"
    )
    draw.text((12, 14), f"BEFORE | {summary}", fill=(235, 235, 240, 255), font=font)
    draw.text((w + gap + 12, 14), f"AFTER ({w}x{h})", fill=(235, 235, 240, 255), font=font)
    draw.text(((w + gap) * 2 + 12, 14), "8x AMPLIFIED DIFF", fill=(255, 190, 90, 255), font=font)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_path, format="PNG")


def verify_internal_pair(directory: Path, a_name: str, b_name: str) -> dict[str, Any]:
    a = load_rgba(directory / a_name)
    b = load_rgba(directory / b_name)
    if a.shape != b.shape:
        return {"diff_pixels": -1, "max_delta": -1, "error": f"shape mismatch {a.shape} vs {b.shape}"}
    m = compute_pair_metrics(a, b)
    return {"diff_pixels": m["diff_pixels"], "max_delta": m["max_delta"]}


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare visual proof PNGs and generate triptych diffs.")
    parser.add_argument("--before", required=True, type=Path, help="Baseline (before) screenshot dir")
    parser.add_argument("--after", required=True, type=Path, help="Candidate (after) screenshot dir")
    parser.add_argument("--out-dir", required=True, type=Path, help="Output directory for triptych PNGs")
    parser.add_argument("--report", required=True, type=Path, help="Output JSON report path")
    parser.add_argument(
        "--verify-gl-parity",
        action="store_true",
        help="Require all 18 PNGs in --before/--after and 0 diff pixels for 01a==01b & 04a==04b",
    )
    args = parser.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    args.report.parent.mkdir(parents=True, exist_ok=True)

    missing_before = [name for name, _ in EXPECTED_IMAGES if not (args.before / name).is_file()]
    missing_after = [name for name, _ in EXPECTED_IMAGES if not (args.after / name).is_file()]
    if missing_before or missing_after:
        print(
            f"ERROR: Missing PNGs before={missing_before} after={missing_after}",
            file=sys.stderr,
        )
        return 1

    before_01 = verify_internal_pair(args.before, "01a_thais_cached.png", "01b_thais_dynamic.png")
    before_04 = verify_internal_pair(args.before, "04a_thais_lod_cached.png", "04b_thais_lod_dynamic.png")
    after_01 = verify_internal_pair(args.after, "01a_thais_cached.png", "01b_thais_dynamic.png")
    after_04 = verify_internal_pair(args.after, "04a_thais_lod_cached.png", "04b_thais_lod_dynamic.png")

    image_reports: dict[str, Any] = {}
    dimension_errors: list[str] = []

    for filename, tier in EXPECTED_IMAGES:
        b_arr = load_rgba(args.before / filename)
        a_arr = load_rgba(args.after / filename)
        if b_arr.shape != a_arr.shape:
            dimension_errors.append(f"{filename}: before {b_arr.shape} != after {a_arr.shape}")
            continue
        if b_arr.shape[0] <= 0 or b_arr.shape[1] <= 0:
            dimension_errors.append(f"{filename}: invalid dimensions {b_arr.shape}")
            continue

        metrics = compute_pair_metrics(b_arr, a_arr)
        metrics["tier"] = tier
        if filename in UI_IMAGES:
            metrics["before_nearest_sharpness"] = round(compute_nearest_sharpness(b_arr), 4)
            metrics["after_nearest_sharpness"] = round(compute_nearest_sharpness(a_arr), 4)

        make_triptych(b_arr, a_arr, filename, metrics, args.out_dir / f"diff_{filename}")
        image_reports[filename] = metrics

    parity_ok = (
        before_01["diff_pixels"] == 0
        and before_04["diff_pixels"] == 0
        and after_01["diff_pixels"] == 0
        and after_04["diff_pixels"] == 0
        and not dimension_errors
    )

    report = {
        "before_dir": str(args.before),
        "after_dir": str(args.after),
        "out_dir": str(args.out_dir),
        "image_count": len(image_reports),
        "dimension_errors": dimension_errors,
        "before_01a_01b": before_01,
        "before_04a_04b": before_04,
        "after_01a_01b": after_01,
        "after_04a_04b": after_04,
        "parity_ok": parity_ok,
        "images": image_reports,
    }
    args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    print(
        f"Compared {len(image_reports)}/18 images | "
        f"before 01a==01b diff={before_01['diff_pixels']}, 04a==04b diff={before_04['diff_pixels']} | "
        f"after 01a==01b diff={after_01['diff_pixels']}, 04a==04b diff={after_04['diff_pixels']}"
    )

    if args.verify_gl_parity and not parity_ok:
        print("ERROR: GL parity verification failed!", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
