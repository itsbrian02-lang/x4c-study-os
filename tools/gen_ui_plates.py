#!/usr/bin/env python3
"""Generate 4x-supersampled 1-bit woodcut engraving plates for X4C / BOOKWORM OS:
  - home_book.bin   (152x224, 19 B/row = 4,256 B) — engraved 3D hardcover chassis for HomeActivity
  - shelf_book.bin  (208x304, 26 B/row = 7,904 B) — native high-res 3D hardcover chassis for ReadShelf
  - shelf_wood.bin  (480x80,  60 B/row = 4,800 B) — carved oak wooden bookshelf plank & scroll corbels

Outputs MSB-first 1bpp raw .bin files matching home_leaf.bin polarity convention:
  - dist/sd_assets/screensavers/<name>.bin        (Night Ink: 1 = white ink, 0 = black bg)
  - dist/sd_assets/screensavers/light/<name>.bin  (Paper Classic: 0 = black ink, 1 = white bg)

Also prints exact inner front-board jacket quad ratios (u0,u1,v0,v1) and pixel coordinates
so C++ projects real EPUB cover BMPs straight onto the flat recessed board with zero drift!
"""
from __future__ import annotations

import math
from pathlib import Path
from PIL import Image, ImageDraw

REPO = Path(__file__).resolve().parent.parent
DARK_DIR = REPO / "dist/sd_assets/screensavers"
LIGHT_DIR = DARK_DIR / "light"
PREVIEW_DIR = Path(r"C:\Users\brian\.gemini\antigravity\brain\e22b002d-0bc5-4d15-9c0a-c3d9788d98a6\scratch")

SS = 4  # 4x supersampling for crisp woodcut engraving contours!


def pack_1bpp_from_light(img_l: Image.Image, dark_mode: bool) -> bytes:
    """Packs grayscale Image ('L', 0=black ink on 255=white paper) into MSB-first 1bpp bytes.
    Paper Classic (dark_mode=False): 1 = white paper, 0 = black ink.
    Night Ink (dark_mode=True):      1 = white ink,   0 = black paper (exact mirror of home_leaf.bin).
    """
    w, h = img_l.size
    assert w % 8 == 0, f"Width {w} must be multiple of 8"
    rb = w // 8
    px = img_l.load()
    out = bytearray(rb * h)
    for y in range(h):
        row_off = y * rb
        for x in range(w):
            # Threshold at 128 for crisp pure 1-bit engraving lines
            is_ink = px[x, y] < 128
            if dark_mode:
                bit = 1 if is_ink else 0
            else:
                bit = 0 if is_ink else 1
            if bit:
                out[row_off + (x >> 3)] |= 1 << (7 - (x & 7))
    return bytes(out)


def bayer_dither_gray_to_1bit(img_l: Image.Image) -> Image.Image:
    """Crisp 4x4 Bayer ordered dither tuned for woodcut engravings on 1-bit e-ink."""
    m = (
        (0, 8, 2, 10),
        (12, 4, 14, 6),
        (3, 11, 1, 9),
        (15, 7, 13, 5),
    )
    w, h = img_l.size
    src = img_l.load()
    dst = Image.new("L", (w, h), 255)
    dp = dst.load()
    for y in range(h):
        mrow = m[y & 3]
        for x in range(w):
            v = src[x, y]
            # Snap pure whites and pure blacks hard so borders stay razor-sharp
            if v >= 242:
                dp[x, y] = 255
            elif v <= 28:
                dp[x, y] = 0
            else:
                thr = (mrow[x & 3] + 0.5) * (255.0 / 16.0)
                dp[x, y] = 255 if v > thr else 0
    return dst


def lerp(a: float, b: float, t: float) -> float:
    return a + (b - a) * t


