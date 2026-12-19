#!/usr/bin/env python3
"""
GoldSrc Reborn — Clean-Room Local 4x AI + PBR Texture Pack Upscaler (`tools/gsr_upscale_pack.py`).

Reads a user's local Half-Life / CS 1.6 / GoldSrc mod folder (WAD3 archives, BSP v30 embedded
miptex, MDL v10 skins, and 6-sided TGA skyboxes), runs a SOTA GPU super-resolution model
(HAT-L / DAT / UltraSharpV2 via Spandrel + PyTorch CUDA) with:
  - Circular wrap-padding for 100% seamless world texture tiling
  - Edge color dilation (alpha-bleed) for `{` cutout fences/grates and STUDIO_NF_MASKED skins
  - Shape-grouped BF16/FP16 batched GPU inference (10x+ faster on RTX GPUs)
  - Optional GPU-synthesized PBR companion maps (_norm, _orm, _emit) guided by sound/materials.txt
and packages everything into a ready-to-load `.zip` texture pack for GoldSrc Reborn.

Zero copyrighted game files are bundled or committed; this tool only processes the user's own local files.
"""

from __future__ import annotations

import argparse
import collections
import glob
import io
import json
import math
import os
import pathlib
import struct
import sys
import time
import urllib.request
import zipfile
from typing import Dict, List, Optional, Tuple

import numpy as np
from PIL import Image
import torch
import torch.nn.functional as F

try:
    import spandrel
except ImportError as exc:
    raise SystemExit("spandrel is required: pip install spandrel pillow safetensors huggingface_hub") from exc


MODELS = {
    "ultrasharpv2": {
        "filename": "4x-UltraSharpV2.safetensors",
        "url": "https://huggingface.co/Kim2091/UltraSharpV2/resolve/main/4x-UltraSharpV2.safetensors",
        "desc": "4x-UltraSharpV2 (next-gen ultra-sharp game/photo restoration, fast & crisp)",
    },
    "hat-l": {
        "filename": "4xNomos8kHAT-L_otf.safetensors",
        "url": "https://huggingface.co/Phips/4xNomos8kHAT-L_otf/resolve/main/4xNomos8kHAT-L_otf.safetensors",
        "desc": "4xNomos8kHAT-L_otf (Hybrid Attention Transformer Large, massive detail recovery)",
    },
    "dat": {
        "filename": "4xNomos8kDAT.safetensors",
        "url": "https://huggingface.co/easygoing0114/AI_upscalers/resolve/main/4xNomos8kDAT.safetensors",
        "desc": "4xNomos8kDAT (Dual Aggregation Transformer trained on Nomos8k)",
    },
    "ultrasharp": {
        "filename": "4x-UltraSharp.safetensors",
        "url": "https://huggingface.co/Kim2091/UltraSharp/resolve/main/4x-UltraSharp.safetensors",
        "desc": "4x-UltraSharp (classic RRDBNet game texture restoration)",
    },
}

SKIP_WORLD_TEXTURES = {
    "aaatrigger", "clip", "origin", "hint", "skip", "null", "sky",
    "bevel", "nodraw", "solidhint", "contentwater", "contentempty",
}

SKIP_WAD_FILENAMES = {
    "fonts.wad", "gfx.wad", "cached.wad", "tempdecal.wad", "spraypaint.wad",
}


def sanitize_zip_tex_name(name: str) -> str:
    """Normalizes a GoldSrc texture name to a safe lowercase relative filename stem."""
    out = []
    for ch in name.strip().lower():
        if ch in ("/", "\\", ":", "*", "?", '"', "<", ">", "|"):
            out.append("_")
        elif ord(ch) < 32:
            continue
        else:
            out.append(ch)
    return "".join(out).strip(".")


def parse_materials_txt(mod_dirs: List[pathlib.Path]) -> Dict[str, str]:
    """Parses GoldSrc sound/materials.txt into {prefix_lower: material_char}."""
    mat_map: Dict[str, str] = {}
    for d in mod_dirs:
        p = d / "sound" / "materials.txt"
        if not p.is_file():
            continue
        try:
            text = p.read_text(encoding="latin1", errors="ignore")
        except OSError:
            continue
        for raw in text.splitlines():
            line = raw.split("//", 1)[0].strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) >= 2 and len(parts[0]) == 1:
                mat_map[parts[1].lower()] = parts[0].upper()
    return mat_map


