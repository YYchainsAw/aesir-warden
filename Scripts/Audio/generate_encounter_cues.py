#!/usr/bin/env python3
"""Render the original encounter sound sources with Python's standard library."""
from __future__ import annotations

import argparse
from array import array
import math
from pathlib import Path
import random
import sys
import wave

RATE = 48000
TAU = math.tau
ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUTPUT = ROOT / "SourceArt" / "Audio" / "Encounter"


def tone(freq: float, time: float) -> float:
    return math.sin(TAU * freq * time)


def envelope(time: float, duration: float, attack: float, release: float) -> float:
    return max(0.0, min(1.0, time / attack, (duration - time) / release))


def wind(duration: float, seed: int, campfire: bool):
    rng = random.Random(seed)
    frames = int(duration * RATE)
    fast = slow = 0.0
    sparks: dict[int, float] = {}
    if campfire:
        for _ in range(75):
            sparks[rng.randrange(1000, frames - 2500)] = rng.uniform(0.008, 0.042)
    crackle = 0.0
    output = []
    for index in range(frames):
        t = index / RATE
        white = rng.uniform(-1.0, 1.0)
        fast += 0.055 * (white - fast)
        slow += 0.006 * (white - slow)
        sway = 0.7 + 0.2 * tone(0.2, t) + 0.12 * tone(0.5, t)
        if campfire:
            crackle += sparks.get(index, 0.0)
            crackle *= 0.994
            sample = sway * (slow * 1.4 + fast * 0.3) + crackle * white
        else:
            sample = sway * (slow * 2.1 + fast * 0.19) + 0.016 * tone(55.0, t) * tone(0.3, t)
        output.append(sample * envelope(t, duration, 0.14, 0.14))
    return output


def combat_pulse(duration: float):
    output = []
    for index in range(int(duration * RATE)):
        t = index / RATE
        beat = int(t / 0.6)
        pulse_t = t % 0.6
        bass_freq = (55.0, 55.0, 49.0, 58.27)[(beat // 4) % 4]
        amp = envelope(pulse_t, 0.6, 0.018, 0.22)
        bass = (tone(bass_freq, pulse_t) + 0.28 * tone(bass_freq * 2.0, pulse_t)) * amp
        drum_t = (t + 0.6) % 1.2
        low_drum = tone(43.0 + 24.0 * math.exp(-35.0 * drum_t), drum_t)
        low_drum *= math.exp(-12 * drum_t) * min(1.0, drum_t / 0.015)
        output.append((0.19 * bass + 0.18 * low_drum) * envelope(t, duration, 0.03, 0.05))
    return output


def combat_cue(break_poise: bool):
    duration = 0.72 if break_poise else 0.42
    rng = random.Random(312 if break_poise else 117)
    output = []
    noise_lp = 0.0
    for index in range(int(duration * RATE)):
        t = index / RATE
        white = rng.uniform(-1.0, 1.0)
        noise_lp += 0.18 * (white - noise_lp)
        if break_poise:
            crack = (white * 0.55 + noise_lp * 2.1) * math.exp(-65.0 * t)
            body = tone(125.0, t) * math.exp(-10.0 * t)
            fragments = (tone(376.0, t) + 0.65 * tone(579.0, t)) * math.exp(-13.0 * t)
            sample = 0.37 * crack + 0.43 * body + 0.13 * fragments
        else:
            ring = (tone(863.0, t) + 0.28 * tone(1409.0, t) + 0.14 * tone(1928.0, t)) * math.exp(-10.5 * t)
            sample = 0.67 * ring + 0.25 * (white - noise_lp) * math.exp(-90.0 * t)
        output.append(sample * envelope(t, duration, 0.006, 0.09))
    return output


def result_cue(victory: bool):
    duration = 1.65 if victory else 1.35
    frequencies = (220.0, 329.63, 392.0) if victory else (196.0, 146.83, 110.0)
    starts = (0.0, 0.14, 0.32)
    output = []
    for index in range(int(duration * RATE)):
        t = index / RATE
        sample = 0.0
        for note, start in zip(frequencies, starts):
            elapsed = t - start
            if elapsed >= 0:
                a = envelope(elapsed, duration - start, 0.045, 0.42) * math.exp(-1.8 * elapsed)
                wave_sum = tone(note, elapsed) + 0.28 * tone(note * 2.0, elapsed) + 0.12 * tone(note * 3.0, elapsed)
                sample += a * wave_sum
        output.append(sample)
    return output


def write_wave(path: Path, samples: list[float], peak_target: float):
    peak = max(abs(sample) for sample in samples)
    scaled = array("h", (round(sample * (peak_target / peak) * 32767.0) for sample in samples))
    if sys.byteorder != "little":
        scaled.byteswap()
    with wave.open(str(path), "wb") as audio:
        audio.setnchannels(1)
        audio.setsampwidth(2)
        audio.setframerate(RATE)
        audio.writeframes(scaled.tobytes())
    return len(samples) / RATE, 20.0 * math.log10(peak_target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    output = parser.parse_args().output
    output.mkdir(parents=True, exist_ok=True)
    assets = (
        ("S_Encounter_Campfire", wind(10.0, 144, True), 0.49),
        ("S_Encounter_Approach", wind(10.0, 250, False), 0.44),
        ("S_Encounter_Combat", combat_pulse(9.6), 0.57),
        ("S_Encounter_PerfectGuard", combat_cue(False), 0.78),
        ("S_Encounter_PoiseBreak", combat_cue(True), 0.8),
        ("S_Encounter_Victory", result_cue(True), 0.67),
        ("S_Encounter_Defeat", result_cue(False), 0.67),
    )
    for name, samples, peak in assets:
        duration, dbfs = write_wave(output / f"{name}.wav", samples, peak)
        print(f"{name}: {duration:.2f}s, peak {dbfs:.2f} dBFS")


if __name__ == "__main__":
    main()