def render_engraved_3d_book(w: int, h: int, pad_x: float = 0.04, top_y: float = 0.03) -> tuple[Image.Image, dict]:
    """Renders a crisp 3D 3/4-perspective antique leather-bound hardcover book chassis
    at 4x supersampling (white paper background, dark black ink engraving).
    Leaves the recessed front cover face PURE SOLID WHITE inside a dark leather lip
    so real EPUB cover BMPs or fallback medallions fit seamlessly.
    """
    W, H = w * SS, h * SS
    img = Image.new("L", (W, H), 255)
    d = ImageDraw.Draw(img)

    # Exact clean 3/4 standing monograph proportions (normalized inside w x h)
    # Left spine curves gently back-left; top fanned pages sit recessed inside boards;
    # right fore-edge tapers gracefully back for real perspective!
    bl_x = w * (pad_x + 0.01) * SS
    bl_y = h * (top_y + 0.075) * SS
    hl_x = w * (pad_x + 0.195) * SS
    hl_y = h * (top_y + 0.135) * SS
    fr_x = w * (1.0 - pad_x - 0.01) * SS
    fr_y = h * (top_y + 0.078) * SS
    br_x = w * (1.0 - pad_x - 0.17) * SS
    br_y = h * (top_y + 0.015) * SS

    front_h = h * 0.72 * SS
    sp_bl = (bl_x, bl_y + front_h * 0.96)
    sp_bh = (hl_x, hl_y + front_h)
    fr_br = (fr_x, fr_y + front_h * 0.945)

    # Inner recessed cover jacket quad coordinates (1x integer pixels!)
    def fpt_ss(u: float, v: float):
        tx = lerp(hl_x, fr_x, u)
        ty = lerp(hl_y, fr_y, u)
        bx = lerp(sp_bh[0], fr_br[0], u)
        by = lerp(sp_bh[1], fr_br[1], u)
        return (lerp(tx, bx, v), lerp(ty, by, v))

    # 1. Grounded ambient occlusion + soft crosshatched cast shadow receding back-right
    sh_pts = [
        (sp_bl[0] - 2 * SS, sp_bl[1] + 2 * SS),
        (sp_bh[0] + 1 * SS, sp_bh[1] + 7 * SS),
        (fr_br[0] + 9 * SS, fr_br[1] + 4 * SS),
        (fr_br[0] - 6 * SS, fr_br[1] - 4 * SS),
    ]
    d.polygon(sh_pts, fill=215)
    # Crisp woodcut diagonal cast shadow hatching
    sx0, sx1 = int(sp_bl[0]), int(fr_br[0] + 9 * SS)
    sy0, sy1 = int(min(p[1] for p in sh_pts)), int(max(p[1] for p in sh_pts))
    sh_mask = Image.new("L", (W, H), 0)
    ImageDraw.Draw(sh_mask).polygon(sh_pts, fill=255)
    sm = sh_mask.load()
    im_px = img.load()
    for y in range(max(0, sy0), min(H, sy1)):
        for x in range(max(0, sx0), min(W, sx1)):
            if sm[x, y]:
                # Denser near the book bottom edge, lighter trailing out
                dist = (x - sp_bh[0]) / max(1.0, (fr_br[0] - sp_bh[0]))
                if ((x + y) % (int(6 + max(0, dist) * 5))) < 2:
                    im_px[x, y] = 35
                elif ((x - y) % 14) < 1 and dist < 0.7:
                    im_px[x, y] = 75

    # Tight dark ambient occlusion line under the standing boards
    d.line([sp_bl, sp_bh], fill=0, width=int(2.6 * SS))
    d.line([sp_bh, fr_br], fill=0, width=int(2.6 * SS))

    # 2. Recessed TOP fanned paper page block framed by back & front board overhang lips
    # Back board outer top thickness
    back_lip_y = 3.2 * SS
    d.polygon([(bl_x, bl_y - back_lip_y), (br_x, br_y - back_lip_y),
               (fr_x, fr_y - back_lip_y), (hl_x, hl_y - back_lip_y),
               (hl_x, hl_y), (bl_x, bl_y)], fill=28)
    page_quad = [(bl_x + 2 * SS, bl_y), (br_x, br_y + 1 * SS),
                 (fr_x - 3 * SS, fr_y), (hl_x, hl_y - 1 * SS)]
    d.polygon(page_quad, fill=255, outline=0)
    # Razor-sharp parallel paper-leaf lines converging cleanly across top block (zero gray speckling)
    for k in range(1, 7):
        t = k / 7.0
        p0 = (lerp(hl_x, bl_x + 2 * SS, t), lerp(hl_y - 1 * SS, bl_y, t))
        p1 = (lerp(fr_x - 3 * SS, br_x, t), lerp(fr_y, br_y + 1 * SS, t))
        d.line([p0, p1], fill=0, width=max(1, int(0.85 * SS)))
    # Back board upper rim line & right lip
    d.line([(bl_x, bl_y - back_lip_y), (br_x, br_y - back_lip_y), (fr_x, fr_y - back_lip_y)], fill=0, width=2 * SS)
    # Right thin page-block edge shadow under overhang
    d.line([(br_x, br_y + 1 * SS), (fr_x - 3 * SS, fr_y)], fill=0, width=int(1.6 * SS))
    # Subtle woven headband sitting right at the top of the spine arch
    hb_pts = [
        (lerp(bl_x, hl_x, 0.16), lerp(bl_y, hl_y, 0.16) - 2 * SS),
        (lerp(bl_x, hl_x, 0.86), lerp(bl_y, hl_y, 0.86) - 2 * SS),
        (lerp(bl_x, hl_x, 0.86), lerp(bl_y, hl_y, 0.86) + 2 * SS),
        (lerp(bl_x, hl_x, 0.16), lerp(bl_y, hl_y, 0.16) + 2 * SS),
    ]
    d.polygon(hb_pts, fill=20, outline=0)
    for k in range(1, 5):
        u = 0.16 + (0.70 * k) / 5.0
        hx = lerp(bl_x, hl_x, u)
        hy = lerp(bl_y, hl_y, u)
        d.line([(hx, hy - 1.5 * SS), (hx, hy + 1.5 * SS)], fill=235, width=SS)

    # 3. Sculpted rounded leather SPINE with cylindrical woodcut engraving hatching & 5 raised cords
    spine_quad = [(bl_x, bl_y), (hl_x, hl_y), sp_bh, sp_bl]
    # Slightly bowed left contour (rounded spine cylinder!)
    curve_segs = 16
    spine_poly = []
    for i in range(curve_segs + 1):
        t = i / curve_segs
        bow = math.sin(t * math.pi) * 0.0  # crisp vertical spine sides
        spine_poly.append((lerp(bl_x, sp_bl[0], t) - bow, lerp(bl_y, sp_bl[1], t)))
    spine_poly.extend([sp_bh, (hl_x, hl_y)])
    d.polygon(spine_poly, fill=24)

    # Cylindrical engraving shading across spine (bright specular sheen at u=0.22..0.44)
    sp_steps = 90
    for i in range(sp_steps):
        u = i / sp_steps
        # Rounded cylinder brightness profile
        lum = int(18 + 135 * math.exp(-((u - 0.30) / 0.19) ** 2))
        x0 = lerp(bl_x, hl_x, u)
        y0 = lerp(bl_y, hl_y, u)
        x1 = lerp(sp_bl[0], sp_bh[0], u)
        y1 = lerp(sp_bl[1], sp_bh[1], u)
        d.line([(x0, y0), (x1, y1)], fill=lum, width=max(1, int(0.8 * SS)))

    # 5 raised horizontal sewn cords with gilt upper highlight + lower shadow + diamond rosettes
    for k in range(1, 6):
        t = k / 6.0
        c_l = (lerp(bl_x, sp_bl[0], t), lerp(bl_y, sp_bl[1], t))
        c_r = (lerp(hl_x, sp_bh[0], t), lerp(hl_y, sp_bh[1], t))
        # Upper bright ridge
        d.line([(c_l[0] + SS, c_l[1] - 2.6 * SS), (c_r[0] - SS, c_r[1] - 2.6 * SS)], fill=235, width=int(1.2 * SS))
        # Dark raised leather cord body
        d.line([(c_l[0] + SS, c_l[1] - 0.6 * SS), (c_r[0] - SS, c_r[1] - 0.6 * SS)], fill=0, width=int(2.6 * SS))
        # Lower highlight lip
        d.line([(c_l[0] + SS, c_l[1] + 2.0 * SS), (c_r[0] - SS, c_r[1] + 2.0 * SS)], fill=200, width=int(1.1 * SS))
        # Diamond blind-tooled rosette centered between cords
        if k < 5:
            dt = (k + 0.5) / 6.0
            rx = lerp(lerp(bl_x, hl_x, 0.5), lerp(sp_bl[0], sp_bh[0], 0.5), dt)
            ry = lerp(lerp(bl_y, hl_y, 0.5), lerp(sp_bl[1], sp_bh[1], 0.5), dt)
            rr = 3.2 * SS
            d.polygon([(rx, ry - rr), (rx + rr * 0.85, ry), (rx, ry + rr), (rx - rr * 0.85, ry)],
                      outline=240, fill=10)
            d.ellipse([rx - 1.1 * SS, ry - 1.1 * SS, rx + 1.1 * SS, ry + 1.1 * SS], fill=240)

    # Outer crisp spine contours
    d.line([(bl_x, bl_y), sp_bl, sp_bh, (hl_x, hl_y)], fill=0, width=int(2.2 * SS))
    d.line([(bl_x, bl_y), (hl_x, hl_y)], fill=0, width=int(2.2 * SS))

    # 4. Angled FRONT BOARD — rich dark leather frame with raised hinge crease & corner brass ticks
    front_quad = [(hl_x, hl_y), (fr_x, fr_y), fr_br, sp_bh]
    d.polygon(front_quad, fill=14, outline=0)

    # French-joint hinge groove right beside the spine (bright specular + dark crease)
    for u, shade, wid in ((0.018, 225, 1.0), (0.032, 0, 1.4), (0.044, 180, 0.9)):
        d.line([fpt_ss(u, 0.015), fpt_ss(u, 0.985)], fill=shade, width=max(1, int(wid * SS)))

    # Outer subtle gilt rule line framing the front cover lip
    g_u0, g_u1, g_v0, g_v1 = 0.064, 0.962, 0.028, 0.972
    g_quad = [fpt_ss(g_u0, g_v0), fpt_ss(g_u1, g_v0), fpt_ss(g_u1, g_v1), fpt_ss(g_u0, g_v1)]
    d.line(g_quad + [g_quad[0]], fill=235, width=max(1, int(0.9 * SS)))

    # PURE SOLID BLANK WHITE recessed front cover panel (exact target for real EPUB covers!)
    u0, u1, v0, v1 = 0.080, 0.946, 0.040, 0.960
    cov_quad_ss = [fpt_ss(u0, v0), fpt_ss(u1, v0), fpt_ss(u1, v1), fpt_ss(u0, v1)]
    d.polygon(cov_quad_ss, fill=255)
    # Razor-sharp inner bevel around the blank cover face
    d.line(cov_quad_ss + [cov_quad_ss[0]], fill=0, width=max(1, int(1.4 * SS)))

    # Thick outer front-board bevel contours
    d.line(front_quad + [front_quad[0]], fill=0, width=int(2.2 * SS))

    # 5. Hanging V-notched woven silk bookmark ribbon emerging from inside bottom board lip
    rb_c = fpt_ss(0.28, 1.0)
    rw = 5.4 * SS
    rh = 15.0 * SS
    notch = 5.2 * SS
    rib_pts = [
        (rb_c[0] - rw, rb_c[1] - 1 * SS),
        (rb_c[0] + rw, rb_c[1] - 1 * SS),
        (rb_c[0] + rw, rb_c[1] + rh),
        (rb_c[0], rb_c[1] + rh - notch),
        (rb_c[0] - rw, rb_c[1] + rh),
    ]
    d.polygon(rib_pts, fill=18, outline=0)
    # Stitched inner edges on ribbon
    d.line([(rb_c[0] - rw + 1.6 * SS, rb_c[1] + 1 * SS), (rb_c[0] - rw + 1.6 * SS, rb_c[1] + rh - 2.6 * SS)],
           fill=235, width=max(1, int(0.8 * SS)))
    d.line([(rb_c[0] + rw - 1.6 * SS, rb_c[1] + 1 * SS), (rb_c[0] + rw - 1.6 * SS, rb_c[1] + rh - 2.6 * SS)],
           fill=235, width=max(1, int(0.8 * SS)))

    # Downsample to exact target resolution & apply crisp e-ink Bayer dither
    small = img.resize((w, h), Image.Resampling.LANCZOS)
    dithered = bayer_dither_gray_to_1bit(small)

    # Return EXACT 1x integer corner coordinates of the blank white front cover jacket!
    quad_1x = [(int(round(px / SS)), int(round(py / SS))) for px, py in cov_quad_ss]
    # Force the interior of quad_1x to pure solid white after dithering so zero stray edge noise appears!
    qd = ImageDraw.Draw(dithered)
    qd.polygon(quad_1x, fill=255)
    meta = {"w": w, "h": h, "quad": quad_1x}
    return dithered, meta


