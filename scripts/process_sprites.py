"""Slice 3x3 sprite sheets, perform clean chroma-key + despill, align frames, and emit C++ header."""
import io
import os
from collections import deque
import numpy as np
from PIL import Image

SHEETS = [
    (
        "basic",
        r"C:\Users\HP\.gemini\antigravity\brain\6f69a7a4-7b41-4b66-9b12-236c96999c07\sheet_basic_v2_1795512007097.jpg",
        [
            "sit_idle",
            "sit_blink",
            "sit_lookup",
            "walk_1",
            "walk_2",
            "walk_3",
            "walk_4",
            "run",
            "pounce",
        ],
    ),
    (
        "interact",
        r"C:\Users\HP\.gemini\antigravity\brain\6f69a7a4-7b41-4b66-9b12-236c96999c07\sheet_interact_final_1795512038210.jpg",
        [
            "pet_happy",
            "pet_purr",
            "meow",
            "eat_sniff",
            "eat_chew",
            "eat_fish",
            "groom_paw",
            "groom_face",
            "groom_proud",
        ],
    ),
    (
        "moods",
        r"C:\Users\HP\.gemini\antigravity\brain\6f69a7a4-7b41-4b66-9b12-236c96999c07\sheet_moods_v3_1795512039333.jpg",
        [
            "sleep_1",
            "sleep_2",
            "loaf",
            "stretch",
            "yawn",
            "judge",
            "scruff_1",
            "scruff_2",
            "swat",
        ],
    ),
]

OUT_SIZE = 192
PAD_BOTTOM = 10
PAD_SIDE = 12

# Per-frame target height/width scale tuning so Sixpie's body size feels consistent across poses
FRAME_HEIGHT_RATIO = {
    "sit_idle": 0.78,
    "sit_blink": 0.78,
    "sit_lookup": 0.78,
    "walk_1": 0.74,
    "walk_2": 0.70,
    "walk_3": 0.74,
    "walk_4": 0.72,
    "run": 0.62,
    "pounce": 0.74,
    "pet_happy": 0.78,
    "pet_purr": 0.78,
    "meow": 0.78,
    "eat_sniff": 0.68,
    "eat_chew": 0.68,
    "eat_fish": 0.78,
    "groom_paw": 0.78,
    "groom_face": 0.78,
    "groom_proud": 0.78,
    "sleep_1": 0.56,
    "sleep_2": 0.57,
    "loaf": 0.62,
    "stretch": 0.74,
    "yawn": 0.78,
    "judge": 0.72,
    "scruff_1": 0.84,
    "scruff_2": 0.84,
    "swat": 0.84,
    "type_idle": 0.82,
    "type_left": 0.82,
    "type_right": 0.82,
    "type_both": 0.82,
}

TYPING_SHEET = (
    r"C:\Users\HP\.gemini\antigravity\brain\6f69a7a4-7b41-4b66-9b12-236c96999c07\sixpie_keyboard_2x2_fixed_1795587328814.jpg",
    ["type_idle", "type_left", "type_right", "type_both"],
)


