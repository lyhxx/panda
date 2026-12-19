#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Export the MeanVC2 120ms streaming DiT to TorchScript.

Output: <workspace>/.tools/ref/dit120_ts/dit120_stream.pt

The exported module has the top-level signature

    forward(x[1,16,80], t[1], r[1], cond[1,16,256], spks[1,256],
            gtm_k[1,32,256], gtm_v[1,32,256], offset: int,
            kv_caches: List[Tensor]) -> (out[1,16,80], new_kv_caches: List[Tensor])

with kv_caches laid out per layer as [k0, v0, k1, v1, k2, v2, k3, v3] and an
empty 1-D tensor of shape [0] meaning "no cache for this layer".

It also exports encode_speaker(spks[1,256]) -> (k_mem[1,32,256], v_mem[1,32,256]).

The classes below are a script-friendly re-implementation of the upstream
runtime (runtime/src/dit.py, modules.py, dit_modules.py, and the rotary path of
x_transformers). Parameter/module names are identical to the upstream DiT so
the safetensors checkpoint loads with strict=True (the unused cache_embed layer
is intentionally not part of the streaming module; the checkpoint has no
weights for it either).

Run:
    python export_dit_torchscript.py                # export + verify
    python export_dit_torchscript.py --export-only
    python export_dit_torchscript.py --verify-only
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sys
import time
from pathlib import Path
from typing import Dict, List, Tuple

import torch
from torch import nn
import torch.nn.functional as F

TOOLS_DIR = Path(__file__).resolve().parent
WORKSPACE = TOOLS_DIR.parents[1]
DEFAULT_DEPS = Path(os.environ.get("MEANVC2_ROOT", str(WORKSPACE.parent / "deps" / "MeanVC2")))
DEFAULT_OUT_DIR = WORKSPACE / ".tools" / "ref" / "dit120_ts"
MODEL_FILENAME = "dit120_stream.pt"

# Fixed architecture of src/config/config_120ms_40ms.json. _check_config()
# asserts that the file on disk still declares exactly these values.
MODEL_DEFAULTS = dict(
    dim=512, depth=4, heads=2, dim_head=64, ff_mult=2, mel_dim=80,
    bn_dim=256, chunk_size=12, block_size=4, dropout=0.0,
)
T_P_NUM = (2, 2, 1, 1)
T_F_NUM = (1, 0, 0, 0)

SEQ_LEN = 16          # frames per DiT call (12 ms chunk + 4 ms lookahead block)
CHUNK_SIZE = 12
N_LAYERS = 4
DIM_HEAD = 64
HEADS = 2



# ---------------------------------------------------------------------------
# RoPE helper (exact x_transformers layout: interleaved pairs)
# ---------------------------------------------------------------------------

