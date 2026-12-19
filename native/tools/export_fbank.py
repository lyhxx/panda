"""Development-only: export the torchaudio Kaldi fbank frontend as TorchScript.

The native client never runs Python. This script is only used at build/dev time
to turn torchaudio.compliance.kaldi.fbank into a small standalone .pt graph that
LibTorch C++ can load (the same approach as the upstream JIT ASR/Vocos models).

Run with the Python environment that has torch/torchaudio 2.5.1 installed:
    python native/tools/export_fbank.py --output <path>/fbank80.pt
"""
from __future__ import annotations

import argparse
from pathlib import Path

import torch
import torchaudio.compliance.kaldi as kaldi


class Fbank80(torch.nn.Module):
    def forward(self, waveform: torch.Tensor) -> torch.Tensor:
        return kaldi.fbank(
            waveform,
            frame_length=25,
            frame_shift=10,
            snip_edges=True,
            num_mel_bins=80,
            energy_floor=0.0,
            dither=0.0,
            sample_frequency=16000,
        )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    model = Fbank80().eval()
    traced = torch.jit.trace(model, (torch.randn(1, 4400),), strict=False)
    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    traced.save(str(output))

    # Dynamic length + numerical sanity check after reloading the archive.
    reloaded = torch.jit.load(str(output))
    for length in (400, 2560, 2720, 4400, 8000):
        waveform = torch.randn(1, length)
        expected = model(waveform)
        actual = reloaded(waveform)
        if expected.shape != actual.shape or not torch.equal(expected, actual):
            raise SystemExit(f"fbank TorchScript mismatch at length {length}")
    print(f"exported {output} ({output.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