def classify_material(tex_name: str, mat_map: Dict[str, str]) -> Tuple[str, float, float, float, bool]:
    """
    Returns (mat_char, base_roughness, base_metallic, bump_strength, is_emissive).
    """
    low = tex_name.lower()
    is_emissive = (
        low.startswith("+0~") or low.startswith("+a~") or low.startswith("~")
        or "light" in low and ("~" in low or low.startswith("+"))
        or "lava" in low or "nuke" in low or "laser" in low
    )
    if low.startswith("!") or "water" in low or "slime" in low:
        return ("S", 0.08, 0.0, 0.45, "lava" in low)

    mat_char = "C"
    # Match exact or prefix from materials.txt (GoldSrc checks leading characters, max 12)
    clean = low.lstrip("+-0123456789~{!")
    if low in mat_map:
        mat_char = mat_map[low]
    elif clean in mat_map:
        mat_char = mat_map[clean]
    else:
        for k, v in mat_map.items():
            if low.startswith(k) or clean.startswith(k):
                mat_char = v
                break
        else:
            if any(w in low for w in ("metal", "steel", "iron", "pipe", "grate", "vent", "door", "trm", "elev", "crate_m", "chrome", "barrel")):
                mat_char = "M"
            elif any(w in low for w in ("glass", "window", "glss")):
                mat_char = "G"
            elif any(w in low for w in ("tile", "lab", "floor", "marb")):
                mat_char = "T"
            elif any(w in low for w in ("wood", "crate", "plank", "box")):
                mat_char = "W"
            elif any(w in low for w in ("dirt", "sand", "mud", "grass", "rock", "xeno", "cliff")):
                mat_char = "D"
            elif any(w in low for w in ("comp", "screen", "panel", "mon", "console", "c1a", "c2a")):
                mat_char = "P"

    # (roughness, metallic, bump_strength)
    presets = {
        "M": (0.34, 0.82, 0.85),  # Metal
        "V": (0.38, 0.78, 0.90),  # Vent duct
        "G": (0.08, 0.05, 0.20),  # Glass
        "Y": (0.08, 0.05, 0.20),  # Unbreakable glass
        "T": (0.28, 0.05, 0.65),  # Lab tile
        "P": (0.32, 0.35, 0.70),  # Computer / electronics
        "W": (0.72, 0.00, 0.95),  # Wood
        "D": (0.88, 0.00, 1.15),  # Dirt / rock / Xen
        "S": (0.14, 0.00, 0.50),  # Slosh / liquid
        "C": (0.80, 0.00, 1.00),  # Concrete / stone
    }
    r, m, b = presets.get(mat_char, (0.78, 0.0, 0.95))
    return (mat_char, r, m, b, is_emissive)