def render_engraved_wooden_shelf(w: int = 480, h: int = 80) -> Image.Image:
    """Renders a carved antique oak wooden bookshelf plank & symmetrical scrolled corbels
    at 4x supersampling (white background above/below so reactive 3D books sit flat on the wood).
    """
    W, H = w * SS, h * SS
    img = Image.new("L", (W, H), 255)
    d = ImageDraw.Draw(img)

    # Plank bounds (leaves 18px symmetric side margins: x=18..462)
    pl_l = 18 * SS
    pl_r = (w - 18) * SS
    top_back_y = 4 * SS
    top_front_y = 18 * SS
    face_bot_y = 40 * SS
    inset_top = 12 * SS

    # 1. Foreshortened flat TOP LEDGE plane (light wood with gentle perspective grain)
    top_poly = [(pl_l + inset_top, top_back_y), (pl_r - inset_top, top_back_y),
                (pl_r, top_front_y), (pl_l, top_front_y)]
    d.polygon(top_poly, fill=244, outline=0)
    # Subtle woodgrain streaks across top surface
    for k in range(1, 5):
        t = k / 5.0
        yy = lerp(top_back_y, top_front_y, t)
        xl = lerp(pl_l + inset_top, pl_l, t) + 8 * SS
        xr = lerp(pl_r - inset_top, pl_r, t) - 8 * SS
        pts = []
        for s in range(0, 32):
            u = s / 31.0
            pts.append((lerp(xl, xr, u), yy + math.sin(u * math.pi * 5.0 + k * 1.4) * 0.9 * SS))
        d.line(pts, fill=145, width=max(1, int(0.8 * SS)))
    d.line(top_poly + [top_poly[0]], fill=0, width=int(1.8 * SS))

    # 2. Carved OAK FRONT FACE slab with crisp engraved wavy woodgrain around 2 organic wood knots
    d.rectangle([pl_l, top_front_y, pl_r, face_bot_y], fill=252)
    # Crisp upper highlight bevel & subtle darker lower chamfer shadow
    d.line([(pl_l + 2 * SS, top_front_y + 2.2 * SS), (pl_r - 2 * SS, top_front_y + 2.2 * SS)], fill=0, width=SS)
    d.rectangle([pl_l, face_bot_y - 3.2 * SS, pl_r, face_bot_y], fill=28)

    knots = [((pl_l + (pl_r - pl_l) * 0.27), (top_front_y + face_bot_y) * 0.48, 14 * SS, 4.2 * SS),
             ((pl_l + (pl_r - pl_l) * 0.74), (top_front_y + face_bot_y) * 0.52, 16 * SS, 4.6 * SS)]

    # Pure engraved woodcut grain fibers (alternating full and broken dashes, crisp black on white)
    for row_i in range(1, 8):
        base_y = lerp(top_front_y + 3.4 * SS, face_bot_y - 4.0 * SS, row_i / 8.0)
        pts = []
        for s in range(140):
            xx = lerp(pl_l + 2 * SS, pl_r - 2 * SS, s / 139.0)
            yy = base_y + math.sin(s * 0.11 + row_i * 0.9) * 0.95 * SS
            for kx, ky, krx, kry in knots:
                dx = (xx - kx) / krx
                dy = (yy - ky) / kry
                dist2 = dx * dx + dy * dy
                if dist2 < 4.5:
                    push = math.exp(-dist2 * 0.65) * (kry * 1.35)
                    yy += push if (base_y >= ky) else -push
            yy = max(top_front_y + 2.8 * SS, min(face_bot_y - 3.6 * SS, yy))
            pts.append((xx, yy))
        if row_i % 2 == 0:
            d.line(pts, fill=0, width=max(1, int(0.85 * SS)))
        else:
            for seg_s in range(0, len(pts) - 10, 18):
                d.line(pts[seg_s : seg_s + 12], fill=0, width=max(1, int(0.8 * SS)))

    # Draw the two concentric wood knots cleanly
    for kx, ky, krx, kry in knots:
        for ring in (1.0, 0.66, 0.34):
            d.ellipse([kx - krx * ring, ky - kry * ring, kx + krx * ring, ky + kry * ring],
                      outline=10 if ring > 0.4 else 0, width=max(1, int(1.0 * SS)))
        d.ellipse([kx - 1.6 * SS, ky - 1.1 * SS, kx + 1.6 * SS, ky + 1.1 * SS], fill=0)

    # Tiny antique corner pin/nail dots
    for nx in (pl_l + 10 * SS, pl_r - 10 * SS):
        for ny in (top_front_y + 7 * SS, face_bot_y - 7 * SS):
            d.ellipse([nx - 1.6 * SS, ny - 1.6 * SS, nx + 1.6 * SS, ny + 1.6 * SS], fill=0)

    # Crisp dark bevel border around front face
    d.rectangle([pl_l, top_front_y, pl_r, face_bot_y], outline=0, width=int(2.2 * SS))

    # 3. Underside plank drop shadow strip
    d.rectangle([pl_l + 4 * SS, face_bot_y + 1, pl_r - 4 * SS, face_bot_y + 4.5 * SS], fill=32)

    # 4. Two symmetrical carved antique scrolled WOODEN CORBEL BRACKETS
    def draw_corbel(anchor_x: float, mirrored: bool):
        sgn = -1.0 if mirrored else 1.0
        top_cy = face_bot_y + 1
        bot_cy = (h - 3) * SS
        corb_w = 34 * SS
        # Curved S-scroll bracket silhouette
        poly = [(anchor_x, top_cy),
                (anchor_x + sgn * corb_w, top_cy),
                (anchor_x + sgn * corb_w, top_cy + 8 * SS)]
        steps = 18
        for i in range(steps + 1):
            t = i / steps
            # Concave antique scroll curve tapering down to wall edge
            w_t = corb_w * ((1.0 - t) ** 1.45) + 5 * SS * (1.0 - t) + 3 * SS * math.sin(t * math.pi * 2.0) * (1.0 - t) * 0.45
            poly.append((anchor_x + sgn * w_t, lerp(top_cy + 8 * SS, bot_cy, t)))
        poly.append((anchor_x, bot_cy))
        d.polygon(poly, fill=36, outline=0)

        # Carved fluted shading lines inside bracket
        for k in (0.35, 0.62):
            f_pts = []
            for i in range(steps + 1):
                t = i / steps
                w_t = (corb_w * ((1.0 - t) ** 1.45) + 5 * SS * (1.0 - t)) * k
                f_pts.append((anchor_x + sgn * w_t, lerp(top_cy + 6 * SS, bot_cy - 3 * SS, t)))
            d.line(f_pts, fill=210, width=max(1, int(0.9 * SS)))

        # Crisp upper scroll volute spiral circle
        vx = anchor_x + sgn * 18 * SS
        vy = top_cy + 11 * SS
        vr = 6.2 * SS
        d.ellipse([vx - vr, vy - vr, vx + vr, vy + vr], outline=240, fill=20, width=max(1, int(1.1 * SS)))
        d.ellipse([vx - vr * 0.45, vy - vr * 0.45, vx + vr * 0.45, vy + vr * 0.45], outline=240, width=max(1, int(0.9 * SS)))
        d.line(poly + [poly[0]], fill=0, width=int(1.8 * SS))

    draw_corbel(pl_l + 22 * SS, mirrored=False)
    draw_corbel(pl_r - 22 * SS, mirrored=True)

    small = img.resize((w, h), Image.Resampling.LANCZOS)
    return bayer_dither_gray_to_1bit(small)