def _apply_rope(x: torch.Tensor, cos: torch.Tensor, sin: torch.Tensor) -> torch.Tensor:
    """Apply rotary embedding to x [B, H, L, D] with cos/sin [L, D/2].

    Mirrors x_transformers apply_rotary_pos_emb (rotate_half on adjacent pairs):
        out[2i]   = x[2i] * cos[i] - x[2i+1] * sin[i]
        out[2i+1] = x[2i] * sin[i] + x[2i+1] * cos[i]
    x_transformers builds freqs as stack((freqs, freqs), -1) and then applies
    t*cos + rotate_half(t)*sin with rotate_half pairs (-x[2i+1], x[2i]).
    """
    b = x.shape[0]
    h = x.shape[1]
    l = x.shape[2]
    d = x.shape[3]
    xr = x.reshape(b, h, l, d // 2, 2)
    x0 = xr.select(4, 0)
    x1 = xr.select(4, 1)
    c = cos.unsqueeze(0).unsqueeze(0)
    s = sin.unsqueeze(0).unsqueeze(0)
    y0 = x0 * c - x1 * s
    y1 = x0 * s + x1 * c
    out = torch.stack((y0, y1), dim=-1).reshape(b, h, l, d)
    return out


# ---------------------------------------------------------------------------
# Building blocks (names mirror upstream dit_modules.py)
# ---------------------------------------------------------------------------

class SinusPositionEmbedding(nn.Module):
    def __init__(self, dim: int) -> None:
        super().__init__()
        self.dim = dim

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        device = x.device
        half_dim = self.dim // 2
        log_step = math.log(10000) / (half_dim - 1)
        freqs = torch.exp(torch.arange(half_dim, device=device).float() * -log_step)
        angles = 1000 * x.unsqueeze(1) * freqs.unsqueeze(0)
        out = torch.cat((angles.sin(), angles.cos()), dim=-1)
        return out


class TimestepEmbedding(nn.Module):
    def __init__(self, dim: int, freq_embed_dim: int = 256) -> None:
        super().__init__()
        self.time_embed = SinusPositionEmbedding(freq_embed_dim)
        self.time_mlp = nn.Sequential(
            nn.Linear(freq_embed_dim, dim),
            nn.SiLU(),
            nn.Linear(dim, dim),
        )

    def forward(self, timestep: torch.Tensor) -> torch.Tensor:
        time_hidden = self.time_embed(timestep)
        time_hidden = time_hidden.to(timestep.dtype)
        return self.time_mlp(time_hidden)


class RMSNorm(nn.Module):
    def __init__(self, dim: int, eps: float) -> None:
        super().__init__()
        self.dim = dim
        self.eps = eps
        self.weight = nn.Parameter(torch.ones(dim))

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return F.rms_norm(x, [self.dim], self.weight, self.eps)


class AdaLayerNorm(nn.Module):
    def __init__(self, dim: int) -> None:
        super().__init__()
        self.dim = dim
        self.silu = nn.SiLU()
        self.linear = nn.Linear(dim, dim * 6)
        self.norm = nn.LayerNorm(dim, elementwise_affine=False, eps=1e-6)

    def forward(self, x: torch.Tensor, emb: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor, torch.Tensor, torch.Tensor]:
        d = self.dim
        mod = self.linear(self.silu(emb))
        shift_msa = mod[:, 0:d]
        scale_msa = mod[:, d:2 * d]
        gate_msa = mod[:, 2 * d:3 * d]
        shift_mlp = mod[:, 3 * d:4 * d]
        scale_mlp = mod[:, 4 * d:5 * d]
        gate_mlp = mod[:, 5 * d:6 * d]
        normed = self.norm(x) * (1 + scale_msa.unsqueeze(1)) + shift_msa.unsqueeze(1)
        return normed, gate_msa, shift_mlp, scale_mlp, gate_mlp


class AdaLayerNorm_Final(nn.Module):
    def __init__(self, dim: int) -> None:
        super().__init__()
        self.dim = dim
        self.silu = nn.SiLU()
        self.linear = nn.Linear(dim, dim * 2)
        self.norm = nn.LayerNorm(dim, elementwise_affine=False, eps=1e-6)

    def forward(self, x: torch.Tensor, emb: torch.Tensor) -> torch.Tensor:
        d = self.dim
        mod = self.linear(self.silu(emb))
        scale = mod[:, 0:d]
        shift = mod[:, d:2 * d]
        out = self.norm(x) * (1 + scale).unsqueeze(1) + shift.unsqueeze(1)
        return out


class FeedForward(nn.Module):
    def __init__(self, dim: int, dim_out: int = 0, mult: int = 4, dropout: float = 0.0, approximate: str = "none") -> None:
        super().__init__()
        inner_dim = int(dim * mult)
        out_dim = dim_out if dim_out > 0 else dim
        activation = nn.GELU(approximate=approximate)
        project_in = nn.Sequential(nn.Linear(dim, inner_dim), activation)
        self.ff = nn.Sequential(project_in, nn.Dropout(dropout), nn.Linear(inner_dim, out_dim))

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return self.ff(x)


class InputEmbedding(nn.Module):
    def __init__(self, mel_dim: int, cond_dim: int, out_dim: int) -> None:
        super().__init__()
        self.proj = nn.Linear(mel_dim + cond_dim * 2, out_dim)

    def forward(self, x: torch.Tensor, cond: torch.Tensor, spks: torch.Tensor) -> torch.Tensor:
        return self.proj(torch.cat((x, cond, spks), dim=-1))


class RotaryEmbedding(nn.Module):
    """Only the frequency table is needed; RoPE itself is applied explicitly."""

    def __init__(self, dim: int, base: float = 10000.0, base_rescale_factor: float = 1.0) -> None:
        super().__init__()
        scaled_base = base * base_rescale_factor ** (dim / (dim - 2))
        inv_freq = 1.0 / (scaled_base ** (torch.arange(0, dim, 2).float() / dim))
        self.register_buffer("inv_freq", inv_freq)


class GlobalTimbreMemory(nn.Module):
    def __init__(self, spk_dim: int = 256, memory_slots: int = 32, hidden_dim: int = 256) -> None:
        super().__init__()
        self.memory_slots = memory_slots
        self.hidden_dim = hidden_dim
        self.mlp_k = nn.Sequential(
            nn.Linear(spk_dim, spk_dim),
            nn.SiLU(),
            nn.Linear(spk_dim, memory_slots * hidden_dim),
        )
        self.mlp_v = nn.Sequential(
            nn.Linear(spk_dim, spk_dim),
            nn.SiLU(),
            nn.Linear(spk_dim, memory_slots * hidden_dim),
        )
        self.k_prior = nn.Parameter(torch.zeros(memory_slots, hidden_dim))
        self.v_prior = nn.Parameter(torch.zeros(memory_slots, hidden_dim))
        nn.init.normal_(self.k_prior, std=0.02)
        nn.init.normal_(self.v_prior, std=0.02)
        self.norm_k = nn.LayerNorm(hidden_dim)
        self.norm_v = nn.LayerNorm(hidden_dim)

    def forward(self, spks: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor]:
        batch = spks.shape[0]
        k_spk = self.mlp_k(spks).reshape(batch, self.memory_slots, self.hidden_dim)
        v_spk = self.mlp_v(spks).reshape(batch, self.memory_slots, self.hidden_dim)
        k = self.norm_k(k_spk + torch.tanh(self.k_prior).unsqueeze(0))
        v = self.norm_v(v_spk + torch.tanh(self.v_prior).unsqueeze(0))
        return k, v


class TemporalTimbreEncoder(nn.Module):
    def __init__(self, content_dim: int = 256, hidden_dim: int = 256, attn_dim: int = 128, num_heads: int = 4) -> None:
        super().__init__()
        self.num_heads = num_heads
        self.head_dim = attn_dim // num_heads
        self.attn_dim = attn_dim
        self.q_proj = nn.Linear(content_dim, attn_dim)
        self.k_proj = nn.Linear(hidden_dim, attn_dim)
        self.v_proj = nn.Linear(hidden_dim, attn_dim)
        self.out_proj = nn.Linear(attn_dim, content_dim)
        self.attn_scale = 1.0 / math.sqrt(self.head_dim)
        self.attn_norm = nn.LayerNorm(content_dim)

    def forward(self, bn: torch.Tensor, k_mem: torch.Tensor, v_mem: torch.Tensor) -> torch.Tensor:
        batch = bn.shape[0]
        t_len = bn.shape[1]
        slots = k_mem.shape[1]
        q = self.q_proj(bn)
        k = self.k_proj(k_mem)
        v = self.v_proj(v_mem)
        q = q.view(batch, t_len, self.num_heads, self.head_dim).transpose(1, 2)
        k = k.view(batch, slots, self.num_heads, self.head_dim).transpose(1, 2)
        v = v.view(batch, slots, self.num_heads, self.head_dim).transpose(1, 2)
        attn = torch.matmul(q, k.transpose(-2, -1)) * self.attn_scale
        attn = torch.softmax(attn, dim=-1)
        v_t = torch.matmul(attn, v)
        v_t = v_t.transpose(1, 2).contiguous().view(batch, t_len, self.attn_dim)
        timbre_cond = self.attn_norm(self.out_proj(v_t))
        return timbre_cond


# ---------------------------------------------------------------------------
# Streaming attention + block
# ---------------------------------------------------------------------------

class StreamingAttention(nn.Module):
    """Script-friendly equivalent of upstream Attention with BlockAttnProcessor."""

    def __init__(self, dim: int, heads: int, dim_head: int, dropout: float,
                 chunk_size: int, block_size: int, t_p: int, t_f: int) -> None:
        super().__init__()
        self.heads = heads
        self.head_dim = dim_head
        self.inner_dim = heads * dim_head
        self.chunk_size = chunk_size
        self.block_size = block_size
        self.t_p = t_p
        self.t_f = t_f
        self.attn_scale = 1.0 / math.sqrt(dim_head)
        self.to_q = nn.Linear(dim, self.inner_dim)
        self.to_k = nn.Linear(dim, self.inner_dim)
        self.to_v = nn.Linear(dim, self.inner_dim)
        self.q_norm = RMSNorm(dim_head, 1e-6)
        self.k_norm = RMSNorm(dim_head, 1e-6)
        self.to_out = nn.ModuleList([nn.Linear(self.inner_dim, dim), nn.Dropout(dropout)])

    def forward(self, x: torch.Tensor, offset: int, inv_freq: torch.Tensor,
                key_cache: torch.Tensor, value_cache: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        batch = x.shape[0]
        seq_len = x.shape[1]
        heads = self.heads
        head_dim = self.head_dim

        # 1-3. projections, multi-head layout, QK RMSNorm (kept in projection dtype)
        query = self.to_q(x)
        key = self.to_k(x)
        value = self.to_v(x)
        query = query.view(batch, seq_len, heads, head_dim).transpose(1, 2)
        key = key.view(batch, seq_len, heads, head_dim).transpose(1, 2)
        value = value.view(batch, seq_len, heads, head_dim).transpose(1, 2)
        query = self.q_norm(query)
        key = self.k_norm(key)

        # 4. append cached (unrotated) K/V
        if key_cache.numel() > 0:
            key = torch.cat((key_cache, key), dim=2)
        if value_cache.numel() > 0:
            value = torch.cat((value_cache, value), dim=2)

        # trim the last block (the lookahead block) then sliding-window cap
        block_size = self.block_size
        new_k = key[:, :, : key.shape[2] - block_size, :]
        new_v = value[:, :, : value.shape[2] - block_size, :]
        max_frames = (self.t_p + 1) * self.chunk_size
        if new_k.shape[2] > max_frames:
            new_k = new_k[:, :, new_k.shape[2] - max_frames:, :]
            new_v = new_v[:, :, new_v.shape[2] - max_frames:, :]
        new_k = new_k.contiguous().clone()
        new_v = new_v.contiguous().clone()

        # 5. RoPE. Query gets positions offset..offset+seq_len-1.
        # The cached+new key window gets the last key_len rows of the
        # (offset+seq_len)-length table, i.e. positions offset+seq_len-key_len .. offset+seq_len-1.
        # Caches store pre-RoPE keys, exactly like upstream (new_kv_cache is
        # sliced before apply_rotary_pos_emb rebinds key).
        key_len = key.shape[2]
        qpos = torch.arange(seq_len, dtype=torch.float32, device=inv_freq.device) + float(offset)
        qang = qpos.unsqueeze(1) * inv_freq.unsqueeze(0)
        qcos = torch.cos(qang)
        qsin = torch.sin(qang)
        k_start = offset + seq_len - key_len
        kpos = torch.arange(key_len, dtype=torch.float32, device=inv_freq.device) + float(k_start)
        kang = kpos.unsqueeze(1) * inv_freq.unsqueeze(0)
        kcos = torch.cos(kang)
        ksin = torch.sin(kang)
        query = _apply_rope(query, qcos, qsin)
        key = _apply_rope(key, kcos, ksin)

        # 6. chunk+block mask over the full key window (upstream try_cached_mask)
        idx = torch.arange(key_len, device=key.device)
        ci = idx // self.chunk_size
        qi = ci.unsqueeze(1)
        kj = ci.unsqueeze(0)
        same_chunk = qi == kj
        prev_chunk = (kj >= (qi - self.t_p)) & (kj < qi)
        off_in_chunk = (idx % self.chunk_size).unsqueeze(0)
        next_block = (kj == (qi + 1)) & (off_in_chunk < block_size * self.t_f)
        computed_mask = same_chunk | prev_chunk | next_block
        # Upstream builds computed_mask of shape [key_len, key_len] and then
        # scaled_dot_product_attention_only keeps the LAST seq_len rows
        # (attn_mask[:, :, -L:, :]) to match the [seq_len, key_len] scores.
        # The queries are the last seq_len entries of the key window.
        qmask = computed_mask[key_len - seq_len:, :]
        attn_mask = qmask.unsqueeze(0).unsqueeze(0).expand(batch, 1, seq_len, key_len)

        # 7. exactly mirrors modules.scaled_dot_product_attention_only
        attn_bias = torch.zeros((batch, 1, seq_len, key_len), dtype=query.dtype, device=query.device)
        neg_inf = float("-inf")
        attn_bias = attn_bias.masked_fill(torch.logical_not(attn_mask), neg_inf)
        attn_weight = torch.matmul(query, key.transpose(-2, -1)) * self.attn_scale
        attn_weight = attn_weight + attn_bias
        attn_weight = torch.softmax(attn_weight, dim=-1)
        attn_output = torch.matmul(attn_weight, value)

        # 8. merge heads + project
        attn_output = attn_output.transpose(1, 2).reshape(batch, seq_len, heads * head_dim)
        attn_output = attn_output.to(query.dtype)
        attn_output = self.to_out[0](attn_output)
        attn_output = self.to_out[1](attn_output)
        return attn_output, new_k, new_v


class ChunkDiTBlock(nn.Module):
    def __init__(self, dim: int, heads: int, dim_head: int, ff_mult: int, dropout: float,
                 chunk_size: int, block_size: int, t_p: int, t_f: int) -> None:
        super().__init__()
        self.attn_norm = AdaLayerNorm(dim)
        self.attn = StreamingAttention(dim=dim, heads=heads, dim_head=dim_head, dropout=dropout,
                                       chunk_size=chunk_size, block_size=block_size, t_p=t_p, t_f=t_f)
        self.ff_norm = nn.LayerNorm(dim, elementwise_affine=False, eps=1e-6)
        self.ff = FeedForward(dim=dim, mult=ff_mult, dropout=dropout, approximate="tanh")

    def forward(self, x: torch.Tensor, t_emb: torch.Tensor, offset: int, inv_freq: torch.Tensor,
                key_cache: torch.Tensor, value_cache: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        normed, gate_msa, shift_mlp, scale_mlp, gate_mlp = self.attn_norm(x, t_emb)
        attn_output, new_k, new_v = self.attn(normed, offset, inv_freq, key_cache, value_cache)
        x = x + gate_msa.unsqueeze(1) * attn_output
        normed_ff = self.ff_norm(x) * (1 + scale_mlp.unsqueeze(1)) + shift_mlp.unsqueeze(1)
        ff_output = self.ff(normed_ff)
        x = x + gate_mlp.unsqueeze(1) * ff_output
        return x, new_k, new_v


# ---------------------------------------------------------------------------
# Top-level streaming module
# ---------------------------------------------------------------------------

class StreamDiT(nn.Module):
    def __init__(self, dim: int = 512, depth: int = 4, heads: int = 2, dim_head: int = 64,
                 ff_mult: int = 2, mel_dim: int = 80, bn_dim: int = 256,
                 chunk_size: int = 12, block_size: int = 4, dropout: float = 0.0,
                 t_p_num: Tuple[int, ...] = T_P_NUM, t_f_num: Tuple[int, ...] = T_F_NUM) -> None:
        super().__init__()
        self.depth = depth
        self.dim = dim
        self.t_time_embed = TimestepEmbedding(dim)
        self.r_time_embed = TimestepEmbedding(dim)
        self.input_embed = InputEmbedding(mel_dim, bn_dim, dim)
        self.rotary_embed = RotaryEmbedding(dim_head)
        self.gtm = GlobalTimbreMemory(spk_dim=bn_dim, memory_slots=32, hidden_dim=bn_dim)
        self.temporal_timbre = TemporalTimbreEncoder(content_dim=bn_dim, hidden_dim=bn_dim, attn_dim=128, num_heads=4)
        blocks = []
        for i in range(depth):
            blocks.append(ChunkDiTBlock(dim=dim, heads=heads, dim_head=dim_head, ff_mult=ff_mult,
                                        dropout=dropout, chunk_size=chunk_size, block_size=block_size,
                                        t_p=t_p_num[i], t_f=t_f_num[i]))
        self.transformer_blocks = nn.ModuleList(blocks)
        self.norm_out = AdaLayerNorm_Final(dim)
        self.proj_out = nn.Linear(dim, mel_dim)

    def forward(self, x: torch.Tensor, t: torch.Tensor, r: torch.Tensor,
                cond: torch.Tensor, spks: torch.Tensor,
                gtm_k: torch.Tensor, gtm_v: torch.Tensor,
                offset: int, kv_caches: List[torch.Tensor]) -> Tuple[torch.Tensor, List[torch.Tensor]]:
        if len(kv_caches) != self.depth * 2:
            raise RuntimeError("kv_caches must hold 2 * depth tensors ([k0,v0,k1,v1,...])")
        t_emb = self.t_time_embed(t) + self.r_time_embed(r)
        timbre_cond = self.temporal_timbre(cond, gtm_k, gtm_v)
        spks_expanded = spks.unsqueeze(1).expand(-1, cond.shape[1], -1)
        x = self.input_embed(x, timbre_cond, spks_expanded)
        inv_freq = self.rotary_embed.inv_freq
        # depth is fixed at 4 for the 120ms model; unrolled so ModuleList indexing stays literal.
        x, k0, v0 = self.transformer_blocks[0](x, t_emb, offset, inv_freq, kv_caches[0], kv_caches[1])
        x, k1, v1 = self.transformer_blocks[1](x, t_emb, offset, inv_freq, kv_caches[2], kv_caches[3])
        x, k2, v2 = self.transformer_blocks[2](x, t_emb, offset, inv_freq, kv_caches[4], kv_caches[5])
        x, k3, v3 = self.transformer_blocks[3](x, t_emb, offset, inv_freq, kv_caches[6], kv_caches[7])
        out_caches: List[torch.Tensor] = [k0, v0, k1, v1, k2, v2, k3, v3]
        x = self.norm_out(x, t_emb)
        output = self.proj_out(x)
        return output, out_caches

    @torch.jit.export
    def encode_speaker(self, spks: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor]:
        return self.gtm(spks)


# ---------------------------------------------------------------------------
# Helpers: config / weights / upstream model
# ---------------------------------------------------------------------------

def _check_config(config_path: Path) -> Dict:
    with open(config_path, "r", encoding="utf-8") as f:
        cfg = json.load(f)
    arch = cfg["model"]
    expected = dict(dim=512, depth=4, heads=2, ff_mult=2, bn_dim=256,
                    chunk_size=12, block_size=4, dropout=0.0, qk_norm="rms_norm")
    for key, value in expected.items():
        if arch.get(key) != value:
            raise SystemExit("unexpected config value: " + key + " = " + repr(arch.get(key)))
    return cfg


def _build_and_load(ckpt_path: Path) -> StreamDiT:
    from safetensors.torch import load_file

    model = StreamDiT(t_p_num=T_P_NUM, t_f_num=T_F_NUM, **MODEL_DEFAULTS)
    weights = load_file(str(ckpt_path))
    model.load_state_dict(weights, strict=True)
    model.float().eval()
    return model


def _load_upstream(deps: Path):
    runtime_dir = str(deps / "runtime")
    if runtime_dir not in sys.path:
        sys.path.insert(0, runtime_dir)
    from src.dit import DiT
    cfg = _check_config(deps / "src" / "config" / "config_120ms_40ms.json")
    model = DiT(**cfg["model"])
    from safetensors.torch import load_file
    model.load_state_dict(load_file(str(deps / "ckpts" / "pretrained_models" / "meanvc2_120ms_40ms.safetensors")), strict=False)
    model.float().eval()
    return model


# ---------------------------------------------------------------------------
# Verification
# ---------------------------------------------------------------------------

def _max_abs(a: torch.Tensor, b: torch.Tensor) -> float:
    return float((a - b).abs().max().item())


def _make_inputs(seed: int, chunks: int) -> List[Dict[str, torch.Tensor]]:
    gen = torch.Generator(device="cpu")
    gen.manual_seed(seed)
    items: List[Dict[str, torch.Tensor]] = []
    for _ in range(chunks):
        items.append({
            "x": torch.randn(1, SEQ_LEN, 80, generator=gen),
            "cond": torch.randn(1, SEQ_LEN, 256, generator=gen),
            "spks": torch.randn(1, 256, generator=gen),
            "gtm_k": torch.randn(1, 32, 256, generator=gen),
            "gtm_v": torch.randn(1, 32, 256, generator=gen),
        })
    return items


def _empty_caches() -> List[torch.Tensor]:
    return [torch.empty(0, dtype=torch.float32) for _ in range(N_LAYERS * 2)]


def _check_cache(up_cache, ts_flat: List[torch.Tensor], label: str) -> Tuple[float, List[int]]:
    worst = 0.0
    lens: List[int] = []
    if len(ts_flat) != N_LAYERS * 2:
        raise AssertionError(label + ": flat cache length " + str(len(ts_flat)))
    for layer in range(N_LAYERS):
        up_k, up_v = up_cache[layer]
        ts_k = ts_flat[2 * layer]
        ts_v = ts_flat[2 * layer + 1]
        if tuple(ts_k.shape) != tuple(up_k.shape) or tuple(ts_v.shape) != tuple(up_v.shape):
            raise AssertionError(label + ": cache shape mismatch at layer " + str(layer) + ": "
                                 + str(tuple(ts_k.shape)) + " vs " + str(tuple(up_k.shape)))
        if not ts_k.is_contiguous() or not ts_v.is_contiguous():
            raise AssertionError(label + ": cache not contiguous at layer " + str(layer))
        if ts_k.dtype != torch.float32 or ts_v.dtype != torch.float32:
            raise AssertionError(label + ": cache dtype is not float32")
        worst = max(worst, _max_abs(up_k, ts_k), _max_abs(up_v, ts_v))
        lens.append(int(up_k.shape[2]))
    return worst, lens


def _run_scenario(name: str, up, ts, inputs: List[Dict[str, torch.Tensor]],
                  offset0: int, dual_step: bool, expected_lens: List[List[int]]) -> Dict:
    """Run upstream and TorchScript side by side for a streaming sequence.

    dual_step=True mirrors run_rt._vc_step: for each 12-frame chunk, two ODE
    calls (t=1,r=0.5 then t=0.5,r=0) both read the pre-chunk cache and only
    the second call's returned cache is kept. dual_step=False feeds every
    returned cache into the next single call (alternating t/r).
    """
    up_cache = None
    ts_cache = _empty_caches()
    offset = offset0
    rows: List[Dict] = []
    max_out = 0.0
    max_cache = 0.0
    max_x = 0.0
    with torch.no_grad():
        for chunk_idx, inp in enumerate(inputs):
            cond = inp["cond"]
            spks = inp["spks"]
            gtm_k = inp["gtm_k"]
            gtm_v = inp["gtm_v"]
            x_up = inp["x"].clone()
            x_ts = inp["x"].clone()
            pre_up = up_cache
            pre_ts = ts_cache
            if dual_step:
                step_vals = [(1.0, 0.5), (0.5, 0.0)]
            else:
                step_vals = [(1.0, 0.5)] if (chunk_idx % 2 == 0) else [(0.5, 0.0)]
            next_up = pre_up
            next_ts = pre_ts
            for si, (tv, rv) in enumerate(step_vals):
                t = torch.full((1,), tv, dtype=torch.float32)
                r = torch.full((1,), rv, dtype=torch.float32)
                out_up, c_up = up(x_up, t, r, cache=None, cond=cond, spks=spks,
                                  offset=offset, mask=None, is_inference=True,
                                  kv_cache=pre_up, gtm_kv=(gtm_k, gtm_v))
                out_ts, c_ts = ts(x_ts, t, r, cond, spks, gtm_k, gtm_v, offset, pre_ts)
                if tuple(out_up.shape) != (1, SEQ_LEN, 80) or tuple(out_ts.shape) != (1, SEQ_LEN, 80):
                    raise AssertionError(name + ": bad output shape")
                out_err = _max_abs(out_up, out_ts)
                cache_err, lens = _check_cache(c_up, c_ts, name)
                if expected_lens is not None:
                    exp = expected_lens[min(chunk_idx, len(expected_lens) - 1)]
                    if lens != exp:
                        raise AssertionError(name + ": unexpected cache lengths at chunk " + str(chunk_idx)
                                             + ": " + str(lens) + " expected " + str(exp))
                # same ODE update as run_rt: x = x - dt * u, dt = 0.5
                x_up = x_up - 0.5 * out_up
                x_ts = x_ts - 0.5 * out_ts
                x_err = _max_abs(x_up, x_ts)
                max_out = max(max_out, out_err)
                max_cache = max(max_cache, cache_err)
                max_x = max(max_x, x_err)
                rows.append({
                    "chunk": chunk_idx, "inner": si, "t": tv, "r": rv, "offset": offset,
                    "out_max_abs_err": out_err, "cache_max_abs_err": cache_err,
                    "cache_lens": lens, "x_after_update_max_abs_err": x_err,
                })
                next_up = c_up
                next_ts = c_ts
            up_cache = next_up
            ts_cache = next_ts
            offset += CHUNK_SIZE
    return {
        "name": name, "dual_step": dual_step, "offset0": offset0,
        "chunks": len(inputs), "max_output_abs_err": max_out,
        "max_cache_abs_err": max_cache, "max_x_after_update_abs_err": max_x,
        "rows": rows,
    }


def verify(ts, deps: Path, seed: int, chunks: int) -> Dict:
    up = _load_upstream(deps)
    report: Dict = {"seed": seed, "chunks": chunks, "torch_version": torch.__version__,
                    "scenarios": [], "encode_speaker": {}}

    # Expected per-layer key lengths (layer0,1 t_p=2 -> cap 36; layer2,3 t_p=1 -> cap 24).
    expected_dual = [[12, 12, 12, 12], [24, 24, 24, 24], [36, 36, 24, 24], [36, 36, 24, 24]]

    inputs_a = _make_inputs(seed, chunks)
    rep_a = _run_scenario("A_dual_ode_stream", up, ts, inputs_a, 0, True, expected_dual)
    report["scenarios"].append(rep_a)

    inputs_b = _make_inputs(seed + 1, chunks)
    rep_b = _run_scenario("B_single_call_stream", up, ts, inputs_b, 0, False, expected_dual)
    report["scenarios"].append(rep_b)

    inputs_c = _make_inputs(seed + 2, 5)
    rep_c = _run_scenario("C_empty_at_offset96", up, ts, inputs_c, 96, False,
                          [[12, 12, 12, 12], [24, 24, 24, 24], [36, 36, 24, 24]])
    report["scenarios"].append(rep_c)

    # encode_speaker vs upstream GlobalTimbreMemory.forward, and feed-forward check.
    gen = torch.Generator(device="cpu")
    gen.manual_seed(seed + 100)
    spks = torch.randn(1, 256, generator=gen)
    with torch.no_grad():
        up_k, up_v = up.gtm(spks)
        ts_k, ts_v = ts.encode_speaker(spks)
        enc_k_err = _max_abs(up_k, ts_k)
        enc_v_err = _max_abs(up_v, ts_v)
        inp = inputs_a[0]
        out_up, _ = up(inp["x"], torch.ones(1), torch.full((1,), 0.5), cache=None, cond=inp["cond"],
                       spks=spks, offset=0, mask=None, is_inference=True, kv_cache=None, gtm_kv=(up_k, up_v))
        out_ts, _ = ts(inp["x"], torch.ones(1), torch.full((1,), 0.5), inp["cond"], spks, ts_k, ts_v,
                       0, _empty_caches())
        feed_err = _max_abs(out_up, out_ts)
    report["encode_speaker"] = {
        "k_shape": list(ts_k.shape), "v_shape": list(ts_v.shape),
        "k_max_abs_err": enc_k_err, "v_max_abs_err": enc_v_err,
        "one_chunk_output_max_abs_err_using_encoded_kv": feed_err,
    }
    if enc_k_err >= 1e-4 or enc_v_err >= 1e-4 or feed_err >= 1e-4:
        raise AssertionError("encode_speaker mismatch: " + repr(report["encode_speaker"]))

    # Wrong-length cache list must be rejected by the scripted check.
    wrong_len_rejected = False
    try:
        with torch.no_grad():
            ts(inputs_a[0]["x"], torch.ones(1), torch.full((1,), 0.5), inputs_a[0]["cond"],
               inputs_a[0]["spks"], inputs_a[0]["gtm_k"], inputs_a[0]["gtm_v"], 0, _empty_caches()[:7])
    except (RuntimeError, torch.jit.Error):
        wrong_len_rejected = True
    report["wrong_cache_list_length_rejected"] = wrong_len_rejected

    max_out = max(s["max_output_abs_err"] for s in report["scenarios"])
    max_cache = max(s["max_cache_abs_err"] for s in report["scenarios"])
    report["overall_max_output_abs_err"] = max_out
    report["overall_max_cache_abs_err"] = max_cache
    report["tolerance"] = 1e-4
    report["passed"] = bool(max_out < 1e-4 and max_cache < 1e-4 and wrong_len_rejected)
    if not report["passed"]:
        raise AssertionError("verification failed: out=" + repr(max_out) + " cache=" + repr(max_cache))
    return report


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser(description="Export and verify MeanVC2 120ms streaming DiT TorchScript")
    parser.add_argument("--deps", type=Path, default=DEFAULT_DEPS, help="MeanVC2 repository root")
    parser.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR)
    parser.add_argument("--seed", type=int, default=20261219)
    parser.add_argument("--chunks", type=int, default=8)
    parser.add_argument("--export-only", action="store_true")
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()

    torch.set_num_threads(1)
    try:
        torch.set_num_interop_threads(1)
    except RuntimeError:
        pass

    deps = args.deps.resolve()
    out_dir = args.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    out_path = out_dir / MODEL_FILENAME
    config_path = deps / "src" / "config" / "config_120ms_40ms.json"
    ckpt_path = deps / "ckpts" / "pretrained_models" / "meanvc2_120ms_40ms.safetensors"
    _check_config(config_path)

    if not args.verify_only:
        t0 = time.time()
        model = _build_and_load(ckpt_path)
        n_params = sum(p.numel() for p in model.parameters())
        state_keys = list(model.state_dict().keys())
        from safetensors import safe_open
        with safe_open(str(ckpt_path), framework="pt", device="cpu") as f:
            ckpt_keys = list(f.keys())
        if sorted(state_keys) != sorted(ckpt_keys):
            only_model = sorted(set(state_keys) - set(ckpt_keys))
            only_ckpt = sorted(set(ckpt_keys) - set(state_keys))
            raise SystemExit("state_dict/checkpoint key mismatch: model-only=" + repr(only_model)
                             + " ckpt-only=" + repr(only_ckpt))
        scripted = torch.jit.script(model)
        scripted.eval()
        scripted.save(str(out_path))
        print("[export] saved:", out_path)
        print("[export] params:", n_params, "state_dict keys:", len(state_keys),
              "(all matched checkpoint, strict=True)")
        print("[export] seconds:", round(time.time() - t0, 2))

    ts = torch.jit.load(str(out_path), map_location="cpu")
    ts.eval()
    print("[load] reloaded via torch.jit.load:", out_path)

    meta = {
        "artifact": str(out_path),
        "size_bytes": out_path.stat().st_size,
        "sha256": _sha256(out_path),
        "config": str(config_path),
        "checkpoint": str(ckpt_path),
        "interface": "forward(x[1,16,80], t[1], r[1], cond[1,16,256], spks[1,256], gtm_k[1,32,256], gtm_v[1,32,256], offset:int, kv_caches:List[Tensor]) -> (out[1,16,80], new_kv_caches:List[Tensor])",
        "cache_layout": "[k0, v0, k1, v1, k2, v2, k3, v3]; empty sentinel = tensor of shape [0]",
        "cache_kind": "pre-RoPE (unrotated) keys and values, post QK-RMSNorm, trimmed by block_size=4 and capped at (t_p+1)*chunk_size = [36,36,24,24]",
    }
    if not args.export_only:
        report = verify(ts, deps, args.seed, args.chunks)
        report["artifact_meta"] = meta
        with open(out_dir / "verify_report.json", "w", encoding="utf-8") as f:
            json.dump(report, f, indent=2)
        print("[verify] overall max output abs err:", report["overall_max_output_abs_err"])
        print("[verify] overall max cache  abs err:", report["overall_max_cache_abs_err"])
        print("[verify] encode_speaker:", report["encode_speaker"])
        print("[verify] wrong cache list length rejected:", report["wrong_cache_list_length_rejected"])
        for s in report["scenarios"]:
            print("[verify]", s["name"], "out:", s["max_output_abs_err"], "cache:", s["max_cache_abs_err"],
                  "chunks:", s["chunks"], "rows:", len(s["rows"]))
        print("[verify] PASSED tolerance 1e-4:", report["passed"])
    else:
        with open(out_dir / "artifact_meta.json", "w", encoding="utf-8") as f:
            json.dump(meta, f, indent=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