def chroma_key_green(img_rgb: Image.Image) -> Image.Image:
    """Remove #00FF00 background smoothly with despill and border-connected flood check."""
    arr = np.asarray(img_rgb, dtype=np.float32)
    r, g, b = arr[:, :, 0], arr[:, :, 1], arr[:, :, 2]

    max_rb = np.maximum(r, b)
    g_excess = g - max_rb

    # Smooth alpha ramp on green excess
    # Pure green bg has g_excess ~ 200-255; dark outlines / anti-aliased edges ~ 15-80
    low_t = 18.0
    high_t = 72.0
    alpha = 1.0 - np.clip((g_excess - low_t) / (high_t - low_t), 0.0, 1.0)

    # Also protect any pixel connected only internally? No green exists in cat,
    # but ensure very bright saturated green is definitely 0
    bg_mask = (g_excess > 60.0) & (g > 120.0)
    alpha[bg_mask] = 0.0

    # Despill: remove green tint on semi-transparent & outline edge pixels
    spill = np.maximum(0.0, g - max_rb)
    # Stronger despill where alpha < 1 or g_excess > 5
    despill_mask = g_excess > 4.0
    new_g = g.copy()
    new_g[despill_mask] = np.minimum(g[despill_mask], max_rb[despill_mask] + 2.0)

    # Slight darkening correction on very low alpha edge pixels to avoid bright halo
    new_r = r.copy()
    new_b = b.copy()

    # Clean tiny alpha noise
    alpha[alpha < 0.06] = 0.0

    rgba = np.zeros((arr.shape[0], arr.shape[1], 4), dtype=np.uint8)
    rgba[:, :, 0] = np.clip(new_r, 0, 255).astype(np.uint8)
    rgba[:, :, 1] = np.clip(new_g, 0, 255).astype(np.uint8)
    rgba[:, :, 2] = np.clip(new_b, 0, 255).astype(np.uint8)
    rgba[:, :, 3] = np.clip(alpha * 255.0, 0, 255).astype(np.uint8)

    # Remove tiny isolated specks (< 25 px) via fast BFS on binary mask
    mask = rgba[:, :, 3] > 20
    h, w = mask.shape
    visited = np.zeros((h, w), dtype=bool)
    for y in range(h):
        for x in range(w):
            if mask[y, x] and not visited[y, x]:
                comp = []
                q = deque([(y, x)])
                visited[y, x] = True
                while q:
                    cy, cx = q.popleft()
                    comp.append((cy, cx))
                    for ny, nx in ((cy - 1, cx), (cy + 1, cx), (cy, cx - 1), (cy, cx + 1)):
                        if 0 <= ny < h and 0 <= nx < w and mask[ny, nx] and not visited[ny, nx]:
                            visited[ny, nx] = True
                            q.append((ny, nx))
                if len(comp) < 30:
                    for cy, cx in comp:
                        rgba[cy, cx, 3] = 0

    return Image.fromarray(rgba, mode="RGBA")


def normalize_frame(rgba: Image.Image, name: str) -> Image.Image:
    bbox = rgba.getbbox()
    if not bbox:
        return Image.new("RGBA", (OUT_SIZE, OUT_SIZE), (0, 0, 0, 0))
    cropped = rgba.crop(bbox)
    cw, ch = cropped.size

    target_h = int((OUT_SIZE - PAD_BOTTOM - 8) * FRAME_HEIGHT_RATIO.get(name, 0.76))
    max_w = OUT_SIZE - 2 * PAD_SIDE
    scale = min(target_h / ch, max_w / cw)
    nw = max(1, int(round(cw * scale)))
    nh = max(1, int(round(ch * scale)))

    resized = cropped.resize((nw, nh), Image.Resampling.LANCZOS)
    canvas = Image.new("RGBA", (OUT_SIZE, OUT_SIZE), (0, 0, 0, 0))

    ox = (OUT_SIZE - nw) // 2
    if name.startswith("scruff_"):
        # Anchor near top for dangling by scruff
        oy = 12
    else:
        # Anchor paws/belly to consistent ground line
        oy = OUT_SIZE - PAD_BOTTOM - nh

    canvas.paste(resized, (ox, oy), resized)
    return canvas