def decode_miptex(buf: bytes, ofs: int, name_override: str = "", index_alpha: bool = False) -> Optional[Tuple[str, np.ndarray, bool]]:
    """Decodes GoldSrc miptex_t into (name, RGBA uint8 [H,W,4], alpha_masked)."""
    if ofs < 0 or ofs + 40 > len(buf):
        return None
    raw_name = buf[ofs:ofs + 16].split(b"\x00", 1)[0].decode("latin1", errors="ignore")
    name = name_override if name_override else raw_name
    w, h, m0, m1, m2, m3 = struct.unpack_from("<6I", buf, ofs + 16)
    if w == 0 or h == 0 or w > 2048 or h > 2048 or m0 == 0 or m3 == 0:
        return None
    px_count = w * h
    m0_abs = ofs + m0
    m3_abs = ofs + m3
    m3_sz = max(1, w // 8) * max(1, h // 8)
    pal_hdr = m3_abs + m3_sz
    if m0_abs + px_count > len(buf) or pal_hdr + 2 > len(buf):
        return None
    ncolors = struct.unpack_from("<H", buf, pal_hdr)[0]
    if ncolors == 0 or ncolors > 256 or pal_hdr + 2 + ncolors * 3 > len(buf):
        return None

    idx = np.frombuffer(buf, dtype=np.uint8, count=px_count, offset=m0_abs).reshape((h, w))
    pal = np.frombuffer(buf, dtype=np.uint8, count=ncolors * 3, offset=pal_hdr + 2).reshape((ncolors, 3))
    alpha_masked = (not index_alpha) and name.startswith("{")

    rgba = np.empty((h, w, 4), dtype=np.uint8)
    if index_alpha:
        tint = pal[ncolors - 1]
        rgba[..., 0] = tint[0]
        rgba[..., 1] = tint[1]
        rgba[..., 2] = tint[2]
        rgba[..., 3] = idx
        return (name, rgba, True)

    safe_idx = np.where(idx < ncolors, idx, 0)
    rgba[..., :3] = pal[safe_idx]
    if alpha_masked:
        rgba[..., 3] = np.where(idx == 255, 0, 255).astype(np.uint8)
    else:
        rgba[..., 3] = 255
    return (name, rgba, alpha_masked)


def extract_wad3_textures(wad_path: pathlib.Path, out_map: Dict[str, Tuple[np.ndarray, bool]]) -> int:
    data = wad_path.read_bytes()
    if len(data) < 12 or data[:4] != b"WAD3":
        return 0
    cnt, dirofs = struct.unpack_from("<ii", data, 4)
    if cnt <= 0 or dirofs < 0 or dirofs + cnt * 32 > len(data):
        return 0
    is_decal_wad = wad_path.name.lower() == "decals.wad"
    added = 0
    for i in range(cnt):
        o = dirofs + i * 32
        fofs, dsz, usz, typ, comp = struct.unpack_from("<iiiBB", data, o)
        ename = data[o + 16:o + 32].split(b"\x00", 1)[0].decode("latin1", errors="ignore")
        if typ != 0x43 or comp != 0 or not ename:
            continue
        low = ename.lower()
        if low in SKIP_WORLD_TEXTURES or low in out_map:
            continue
        if fofs < 0 or fofs + dsz > len(data):
            continue
        res = decode_miptex(data[fofs:fofs + dsz], 0, ename, index_alpha=is_decal_wad)
        if res is not None:
            _, rgba, amask = res
            out_map[low] = (rgba, amask)
            added += 1
    return added


def extract_bsp_embedded_textures(bsp_path: pathlib.Path, out_map: Dict[str, Tuple[np.ndarray, bool]]) -> int:
    data = bsp_path.read_bytes()
    if len(data) < 124 or struct.unpack_from("<i", data, 0)[0] != 30:
        return 0
    tofs, tlen = struct.unpack_from("<ii", data, 4 + 2 * 8)
    if tofs < 0 or tlen < 4 or tofs + tlen > len(data):
        return 0
    tex_lump = data[tofs:tofs + tlen]
    n = struct.unpack_from("<i", tex_lump, 0)[0]
    if n <= 0 or 4 + n * 4 > len(tex_lump):
        return 0
    added = 0
    for i in range(n):
        mofs = struct.unpack_from("<i", tex_lump, 4 + i * 4)[0]
        if mofs < 0 or mofs + 40 > len(tex_lump):
            continue
        res = decode_miptex(tex_lump, mofs)
        if res is None:
            continue
        name, rgba, amask = res
        low = name.lower()
        if not low or low in SKIP_WORLD_TEXTURES or low in out_map:
            continue
        out_map[low] = (rgba, amask)
        added += 1
    return added


def extract_mdl_textures(mod_dir: pathlib.Path) -> Dict[str, Tuple[np.ndarray, bool]]:
    """Extracts all MDL v10 skins into {'models/<rel_stem>/<skin_stem>': (rgba, alpha_masked)}."""
    out: Dict[str, Tuple[np.ndarray, bool]] = {}
    models_root = mod_dir / "models"
    if not models_root.is_dir():
        return out

    for mdl_path in sorted(models_root.rglob("*.mdl")):
        rel = mdl_path.relative_to(mod_dir).as_posix().lower()
        stem = rel[:-4]  # e.g. models/v_crowbar or models/scientistt
        # If this is a *t.mdl sibling texture model, associate skins with the base model stem too
        data = mdl_path.read_bytes()
        if len(data) < 204 or data[:4] != b"IDST" or struct.unpack_from("<i", data, 4)[0] != 10:
            continue
        num_tex, tex_idx = struct.unpack_from("<ii", data, 180)
        if num_tex <= 0 or num_tex > 256 or tex_idx < 0 or tex_idx + num_tex * 80 > len(data):
            continue
        target_stem = stem[:-1] if (stem.endswith("t") and (mdl_path.parent / (mdl_path.stem[:-1] + ".mdl")).is_file()) else stem
        for i in range(num_tex):
            to = tex_idx + i * 80
            tname = data[to:to + 64].split(b"\x00", 1)[0].decode("latin1", errors="ignore")
            flags, w, h, idx_ofs = struct.unpack_from("<iiii", data, to + 64)
            if w <= 0 or h <= 0 or w > 2048 or h > 2048 or idx_ofs < 0:
                continue
            px_count = w * h
            if idx_ofs + px_count + 768 > len(data):
                continue
            idx = np.frombuffer(data, dtype=np.uint8, count=px_count, offset=idx_ofs).reshape((h, w))
            pal = np.frombuffer(data, dtype=np.uint8, count=768, offset=idx_ofs + px_count).reshape((256, 3))
            amask = (flags & 0x0040) != 0  # STUDIO_NF_MASKED
            rgba = np.empty((h, w, 4), dtype=np.uint8)
            rgba[..., :3] = pal[idx]
            rgba[..., 3] = np.where(idx == 255, 0, 255).astype(np.uint8) if amask else 255

            skin_clean = sanitize_zip_tex_name(pathlib.Path(tname).stem if tname else f"skin_{i}")
            key = f"{target_stem}/{skin_clean}"
            if key not in out:
                out[key] = (rgba, amask)
    return out


def bleed_alpha_rgb(rgba: np.ndarray, iters: int = 8) -> np.ndarray:
    """Dilates opaque RGB colors into transparent pixels to prevent AI edge halos on `{` grates."""
    rgb = rgba[..., :3].astype(np.float32).copy()
    mask = (rgba[..., 3] > 127)
    if mask.all() or (~mask).all():
        return rgba[..., :3]
    for _ in range(iters):
        if mask.all():
            break
        acc = np.zeros_like(rgb)
        cnt = np.zeros(mask.shape, dtype=np.float32)
        for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1), (-1, -1), (-1, 1), (1, -1), (1, 1)):
            sm = np.roll(np.roll(mask, dy, axis=0), dx, axis=1)
            sr = np.roll(np.roll(rgb, dy, axis=0), dx, axis=1)
            acc += sr * sm[..., None]
            cnt += sm.astype(np.float32)
        fill = (~mask) & (cnt > 0)
        if not fill.any():
            break
        rgb[fill] = acc[fill] / cnt[fill, None]
        mask[fill] = True
    return np.clip(rgb + 0.5, 0, 255).astype(np.uint8)