def main():
    DARK_DIR.mkdir(parents=True, exist_ok=True)
    LIGHT_DIR.mkdir(parents=True, exist_ok=True)
    PREVIEW_DIR.mkdir(parents=True, exist_ok=True)

    for name, w, h in (("home_book", 152, 224), ("shelf_book", 208, 304)):
        light_img, meta = render_engraved_3d_book(w, h)
        light_bin = pack_1bpp_from_light(light_img, dark_mode=False)
        dark_bin = pack_1bpp_from_light(light_img, dark_mode=True)
        (LIGHT_DIR / f"{name}.bin").write_bytes(light_bin)
        (DARK_DIR / f"{name}.bin").write_bytes(dark_bin)
        light_img.save(PREVIEW_DIR / f"plate_{name}_light.png")
        light_img.resize((w * 2, h * 2), Image.Resampling.NEAREST).save(PREVIEW_DIR / f"plate_{name}_zoom.png")
        print(f"Wrote {name}.bin ({w}x{h}, {len(light_bin)} B) | exact cover quad = {meta['quad']}")

    shelf_img = render_engraved_wooden_shelf(480, 80)
    shelf_light = pack_1bpp_from_light(shelf_img, dark_mode=False)
    shelf_dark = pack_1bpp_from_light(shelf_img, dark_mode=True)
    (LIGHT_DIR / "shelf_wood.bin").write_bytes(shelf_light)
    (DARK_DIR / "shelf_wood.bin").write_bytes(shelf_dark)
    shelf_img.save(PREVIEW_DIR / "plate_shelf_wood_light.png")
    print(f"Wrote shelf_wood.bin (480x80, {len(shelf_light)} B)")


if __name__ == "__main__":
    main()
