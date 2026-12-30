#!/usr/bin/env python3
"""
encode_kvid.py - Fast 68000 byte-aligned delta-RLE video encoder (KVID v1) for X68000 GVRAM.

Supports 16-color (4-bit grayscale/palette AA) and 256-color (8-bit palette) modes.
All multi-byte integers are Big-Endian for native MC68000 access.

Byte opcode set (line-oriented, zero bit-shifting):
  0x00           : END_FRAME
  0x01 .. 0x3F   : NEXT_LINES (n = op, 1..63 lines: a2 += n * 1024; a1 = a2)
  0x40 .. 0x7F   : SKIP_PX    (n = op - 0x3F, 1..64 px: a1 += n * 2)
  0x80 .. 0xBF   : RUN        (n = op - 0x7F, 1..64 px) + u8 color
  0xC0 .. 0xFF   : LITERAL    (n = op - 0xBF, 1..64 px) + u8 color[n]

Usage:
  python tools/encode_kvid.py --demo demo_16.kvd [--fps 15] [--frames 150]
  python tools/encode_kvid.py input.mp4 out.kvd [--colors 16|256] [--fps 15] [--width 256] [--height 256]
"""
import argparse
import math
import struct
import subprocess
import sys
import numpy as np
from PIL import Image, ImageDraw


def rgb_to_x68k(r, g, b):
    """Convert 8-bit RGB to X68000 16-bit GGGGG RRRRR BBBBB I format."""
    g5 = (int(g) >> 3) & 31
    r5 = (int(r) >> 3) & 31
    b5 = (int(b) >> 3) & 31
    i1 = 1 if ((int(r) | int(g) | int(b)) & 4) else 0
    return (g5 << 11) | (r5 << 6) | (b5 << 1) | i1


def encode_frame_delta(cur, prev):
    """
    Encode 2D uint8 frame `cur` (H, W) against `prev` (H, W) into KVID byte opcodes.
    Returns bytes ending with 0x00 (END_FRAME).
    """
    h, w = cur.shape
    out = bytearray()
    pending_lines = 0

    for y in range(h):
        row = cur[y]
        prow = prev[y]
        diff = (row != prow)
        if not diff.any():
            pending_lines += 1
            continue

        # Emit pending line skips before drawing this line
        while pending_lines > 0:
            step = min(63, pending_lines)
            out.append(step)
            pending_lines -= step

        # Find rightmost changed pixel (no need to emit trailing SKIP_PX!)
        last_x = int(np.nonzero(diff)[0][-1])
        x = 0
        while x <= last_x:
            if not diff[x]:
                # Count unchanged run (SKIP_PX)
                s0 = x
                while x <= last_x and not diff[x] and (x - s0) < 64:
                    x += 1
                out.append(0x3F + (x - s0))
                continue

            # Changed pixel: check if same-color RUN >= 3 is worthwhile
            c0 = int(row[x])
            rlen = 1
            while (x + rlen) <= last_x and int(row[x + rlen]) == c0 and rlen < 64:
                rlen += 1
            if rlen >= 3:
                out.append(0x7F + rlen)
                out.append(c0)
                x += rlen
            else:
                # Accumulate LITERAL pixels until next skip (>=2 unchanged) or RUN (>=3 same)
                lit_start = x
                while x <= last_x and (x - lit_start) < 64:
                    # Stop if >=2 unchanged pixels ahead
                    if not diff[x]:
                        if (x + 1) <= last_x and not diff[x + 1]:
                            break
                    # Stop if >=3 identical pixels ahead
                    c = int(row[x])
                    if (x + 2) <= last_x and int(row[x + 1]) == c and int(row[x + 2]) == c:
                        break
                    x += 1
                llen = x - lit_start
                out.append(0xBF + llen)
                out.extend(row[lit_start:x].tobytes())

        pending_lines = 1  # advance to next line if any later line has changes

    out.append(0x00)  # END_FRAME
    return bytes(out)