def encode_tga_bytes(img: np.ndarray, has_alpha: bool) -> bytes:
    """Fast uncompressed top-down 24-bit BGR or 32-bit BGRA TGA (ideal for ZIP_DEFLATED)."""
    h, w = img.shape[:2]
    bpp = 32 if has_alpha else 24
    # Image descriptor: bit 5 = top-left origin (0x20), plus 8 alpha bits if 32-bit
    desc = 0x28 if has_alpha else 0x20
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h, bpp, desc)
    if has_alpha:
        bgra = img[..., [2, 1, 0, 3]]
        return header + np.ascontiguousarray(bgra).tobytes()
    bgr = img[..., [2, 1, 0]]
    return header + np.ascontiguousarray(bgr).tobytes()


def synthesize_pbr_maps_gpu(
    rgb_tensor: torch.Tensor,
    base_roughness: float,
    base_metallic: float,
    bump_strength: float,
    is_emissive: bool,
) -> Tuple[np.ndarray, np.ndarray, Optional[np.ndarray]]:
    """
    Synthesizes tangent-space Normal (RGB), ORM (R=AO, G=Roughness, B=Metallic),
    and optional Emissive (RGB) on GPU from a [1, 3, H, W] float32 [0..1] tensor.
    """
    # Luminance height proxy
    lum = 0.299 * rgb_tensor[:, 0:1] + 0.587 * rgb_tensor[:, 1:2] + 0.114 * rgb_tensor[:, 2:3]

    # Multi-scale Scharr gradients (fine + medium detail) using wrap padding when safe
    _, _, rh, rw = lum.shape
    pad1_mode = "circular" if (rh >= 2 and rw >= 2) else "replicate"
    pad2_mode = "circular" if (rh >= 3 and rw >= 3) else "replicate"
    pad4_mode = "circular" if (rh >= 5 and rw >= 5) else "replicate"

    kx = torch.tensor([[-3.0, 0.0, 3.0], [-10.0, 0.0, 10.0], [-3.0, 0.0, 3.0]],
                      device=rgb_tensor.device, dtype=torch.float32).view(1, 1, 3, 3) / 16.0
    ky = kx.transpose(2, 3)

    lum_pad = F.pad(lum, (1, 1, 1, 1), mode=pad1_mode)
    gx1 = F.conv2d(lum_pad, kx)
    gy1 = F.conv2d(lum_pad, ky)

    lum_blur = F.avg_pool2d(F.pad(lum, (2, 2, 2, 2), mode=pad2_mode), kernel_size=5, stride=1)
    lum_bpad = F.pad(lum_blur, (1, 1, 1, 1), mode=pad1_mode)
    gx2 = F.conv2d(lum_bpad, kx)
    gy2 = F.conv2d(lum_bpad, ky)

    gx = (gx1 * 0.65 + gx2 * 1.15) * (bump_strength * 2.4)
    gy = (gy1 * 0.65 + gy2 * 1.15) * (bump_strength * 2.4)
    gz = torch.ones_like(gx)

    norm = torch.cat([-gx, -gy, gz], dim=1)
    norm = F.normalize(norm, dim=1, eps=1e-6)
    norm_u8 = ((norm * 0.5 + 0.5).clamp(0.0, 1.0)[0].permute(1, 2, 0) * 255.0 + 0.5).to(torch.uint8).cpu().numpy()

    # Local micro-AO + material roughness/metallic variation
    local_mean = F.avg_pool2d(F.pad(lum, (4, 4, 4, 4), mode=pad4_mode), kernel_size=9, stride=1)
    ao = (0.72 + 0.28 * (lum / (local_mean + 0.15)).clamp(0.0, 1.4)).clamp(0.25, 1.0)
    rough = (base_roughness + (local_mean - lum) * 0.35).clamp(0.05, 0.98)
    metal = torch.full_like(rough, base_metallic)
    if base_metallic > 0.2:
        # Brighter highlights on metal stay slightly cleaner/more metallic, dark crevices rustier
        metal = (base_metallic * (0.65 + 0.45 * lum)).clamp(0.0, 1.0)
    orm = torch.cat([ao, rough, metal], dim=1)
    orm_u8 = (orm[0].permute(1, 2, 0) * 255.0 + 0.5).to(torch.uint8).cpu().numpy()

    emit_u8: Optional[np.ndarray] = None
    if is_emissive:
        # Extract bright self-illuminated pixels smoothly
        mask = ((lum - 0.45) / 0.35).clamp(0.0, 1.0) ** 1.5
        emit = (rgb_tensor * mask).clamp(0.0, 1.0)
        emit_u8 = (emit[0].permute(1, 2, 0) * 255.0 + 0.5).to(torch.uint8).cpu().numpy()

    return norm_u8, orm_u8, emit_u8


