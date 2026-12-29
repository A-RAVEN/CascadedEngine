#!/usr/bin/env python3
"""Generate tiny deterministic royalty-free WAV fixtures & .cue assets for Samples/PhysicsSandbox3D."""
import json
import math
import struct
import wave
from pathlib import Path


def write_mono_wav(path: Path, sample_rate: int, samples: list[float]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sample_rate)
        frames = bytearray()
        for s in samples:
            clamped = max(-1.0, min(1.0, s))
            frames.extend(struct.pack("<h", int(clamped * 32767.0)))
        wf.writeframes(bytes(frames))


def synth_footstep(seed_pitch: float, sr: int = 24000) -> list[float]:
    n = int(sr * 0.11)
    out = []
    state = int(seed_pitch * 9973) & 0xFFFFFFFF
    for i in range(n):
        t = i / sr
        env = math.exp(-t * 36.0)
        # Low thud + deterministic filtered noise click
        thud = math.sin(2.0 * math.pi * (95.0 * seed_pitch * math.exp(-t * 14.0)) * t)
        state = (1664525 * state + 1013904223) & 0xFFFFFFFF
        noise = ((state >> 16) / 32768.0 - 1.0) * 0.35
        out.append((thud * 0.65 + noise) * env * 0.7)
    return out


def synth_jump(sr: int = 24000) -> list[float]:
    n = int(sr * 0.18)
    out = []
    phase = 0.0
    for i in range(n):
        t = i / sr
        freq = 220.0 + 340.0 * (t / 0.18)
        phase += 2.0 * math.pi * freq / sr
        env = math.sin(math.pi * min(1.0, t / 0.18)) * math.exp(-t * 5.0)
        out.append(math.sin(phase) * env * 0.55)
    return out


def synth_box_impact(sr: int = 24000) -> list[float]:
    n = int(sr * 0.16)
    out = []
    for i in range(n):
        t = i / sr
        env = math.exp(-t * 24.0)
        wood = (
            math.sin(2.0 * math.pi * 165.0 * t) * 0.55
            + math.sin(2.0 * math.pi * 310.0 * t) * 0.30
            + math.sin(2.0 * math.pi * 520.0 * t) * 0.15
        )
        out.append(wood * env * 0.75)
    return out


def write_cue(path: Path, asset_guid: str, data: dict) -> None:
    payload = {
        "assetGuid": asset_guid,
        "type": "audio.sound-cue",
        "version": 1,
        "data": data,
    }
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def main() -> int:
    audio_dir = Path(__file__).resolve().parent / "CAResources" / "Audio"
    audio_dir.mkdir(parents=True, exist_ok=True)

    write_mono_wav(audio_dir / "Footstep1.wav", 24000, synth_footstep(1.00))
    write_mono_wav(audio_dir / "Footstep2.wav", 24000, synth_footstep(1.12))
    write_mono_wav(audio_dir / "Jump.wav", 24000, synth_jump())
    write_mono_wav(audio_dir / "BoxImpact.wav", 24000, synth_box_impact())

    write_cue(
        audio_dir / "Footstep.cue",
        "a1000000-0000-4000-8000-000000000001",
        {
            "Clips": ["Audio/Footstep1.wav", "Audio/Footstep2.wav"],
            "Bus": "Sfx",
            "Volume": 0.45,
            "VolumeJitter": 0.06,
            "Pitch": 1.0,
            "PitchJitter": 0.08,
            "Loop": False,
            "Spatial": True,
            "AllowVirtualize": True,
            "MinDistance": 1.5,
            "MaxDistance": 25.0,
            "Attenuation": "Inverse",
            "Priority": 5,
            "CooldownSeconds": 0.22,
            "MaxInstances": 4,
            "ReverbSend": 0.12,
        },
    )
    write_cue(
        audio_dir / "Jump.cue",
        "a1000000-0000-4000-8000-000000000002",
        {
            "Clips": ["Audio/Jump.wav"],
            "Bus": "Sfx",
            "Volume": 0.55,
            "VolumeJitter": 0.04,
            "Pitch": 1.0,
            "PitchJitter": 0.05,
            "Loop": False,
            "Spatial": True,
            "AllowVirtualize": True,
            "MinDistance": 1.5,
            "MaxDistance": 30.0,
            "Attenuation": "Inverse",
            "Priority": 12,
            "CooldownSeconds": 0.15,
            "MaxInstances": 2,
            "ReverbSend": 0.15,
        },
    )
    write_cue(
        audio_dir / "BoxImpact.cue",
        "a1000000-0000-4000-8000-000000000003",
        {
            "Clips": ["Audio/BoxImpact.wav"],
            "Bus": "Sfx",
            "Volume": 0.65,
            "VolumeJitter": 0.08,
            "Pitch": 1.0,
            "PitchJitter": 0.10,
            "Loop": False,
            "Spatial": True,
            "AllowVirtualize": True,
            "MinDistance": 1.5,
            "MaxDistance": 30.0,
            "Attenuation": "Inverse",
            "Priority": 10,
            "CooldownSeconds": 0.10,
            "MaxInstances": 6,
            "ReverbSend": 0.18,
        },
    )
    print(f"Generated procedural audio fixtures in {audio_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