def make_checkerboard(w, h, cell=12):
    arr = np.zeros((h, w, 3), dtype=np.uint8)
    for y in range(h):
        for x in range(w):
            c = 215 if ((x // cell) + (y // cell)) % 2 == 0 else 175
            arr[y, x] = (c, c, c)
    return Image.fromarray(arr, mode="RGB")


def extract_9_sprites(sheet_rgba: Image.Image):
    """Segment the 9 cat sprites by connected components so tall tails never clip or bleed."""
    arr = np.asarray(sheet_rgba)
    h, w, _ = arr.shape
    mask = arr[:, :, 3] > 18
    visited = np.zeros((h, w), dtype=bool)

    # Downsample 2x for super-fast connected components, then map bboxes back
    mh, mw = h // 2, w // 2
    smask = mask[: mh * 2 : 2, : mw * 2 : 2] | mask[1 : mh * 2 : 2, 1 : mw * 2 : 2]
    svis = np.zeros((mh, mw), dtype=bool)
    comps = []  # (area, miny, maxy, minx, maxx, pixels_list)

    for y in range(mh):
        for x in range(mw):
            if smask[y, x] and not svis[y, x]:
                q = deque([(y, x)])
                svis[y, x] = True
                miny = maxy = y
                minx = maxx = x
                pts = []
                while q:
                    cy, cx = q.popleft()
                    pts.append((cy, cx))
                    if cy < miny: miny = cy
                    if cy > maxy: maxy = cy
                    if cx < minx: minx = cx
                    if cx > maxx: maxx = cx
                    for ny, nx in ((cy - 1, cx), (cy + 1, cx), (cy, cx - 1), (cy, cx + 1)):
                        if 0 <= ny < mh and 0 <= nx < mw and smask[ny, nx] and not svis[ny, nx]:
                            svis[ny, nx] = True
                            q.append((ny, nx))
                comps.append((len(pts), miny, maxy, minx, maxx, pts))

    # Top 9 largest components are the 9 cats
    comps.sort(key=lambda c: c[0], reverse=True)
    main9 = comps[:9]
    extras = [c for c in comps[9:] if c[0] >= 8]

    # Sort main9 into 3 rows of 3 by centroid y then centroid x
    def centroid(c):
        return ((c[1] + c[2]) * 0.5, (c[3] + c[4]) * 0.5)

    main9.sort(key=lambda c: centroid(c)[0])
    ordered = []
    for row_idx in range(3):
        row = main9[row_idx * 3 : (row_idx + 1) * 3]
        row.sort(key=lambda c: centroid(c)[1])
        ordered.extend(row)

    # Assign each extra small component (e.g. treat or ear-twitch marks) to closest main cat if nearby
    cat_masks = [np.zeros((mh, mw), dtype=bool) for _ in range(9)]
    for i, c in enumerate(ordered):
        for py, px in c[5]:
            cat_masks[i][py, px] = True

    for ex in extras:
        ey, exx = centroid(ex)
        best_i = -1
        best_d = 1e9
        for i, c in enumerate(ordered):
            # Distance to main component bbox
            dy = max(0.0, c[1] - ey, ey - c[2])
            dx = max(0.0, c[3] - exx, exx - c[4])
            d = (dx * dx + dy * dy) ** 0.5
            if d < best_d:
                best_d = d
                best_i = i
        if best_i >= 0 and best_d < 22.0:
            for py, px in ex[5]:
                cat_masks[best_i][py, px] = True

    # Extract each sprite cleanly using its own dilated mask
    out_sprites = []
    for i in range(9):
        sm = cat_masks[i]
        # Dilate 1px in half-res (2px full-res) to keep soft anti-aliased fringe
        dil = sm.copy()
        dil[1:, :] |= sm[:-1, :]
        dil[:-1, :] |= sm[1:, :]
        dil[:, 1:] |= sm[:, :-1]
        dil[:, :-1] |= sm[:, 1:]
        full_mask = np.zeros((h, w), dtype=bool)
        full_mask[: mh * 2 : 2, : mw * 2 : 2] = dil
        full_mask[1 : mh * 2 : 2, : mw * 2 : 2] = dil
        full_mask[: mh * 2 : 2, 1 : mw * 2 : 2] = dil
        full_mask[1 : mh * 2 : 2, 1 : mw * 2 : 2] = dil

        ys, xs = np.where(full_mask)
        y0, y1 = max(0, int(ys.min()) - 2), min(h, int(ys.max()) + 3)
        x0, x1 = max(0, int(xs.min()) - 2), min(w, int(xs.max()) + 3)
        crop = arr[y0:y1, x0:x1].copy()
        crop[~full_mask[y0:y1, x0:x1], 3] = 0
        out_sprites.append(Image.fromarray(crop, mode="RGBA"))

    return out_sprites


def main():
    out_dir = r"g:\sixpie\assets_processed"
    os.makedirs(out_dir, exist_ok=True)

    frames = []  # list of (name, png_bytes, pil_img)

    for sheet_name, path, names in SHEETS:
        img = Image.open(path).convert("RGB")
        sheet_rgba = chroma_key_green(img)
        sprites = extract_9_sprites(sheet_rgba)
        for idx, (name, keyed) in enumerate(zip(names, sprites)):
            norm = normalize_frame(keyed, name)

            # Save individual PNG
            png_path = os.path.join(out_dir, f"{len(frames):02d}_{name}.png")
            buf = io.BytesIO()
            norm.save(buf, format="PNG", optimize=True)
            png_bytes = buf.getvalue()
            with open(png_path, "wb") as f:
                f.write(png_bytes)

            frames.append((name, png_bytes, norm))

    # Process 2x2 typing sheet with a shared union bbox so the keyboard stays pixel-locked!
    tpath, tnames = TYPING_SHEET
    timg = Image.open(tpath).convert("RGB")
    tw, th = timg.size
    qw, qh = tw // 2, th // 2
    tquads = []
    ux0, uy0, ux1, uy1 = qw, qh, 0, 0
    for idx in range(4):
        r, c = idx // 2, idx % 2
        cell = timg.crop((c * qw, r * qh, (c + 1) * qw, (r + 1) * qh))
        keyed = chroma_key_green(cell)
        bb = keyed.getbbox()
        if bb:
            ux0 = min(ux0, bb[0])
            uy0 = min(uy0, bb[1])
            ux1 = max(ux1, bb[2])
            uy1 = max(uy1, bb[3])
        tquads.append(keyed)

    ucw, uch = ux1 - ux0, uy1 - uy0
    target_h = int((OUT_SIZE - PAD_BOTTOM - 8) * 0.82)
    max_w = OUT_SIZE - 2 * PAD_SIDE
    tscale = min(target_h / uch, max_w / ucw)
    tnw = max(1, int(round(ucw * tscale)))
    tnh = max(1, int(round(uch * tscale)))
    tox = (OUT_SIZE - tnw) // 2
    toy = OUT_SIZE - PAD_BOTTOM - tnh

    for name, keyed in zip(tnames, tquads):
        cropped = keyed.crop((ux0, uy0, ux1, uy1))
        resized = cropped.resize((tnw, tnh), Image.Resampling.LANCZOS)
        norm = Image.new("RGBA", (OUT_SIZE, OUT_SIZE), (0, 0, 0, 0))
        norm.paste(resized, (tox, toy), resized)

        png_path = os.path.join(out_dir, f"{len(frames):02d}_{name}.png")
        buf = io.BytesIO()
        norm.save(buf, format="PNG", optimize=True)
        png_bytes = buf.getvalue()
        with open(png_path, "wb") as f:
            f.write(png_bytes)
        frames.append((name, png_bytes, norm))

    # Build visual preview contact sheet (9 cols x 4 rows) on checkerboard
    cols = 9
    rows = (len(frames) + cols - 1) // cols
    pw, ph = cols * OUT_SIZE, rows * OUT_SIZE
    preview = make_checkerboard(pw, ph)
    for idx, (name, _, im) in enumerate(frames):
        r = idx // cols
        c = idx % cols
        preview.paste(im, (c * OUT_SIZE, r * OUT_SIZE), im)
    preview_path = os.path.join(out_dir, "preview_all.png")
    preview.save(preview_path)

    # Emit C++ header with embedded PNGs
    hdr_path = r"g:\sixpie\src\sprites_data.h"
    os.makedirs(os.path.dirname(hdr_path), exist_ok=True)
    total_bytes = 0
    with open(hdr_path, "w", encoding="utf-8") as f:
        f.write("#pragma once\n#include <cstdint>\n#include <cstddef>\n\n")
        f.write(f"static constexpr int SPRITE_SIZE = {OUT_SIZE};\n\n")
        f.write("enum SpriteId {\n")
        for idx, (name, _, _) in enumerate(frames):
            f.write(f"    SPR_{name.upper()} = {idx},\n")
        f.write(f"    SPR_COUNT = {len(frames)}\n")
        f.write("};\n\n")

        for name, data, _ in frames:
            total_bytes += len(data)
            f.write(f"static const uint8_t SPR_PNG_{name.upper()}[] = {{\n")
            for i in range(0, len(data), 16):
                chunk = ", ".join(f"0x{b:02x}" for b in data[i : i + 16])
                f.write(f"    {chunk},\n")
            f.write("};\n\n")

        f.write("struct EmbeddedSprite { const uint8_t* data; size_t len; };\n")
        f.write("static const EmbeddedSprite EMBEDDED_SPRITES[SPR_COUNT] = {\n")
        for name, data, _ in frames:
            f.write(f"    {{ SPR_PNG_{name.upper()}, {len(data)} }},\n")
        f.write("};\n")

    print(f"Processed {len(frames)} frames, total embedded PNG size = {total_bytes / 1024:.1f} KB")
    print(f"Preview saved to {preview_path}")
    print(f"Header saved to {hdr_path}")


if __name__ == "__main__":
    main()