def download_model_if_needed(model_key: str, cache_dir: pathlib.Path) -> pathlib.Path:
    info = MODELS[model_key]
    cache_dir.mkdir(parents=True, exist_ok=True)
    target = cache_dir / info["filename"]
    if target.is_file() and target.stat().st_size > 1_000_000:
        print(f"[Model] Using cached {target} ({target.stat().st_size / 1e6:.1f} MB)", flush=True)
        return target
    print(f"[Model] Downloading {info['filename']} ({info['desc']})...", flush=True)
    tmp = target.with_suffix(".tmp")
    req = urllib.request.Request(info["url"], headers={"User-Agent": "GoldSrcReborn-Upscaler/1.0"})
    with urllib.request.urlopen(req, timeout=180) as resp, open(tmp, "wb") as out:
        total = int(resp.headers.get("Content-Length", "0") or "0")
        done = 0
        while True:
            chunk = resp.read(1024 * 1024)
            if not chunk:
                break
            out.write(chunk)
            done += len(chunk)
            if total > 0 and (done % (8 * 1024 * 1024) < 1024 * 1024 or done == total):
                print(f"  {done / 1e6:.1f} / {total / 1e6:.1f} MB", flush=True)
    tmp.replace(target)
    print(f"[Model] Downloaded {target.name} ({target.stat().st_size / 1e6:.1f} MB)", flush=True)
    return target


def _forward_model(model: torch.nn.Module, t: torch.Tensor, device: torch.device, use_bf16: bool) -> torch.Tensor:
    with torch.inference_mode():
        if use_bf16 and device.type == "cuda":
            with torch.amp.autocast("cuda", dtype=torch.bfloat16):
                return model(t).float()
        return model(t).float()


def _forward_tiled(
    model: torch.nn.Module,
    t: torch.Tensor,
    scale: int,
    device: torch.device,
    use_bf16: bool,
    window_size: int,
    tile_size: int = 160,
    tile_pad: int = 16,
) -> torch.Tensor:
    b, c, h, w = t.shape
    out = torch.empty((b, c, h * scale, w * scale), dtype=torch.float32, device=device)
    tiles_y = (h + tile_size - 1) // tile_size
    tiles_x = (w + tile_size - 1) // tile_size
    for ty in range(tiles_y):
        y0 = ty * tile_size
        y1 = min(y0 + tile_size, h)
        in_y0 = max(y0 - tile_pad, 0)
        in_y1 = min(y1 + tile_pad, h)
        for tx in range(tiles_x):
            x0 = tx * tile_size
            x1 = min(x0 + tile_size, w)
            in_x0 = max(x0 - tile_pad, 0)
            in_x1 = min(x1 + tile_pad, w)
            patch = t[:, :, in_y0:in_y1, in_x0:in_x1]
            _, _, ph, pw = patch.shape
            rh = (window_size - (ph % window_size)) % window_size if window_size > 1 else 0
            rw = (window_size - (pw % window_size)) % window_size if window_size > 1 else 0
            if rh > 0 or rw > 0:
                patch = F.pad(patch, (0, rw, 0, rh), mode="replicate")
            po = _forward_model(model, patch, device, use_bf16)
            cy0 = (y0 - in_y0) * scale
            cx0 = (x0 - in_x0) * scale
            out[:, :, y0 * scale:y1 * scale, x0 * scale:x1 * scale] = po[
                :, :, cy0:cy0 + (y1 - y0) * scale, cx0:cx0 + (x1 - x0) * scale
            ]
    return out


