#!/usr/bin/env python3
"""Trace-driven video evaluation (EvalVid style).

1. A 20 s clip of the source video is encoded with H.264 and packed as constant-rate (CBR) MPEG-TS.
2. The TS stream is split into UDP payloads of 6 x 188 B = 1128 B (fits the 1200 B payload of the simulation).
   With a CBR multiplex, packet i is sent at i * 1128 * 8 / muxrate.
3. The loss window measured in the simulation is applied: packets sent in [t0, t0 + outage) are dropped.
   Without FRER: outage = the video outage measured in the simulation; with FRER: no loss.
4. The received stream is decoded by ffmpeg (error concealment on) and compared frame by frame with the sent stream.
Output: metrics (disturbed frames, frozen frames, PSNR).

Usage: python3 trace_video.py source.mp4 start_s outage_ms
"""
import json, os, subprocess, sys
import numpy as np

SRC, START, OUTAGE_MS = sys.argv[1], float(sys.argv[2]), float(sys.argv[3])
DUR, FPS, W, H = 20.0, 24, 640, 360
PKT = 6 * 188
OUT = "out"
os.makedirs(OUT, exist_ok=True)


def sh(cmd):
    subprocess.run(cmd, shell=True, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def frames(path):
    """Read the video as a constant-rate frame sequence (luma only); missing frames are filled with the previous one."""
    raw = subprocess.run(f"ffmpeg -v error -err_detect ignore_err -i {path} -vf fps={FPS},scale={W}:{H} "
                         f"-frames:v {int(DUR*FPS)} -pix_fmt gray -f rawvideo -", shell=True,
                         check=True, capture_output=True).stdout
    f = np.frombuffer(raw, np.uint8).reshape(-1, H, W)
    if len(f) < DUR * FPS:  # pad missing frames at the end with the last frame
        f = np.concatenate([f, np.repeat(f[-1:], int(DUR * FPS) - len(f), 0)])
    return f


def psnr(a, b):
    mse = np.mean((a.astype(np.float32) - b.astype(np.float32)) ** 2, axis=(1, 2))
    return np.where(mse == 0, 99.0, 10 * np.log10(255 ** 2 / np.maximum(mse, 1e-9)))


def run(name, x264, muxrate, t0):
    tx = f"{OUT}/{name}_tx.ts"
    if not os.path.exists(tx):
        sh(f"ffmpeg -y -ss {START} -t {DUR} -i {SRC} -an -vf fps={FPS},scale={W}:{H} -c:v libx264 {x264} "
           f"-f mpegts -muxrate {muxrate} {tx}")
    data = open(tx, "rb").read()
    n = len(data) // PKT
    t_send = np.arange(n) * PKT * 8 / muxrate
    lost = (t_send >= t0) & (t_send < t0 + OUTAGE_MS / 1e3)
    rx = f"{OUT}/{name}_t{t0:g}_reactive.ts"
    with open(rx, "wb") as f:
        for i in range(n):
            if not lost[i]:
                f.write(data[i * PKT:(i + 1) * PKT])
    ref, got = frames(tx), frames(rx)  # the FRER receiver gets exactly the sent stream (no loss)
    p = psnr(ref, got)
    bad = p < 35.0  # frame clearly different from the sent one (disturbed or frozen)
    frozen = np.r_[False, np.all(got[1:] == got[:-1], axis=(1, 2)) & ~np.all(ref[1:] == ref[:-1], axis=(1, 2))]
    idx = np.where(bad)[0]
    res = dict(name=name, t0=t0, outage_ms=OUTAGE_MS, packets_total=int(n), packets_lost=int(lost.sum()),
               bad_frames=int(bad.sum()), frozen_frames=int(frozen.sum()),
               disturbed_s=round(float(bad.sum()) / FPS, 3),
               first_bad_s=(round(idx[0] / FPS, 3) if len(idx) else None),
               last_bad_s=(round(idx[-1] / FPS, 3) if len(idx) else None),
               min_psnr_db=round(float(p.min()), 1), frer_lost=0, frer_bad_frames=0)
    np.save(f"{OUT}/{name}_t{t0:g}_psnr.npy", p)
    return res, tx, rx


if __name__ == "__main__":
    cases = [
        # like streaming video: one key frame every 2 s (GOP = 48 frames)
        ("gop2s", "-preset medium -b:v 2M -maxrate 2M -bufsize 1M -g 48 -keyint_min 48 -sc_threshold 0 -bf 0", 2_600_000),
        # every frame a key frame (intra-only), typical for low-latency video
        ("intra", "-preset medium -b:v 8M -maxrate 8M -bufsize 1M -g 1 -bf 0", 10_000_000),
    ]
    results = []
    for name, x264, mux in cases:
        for t0 in ((9.0, 8.0) if name == "gop2s" else (9.0,)):
            r, tx, rx = run(name, x264, mux, t0)
            results.append(r)
            print(json.dumps(r, ensure_ascii=False))
    json.dump(results, open(f"{OUT}/video_metrics.json", "w"), indent=1, ensure_ascii=False)