def generate_demo_frames(n_frames=150, w=256, h=256):
    """
    Generate a 100% synthetic Public Domain anti-aliased silhouette animation
    (rotating star + orbiting crescents + expanding rings + diagonal wipe),
    supersampled 2x and quantized to 16 grayscale levels for smooth AA.
    """
    pal_x68k = [rgb_to_x68k(i * 17, i * 17, i * 17) for i in range(16)]
    frames = []
    sw, sh = w * 2, h * 2
    cx, cy = sw / 2.0, sh / 2.0

    for f in range(n_frames):
        t = f / float(n_frames)
        ang = t * 2.0 * math.pi * 2.0
        # Invert background halfway through to test dramatic silhouette polarity flip!
        invert = (f >= n_frames // 2)
        bg = 255 if invert else 0
        fg = 0 if invert else 255

        img = Image.new("L", (sw, sh), bg)
        draw = ImageDraw.Draw(img)

        # Smooth expanding ring
        ring_r = ((f * 7) % 240) + 20
        draw.ellipse([cx - ring_r, cy - ring_r, cx + ring_r, cy + ring_r], outline=fg, width=10)

        # Rotating 5-point star silhouette
        pts = []
        for i in range(10):
            a = ang + i * math.pi / 5.0
            r = 165.0 if (i % 2 == 0) else 72.0
            pts.append((cx + math.cos(a) * r, cy + math.sin(a) * r))
        draw.polygon(pts, fill=fg)

        # Orbiting circle cutting/adding silhouette
        ox = cx + math.cos(-ang * 1.5) * 145.0
        oy = cy + math.sin(-ang * 1.5) * 145.0
        draw.ellipse([ox - 42, oy - 42, ox + 42, oy + 42], fill=fg)
        draw.ellipse([ox - 20, oy - 20, ox + 20, oy + 20], fill=bg)

        # Downsample 2x -> 1x with BOX for clean anti-aliasing without ringing halos
        small = img.resize((w, h), Image.Resampling.BOX)
        arr = (np.asarray(small, dtype=np.uint16) * 15 + 127) // 255
        frames.append(arr.astype(np.uint8))

    return pal_x68k, frames


def load_video_frames(path, w=256, h=192, fps=12.0, colors=256, max_frames=0, par=4.0/3.0, duration=0.0, thresh=10):
    """Extract frames from any video file via ffmpeg with X68000 PAR correction and quantize."""
    pix_fmt = "gray" if colors == 16 else "rgb24"
    # Compensate X68000 pixel aspect ratio (512x512 on 4:3 CRT -> PAR = 4/3).
    # First scale height by PAR so virtual display pixels are square, then fit into w x h.
    vf = (
        f"fps={fps},"
        f"scale=iw:round(ih*{par:.6f}),"
        f"scale={w}:{h}:force_original_aspect_ratio=decrease:flags=area,"
        f"pad={w}:{h}:(ow-iw)/2:(oh-ih)/2:black"
    )
    cmd = ["ffmpeg", "-v", "error", "-i", path]
    if duration > 0:
        cmd += ["-t", f"{duration:.3f}"]
    cmd += ["-vf", vf, "-f", "rawvideo", "-pix_fmt", pix_fmt, "-"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE)
    frame_bytes = w * h * (1 if pix_fmt == "gray" else 3)
    raw_frames = []
    while True:
        buf = proc.stdout.read(frame_bytes)
        if len(buf) < frame_bytes:
            break
        raw_frames.append(buf)
        if max_frames > 0 and len(raw_frames) >= max_frames:
            break
    proc.stdout.close()
    proc.wait()

    if colors == 16:
        pal_x68k = [rgb_to_x68k(i * 17, i * 17, i * 17) for i in range(16)]
        frames = []
        prev_q = None
        for b in raw_frames:
            cur_q = ((np.frombuffer(b, dtype=np.uint8).reshape(h, w).astype(np.uint16) * 15 + 127) // 255).astype(np.uint8)
            if thresh > 0:
                # Clamp near-black/near-white H.264 ringing halos cleanly to 0 / 15
                cur_q[cur_q <= 1] = 0
                cur_q[cur_q >= 14] = 15
                if prev_q is not None:
                    # NEVER suppress transitions to pure black (0) or pure white (15) to avoid gray ghosting!
                    keep = (np.abs(cur_q.astype(np.int16) - prev_q.astype(np.int16)) <= thresh) & (cur_q != 0) & (cur_q != 15)
                    cur_q[keep] = prev_q[keep]
            frames.append(cur_q)
            prev_q = cur_q
        return pal_x68k, frames
    else:
        # Build global 255-color palette (reserve index 0 = pure black for GVRAM background!)
        step = max(1, len(raw_frames) // 24)
        strips = [Image.frombytes("RGB", (w, h), raw_frames[i]) for i in range(0, len(raw_frames), step)]
        mosaic = Image.new("RGB", (w, h * len(strips)))
        for idx, im in enumerate(strips):
            mosaic.paste(im, (0, idx * h))
        q_pal_img = mosaic.quantize(colors=255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        raw_pal = np.array(q_pal_img.getpalette()[:255 * 3], dtype=np.int16).reshape(255, 3)
        pal_rgb = np.vstack([np.array([[0, 0, 0]], dtype=np.int16), raw_pal])
        pal_x68k = [rgb_to_x68k(pal_rgb[i, 0], pal_rgb[i, 1], pal_rgb[i, 2]) for i in range(256)]
        frames = []
        prev_q = None
        thr2 = thresh * thresh * 3
        for b in raw_frames:
            im = Image.frombytes("RGB", (w, h), b)
            cur_q = (np.asarray(im.quantize(palette=q_pal_img, dither=Image.Dither.NONE), dtype=np.uint8) + 1).copy()
            if prev_q is not None and thresh > 0:
                # Suppress MP4 compression flicker when palette RGB diff is tiny
                diff_rgb = pal_rgb[cur_q] - pal_rgb[prev_q]
                dist2 = (diff_rgb * diff_rgb).sum(axis=2)
                keep = dist2 <= thr2
                cur_q[keep] = prev_q[keep]
            frames.append(cur_q)
            prev_q = cur_q
        return pal_x68k, frames


def write_kvid(out_path, pal_x68k, frames, fps=15.0, x_off=128, y_off=80):
    h, w = frames[0].shape
    bpp = 4 if len(pal_x68k) <= 16 else 8
    prev = np.zeros((h, w), dtype=np.uint8)  # GVRAM starts cleared to 0
    payloads = []
    for f in frames:
        p = encode_frame_delta(f, prev)
        if len(p) > 65535:
            raise ValueError(f"Frame payload too large ({len(p)} bytes > 65535)")
        payloads.append(p)
        prev = f

    max_fb = max(len(p) for p in payloads)
    fps_q8 = int(round(fps * 256.0))
    hdr = struct.pack(
        ">4sBBHHHHHII8s",
        b"KVID", 1, bpp, w, h, x_off, y_off, fps_q8,
        len(frames), max_fb, b"\x00" * 8
    )
    pal_bytes = b"".join(struct.pack(">H", c) for c in pal_x68k)
    with open(out_path, "wb") as fp:
        fp.write(hdr)
        fp.write(pal_bytes)
        for idx, p in enumerate(payloads):
            flags = 2 if idx == 0 else 0
            fp.write(struct.pack(">BBH", flags, 0, len(p)))
            fp.write(p)

    total_sz = len(hdr) + len(pal_bytes) + sum(4 + len(p) for p in payloads)
    avg_fb = sum(len(p) for p in payloads) / len(payloads)
    print(f"Wrote {out_path}: {len(frames)} frames ({w}x{h}, {bpp}bpp @ {fps}fps)")
    print(f"  Total: {total_sz:,} bytes ({total_sz/1024:.1f} KB), avg {avg_fb:.0f} B/frame, max {max_fb:,} B/frame")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input", nargs="?", help="Input video file (omit with --demo)")
    ap.add_argument("output", help="Output .kvd file path")
    ap.add_argument("--demo", action="store_true", help="Generate synthetic 16-color AA silhouette demo")
    ap.add_argument("--colors", type=int, default=16, choices=[16, 256])
    ap.add_argument("--fps", type=float, default=15.0)
    ap.add_argument("--frames", type=int, default=150, help="Frame count for --demo (or max frames)")
    ap.add_argument("--width", type=int, default=256)
    ap.add_argument("--height", type=int, default=192)
    ap.add_argument("--xoff", type=int, default=-1, help="X offset on 512x512 (-1=auto center)")
    ap.add_argument("--yoff", type=int, default=80)
    ap.add_argument("--par", type=float, default=4.0/3.0, help="Target pixel aspect ratio (4/3 for X68k 512x512 4:3 CRT, 1.0 for square)")
    ap.add_argument("--duration", type=float, default=0.0, help="Max duration in seconds (0=full)")
    ap.add_argument("--thresh", type=int, default=10, help="Temporal RGB diff threshold (256-color noise suppression)")
    args = ap.parse_args()

    xoff = args.xoff if args.xoff >= 0 else max(0, (512 - args.width) // 2)
    if args.demo:
        pal, frames = generate_demo_frames(args.frames, args.width, args.height)
    else:
        if not args.input:
            ap.error("Specify input video path or --demo")
        pal, frames = load_video_frames(
            args.input, args.width, args.height, args.fps, args.colors,
            args.frames if args.frames != 150 else 0, args.par, args.duration, args.thresh
        )
    write_kvid(args.output, pal, frames, args.fps, xoff, args.yoff)


if __name__ == "__main__":
    main()