def run_upscale_batch(
    model: torch.nn.Module,
    scale: int,
    rgbs: List[np.ndarray],
    device: torch.device,
    use_bf16: bool,
    wrap_pad: int,
    window_size: int,
) -> List[torch.Tensor]:
    """Runs a shape-homogeneous batch through the Spandrel SR model on GPU (with automatic overlapped tiling)."""
    # Convert [B, H, W, 3] -> [B, 3, H, W] float32 [0..1]
    arr = np.stack(rgbs, axis=0).astype(np.float32) * (1.0 / 255.0)
    t = torch.from_numpy(arr).permute(0, 3, 1, 2).to(device, non_blocking=True)
    _, _, h, w = t.shape

    pad_l = pad_r = pad_t = pad_b = 0
    if wrap_pad > 0:
        # Clamp wrap pad so it never exceeds input dims (circular pad requires pad < dim in PyTorch)
        px = min(wrap_pad, max(0, w - 1))
        py = min(wrap_pad, max(0, h - 1))
        if px > 0 or py > 0:
            t = F.pad(t, (px, px, py, py), mode="circular")
            pad_l = pad_r = px
            pad_t = pad_b = py

    # Guarantee minimum spatial size (>= max(window_size, 32)) so HAT/DAT reflect-padding never fails on tiny 1x4 MDL skins
    min_dim = max(window_size, 32)
    _, _, ph, pw = t.shape
    extra_h = max(0, min_dim - ph)
    extra_w = max(0, min_dim - pw)
    if extra_h > 0 or extra_w > 0:
        t = F.pad(t, (0, extra_w, 0, extra_h), mode="replicate")
        pad_r += extra_w
        pad_b += extra_h

    _, _, ph, pw = t.shape
    if ph > 160 or pw > 160:
        out = _forward_tiled(model, t, scale, device, use_bf16, window_size, tile_size=128, tile_pad=16)
    else:
        # Transformer models (HAT/DAT/SwinIR) require spatial dims divisible by window_size
        if window_size > 1:
            rem_h = (window_size - (ph % window_size)) % window_size
            rem_w = (window_size - (pw % window_size)) % window_size
            if rem_h > 0 or rem_w > 0:
                mode = "circular" if (wrap_pad > 0 and rem_h < ph and rem_w < pw) else "reflect"
                if mode == "reflect" and (rem_h >= ph or rem_w >= pw):
                    mode = "replicate"
                t = F.pad(t, (0, rem_w, 0, rem_h), mode=mode)
                pad_r += rem_w
                pad_b += rem_h
        out = _forward_model(model, t, device, use_bf16)

    out = out.clamp(0.0, 1.0)
    y0 = pad_t * scale
    x0 = pad_l * scale
    out = out[:, :, y0:y0 + h * scale, x0:x0 + w * scale]
    return [out[i:i + 1] for i in range(out.shape[0])]


