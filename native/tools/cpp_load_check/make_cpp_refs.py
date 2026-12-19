#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Dump raw float32 reference tensors for native/tools/cpp_load_check/main.cpp.

Usage:
    python make_cpp_refs.py [--model <dit120_stream.pt>] [--out <dir>]
Then run:
    dit120_cpp_load_check <dit120_stream.pt> <dir>
"""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

import torch

HERE = Path(__file__).resolve().parent
WORKSPACE = HERE.parents[2]
DEFAULT_MODEL = WORKSPACE / ".tools" / "ref" / "dit120_ts" / "dit120_stream.pt"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", type=Path, default=DEFAULT_MODEL)
    ap.add_argument("--out", type=Path, default=HERE)
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)

    torch.set_num_threads(1)
    ts = torch.jit.load(str(args.model), map_location="cpu")
    ts.eval()
    torch.manual_seed(20261219)
    x = torch.randn(1, 16, 80)
    cond = torch.randn(1, 16, 256)
    spks = torch.randn(1, 256)
    gk = torch.randn(1, 32, 256)
    gv = torch.randn(1, 32, 256)
    t = torch.ones(1)
    r = torch.full((1,), 0.5)
    with torch.no_grad():
        ek, ev = ts.encode_speaker(spks)
        y0, c0 = ts(x, t, r, cond, spks, gk, gv, 0, [torch.empty(0) for _ in range(8)])
        y1, c1 = ts(x, t, r, cond, spks, gk, gv, 12, c0)

    def dump(name: str, ten: torch.Tensor) -> None:
        (args.out / (name + ".bin")).write_bytes(ten.detach().contiguous().float().numpy().tobytes())

    for name, ten in [("step0_out", y0), ("step1_out", y1), ("enc_k", ek), ("enc_v", ev)]:
        dump(name, ten)
    for i in range(8):
        dump("step0_cache_%d" % i, c0[i])
        dump("step1_cache_%d" % i, c1[i])
    print("wrote cpp reference bins to", args.out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