def main() -> int:
    parser = argparse.ArgumentParser(description="GoldSrc Reborn 4x AI + PBR Texture Pack Builder")
    parser.add_argument("--game-dir", required=True, help="Path to GoldSrc mod dir (e.g. C:\\Games\\...\\valve)")
    parser.add_argument("--extra-mat-dir", default="", help="Optional fallback mod dir for sound/materials.txt")
    parser.add_argument("--output-zip", required=True, help="Output .zip pack path (keep outside Git repo!)")
    parser.add_argument("--model", choices=list(MODELS.keys()), default="ultrasharpv2", help="AI upscaler model")
    parser.add_argument("--model-cache", default=str(pathlib.Path.home() / ".cache" / "gsr_upscale_models"))
    parser.add_argument("--max-dim", type=int, default=1024, help="Cap upscaled output width/height (default 1024)")
    parser.add_argument("--pbr", action="store_true", help="Also synthesize PBR _norm / _orm / _emit companion maps")
    parser.add_argument("--include-models", action="store_true", help="Also upscale MDL v10 skins (models/*.mdl)")
    parser.add_argument("--include-skyboxes", action="store_true", help="Also upscale gfx/env/*.tga skyboxes")
    parser.add_argument("--max-textures", type=int, default=0, help="Optional cap for quick testing (0 = all)")
    args = parser.parse_args()

    t0 = time.time()
    mod_dir = pathlib.Path(args.game_dir)
    if not mod_dir.is_dir():
        print(f"ERROR: game-dir not found: {mod_dir}", file=sys.stderr)
        return 1

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    if device.type == "cuda":
        torch.cuda.set_per_process_memory_fraction(0.80)
    use_bf16 = (device.type == "cuda" and torch.cuda.is_bf16_supported())
    print(f"[GPU] Device: {torch.cuda.get_device_name(0) if device.type == 'cuda' else 'CPU'} | bf16={use_bf16}", flush=True)

    # 1. Load SOTA Spandrel model
    model_path = download_model_if_needed(args.model, pathlib.Path(args.model_cache))
    desc = spandrel.ModelLoader(device=device).load_from_file(str(model_path))
    model = desc.model.eval().to(device)
    scale = int(desc.scale)
    window_size = int(getattr(desc.size_requirements, "multiple_of", 1) or 1)
    model_ws = int(getattr(model, "window_size", 1) or 1)
    window_size = max(window_size, model_ws, 1)
    print(f"[Model] Loaded {desc.architecture.name} (scale={scale}x, multiple_of={window_size})", flush=True)

    # 2. Parse materials.txt for PBR classification
    mat_dirs = [mod_dir]
    if args.extra_mat_dir:
        mat_dirs.append(pathlib.Path(args.extra_mat_dir))
    mat_map = parse_materials_txt(mat_dirs)
    print(f"[Materials] Parsed {len(mat_map)} sound/materials.txt entries", flush=True)

    # 3. Extract all unique world textures (WAD3 + BSP embedded)
    world_textures: Dict[str, Tuple[np.ndarray, bool]] = {}
    wad_files = sorted(mod_dir.glob("*.wad"), key=lambda p: (p.name.lower() == "halflife.wad", p.name.lower()))
    for wf in wad_files:
        if wf.name.lower() in SKIP_WAD_FILENAMES:
            continue
        n = extract_wad3_textures(wf, world_textures)
        if n > 0:
            print(f"  [WAD3] {wf.name}: +{n} textures", flush=True)

    maps_dir = mod_dir / "maps"
    bsp_added = 0
    if maps_dir.is_dir():
        for bf in sorted(maps_dir.glob("*.bsp")):
            bsp_added += extract_bsp_embedded_textures(bf, world_textures)
    if bsp_added > 0:
        print(f"  [BSP30] embedded maps/*.bsp: +{bsp_added} textures", flush=True)

    mdl_textures: Dict[str, Tuple[np.ndarray, bool]] = {}
    if args.include_models:
        mdl_textures = extract_mdl_textures(mod_dir)
        print(f"  [MDL10] models/**/*.mdl: +{len(mdl_textures)} skins", flush=True)

    sky_files: List[pathlib.Path] = []
    if args.include_skyboxes and (mod_dir / "gfx" / "env").is_dir():
        sky_files = sorted((mod_dir / "gfx" / "env").glob("*.tga"))
        print(f"  [SKY] gfx/env/*.tga: +{len(sky_files)} faces", flush=True)

    # Prepare unified job list: (kind, zip_stem, rgba, alpha_masked, wrap_pad)
    jobs: List[Tuple[str, str, np.ndarray, bool, int]] = []
    for name, (rgba, amask) in world_textures.items():
        safe = sanitize_zip_tex_name(name)
        if safe:
            jobs.append(("world", f"textures/{safe}", rgba, amask, 16))
    for rel_key, (rgba, amask) in mdl_textures.items():
        jobs.append(("model", rel_key, rgba, amask, 0))
    for sf in sky_files:
        try:
            im = Image.open(sf).convert("RGB")
            arr = np.asarray(im, dtype=np.uint8)
            rgba = np.concatenate([arr, np.full((arr.shape[0], arr.shape[1], 1), 255, dtype=np.uint8)], axis=2)
            jobs.append(("sky", f"gfx/env/{sf.stem.lower()}", rgba, False, 0))
        except Exception:
            pass

    if args.max_textures > 0:
        jobs = jobs[:args.max_textures]

    print(f"[Queue] Total textures to upscale: {len(jobs)} (max_dim={args.max_dim}, pbr={args.pbr})", flush=True)

    # Group by (kind_wrap, H, W) so PyTorch batches identically-sized textures cleanly!
    buckets: Dict[Tuple[int, int, int], List[Tuple[str, str, np.ndarray, bool, int]]] = collections.defaultdict(list)
    for job in jobs:
        _, _, rgba, _, wp = job
        h, w = rgba.shape[:2]
        buckets[(wp, h, w)].append(job)

    out_zip_path = pathlib.Path(args.output_zip)
    out_zip_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_zip_path = out_zip_path.with_suffix(".zip.tmp")

    processed = 0
    written_files = 0
    pbr_written = 0

    with zipfile.ZipFile(tmp_zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as zf:
        for (wp, h, w), group in sorted(buckets.items(), key=lambda kv: kv[0][1] * kv[0][2]):
            px = h * w
            # Dynamic batch size strictly capped to < 6 GB VRAM on RTX 5070 Ti (zero WDDM shared-memory paging!)
            if args.model in ("hat-l", "dat"):
                bs = 6 if px <= 64 * 64 else (2 if px <= 128 * 96 else 1)
            else:
                bs = 24 if px <= 64 * 64 else (12 if px <= 128 * 128 else (4 if px <= 256 * 256 else 1))
            if device.type == "cuda":
                torch.cuda.empty_cache()

            for start in range(0, len(group), bs):
                chunk = group[start:start + bs]
                prep_rgbs = [bleed_alpha_rgb(j[2]) if j[3] else j[2][..., :3] for j in chunk]
                try:
                    out_tensors = run_upscale_batch(model, scale, prep_rgbs, device, use_bf16, wp, window_size)
                except torch.cuda.OutOfMemoryError:
                    torch.cuda.empty_cache()
                    out_tensors = []
                    for single_rgb in prep_rgbs:
                        out_tensors.extend(run_upscale_batch(model, scale, [single_rgb], device, use_bf16, wp, window_size))

                for (kind, zip_stem, orig_rgba, amask, _), out_t in zip(chunk, out_tensors):
                    _, _, oh, ow = out_t.shape
                    if args.max_dim > 0 and max(oh, ow) > args.max_dim:
                        ratio = args.max_dim / float(max(oh, ow))
                        nh = max(4, int(round(oh * ratio)))
                        nw = max(4, int(round(ow * ratio)))
                        out_t = F.interpolate(out_t, size=(nh, nw), mode="area")
                        oh, ow = nh, nw

                    rgb_u8 = (out_t[0].permute(1, 2, 0) * 255.0 + 0.5).clamp(0, 255).to(torch.uint8).cpu().numpy()

                    if amask:
                        # Upscale alpha cleanly without color contamination
                        a_img = Image.fromarray(orig_rgba[..., 3], mode="L").resize((ow, oh), Image.Resampling.BICUBIC)
                        a_u8 = np.asarray(a_img, dtype=np.uint8)
                        if kind == "world" and not zip_stem.startswith("textures/{"):
                            pass  # decals keep smooth alpha
                        else:
                            # Crisp cutout alpha while preserving smooth edges for linear filtering
                            a_u8 = np.clip((a_u8.astype(np.float32) - 96.0) * 4.0, 0, 255).astype(np.uint8)
                        rgba_out = np.concatenate([rgb_u8, a_u8[..., None]], axis=2)
                        zf.writestr(f"{zip_stem}.tga", encode_tga_bytes(rgba_out, has_alpha=True))
                    else:
                        zf.writestr(f"{zip_stem}.tga", encode_tga_bytes(rgb_u8, has_alpha=False))
                    written_files += 1

                    if args.pbr and kind == "world":
                        raw_name = zip_stem.split("/", 1)[1]
                        _, rough, metal, bump, is_emit = classify_material(raw_name, mat_map)
                        norm_u8, orm_u8, emit_u8 = synthesize_pbr_maps_gpu(out_t, rough, metal, bump, is_emit)
                        zf.writestr(f"{zip_stem}_norm.tga", encode_tga_bytes(norm_u8, has_alpha=False))
                        zf.writestr(f"{zip_stem}_orm.tga", encode_tga_bytes(orm_u8, has_alpha=False))
                        pbr_written += 2
                        if emit_u8 is not None:
                            zf.writestr(f"{zip_stem}_emit.tga", encode_tga_bytes(emit_u8, has_alpha=False))
                            pbr_written += 1

                    processed += 1

                if processed % 100 < bs or processed == len(jobs):
                    elapsed = time.time() - t0
                    rate = processed / max(elapsed, 0.01)
                    eta = (len(jobs) - processed) / max(rate, 0.01)
                    print(
                        f"  [{processed}/{len(jobs)}] ({100.0 * processed / max(len(jobs), 1):.1f}%) "
                        f"| {rate:.1f} tex/s | ETA {eta:.0f}s",
                        flush=True,
                    )

        manifest = {
            "format": "goldsrc_reborn_hd_pack_v1",
            "mod": mod_dir.name,
            "model": MODELS[args.model]["filename"],
            "architecture": desc.architecture.name,
            "scale": scale,
            "max_dim": args.max_dim,
            "world_textures": len(world_textures),
            "model_skins": len(mdl_textures),
            "skybox_faces": len(sky_files),
            "pbr_maps": pbr_written,
            "total_files": written_files + pbr_written,
        }
        zf.writestr("gsr_pack.json", json.dumps(manifest, indent=2))

    tmp_zip_path.replace(out_zip_path)
    total_s = time.time() - t0
    size_mb = out_zip_path.stat().st_size / (1024 * 1024)
    print(
        f"[DONE] Wrote {out_zip_path} ({size_mb:.1f} MB, {written_files} albedo + {pbr_written} PBR maps) "
        f"in {total_s:.1f}s!",
        flush=True,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
