"""Shared launch settings and episode reporting for Boss verification runs."""
from __future__ import annotations

from collections import Counter
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import statistics


PROJECT_ROOT = Path(__file__).resolve().parents[2]
# Keep unfocused offscreen runs ticking at gameplay rates (the project's
# HWRT Lumen defaults dropped background runs to ~5 FPS on a laptop GPU).
OFFSCREEN_EXEC_CMDS = ",".join((
    "DisableAllScreenMessages",
    "t.IdleWhenNotForeground 0",
    "t.MaxFPS 60",
    "r.VSync 0",
    "r.Lumen.HardwareRayTracing 0",
    "sg.GlobalIlluminationQuality 0",
    "sg.ReflectionQuality 0",
    "sg.ShadowQuality 0",
    "sg.EffectsQuality 0",
    "sg.PostProcessQuality 0",
    "r.ScreenPercentage 50",
))
ACTION_NAMES = {
    0: "LightAttack",
    1: "HeavyAttack",
    2: "Defend",
    3: "Dodge",
    4: "Pursue",
    5: "Disengage",
    6: "UseAbility",
    7: "GapCloserSkill",
    8: "UnblockableAreaSkill",
}


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def extract_kv(line: str) -> dict[str, str]:
    return dict(re.findall(r"([a-zA-Z0-9_]+)=([^\s]+)", line))


def read_episode_telemetry(
    episode_id: str,
    telemetry_dir: Path | None = None,
    include_decisions: bool = False,
) -> dict | None:
    base_dir = telemetry_dir or (PROJECT_ROOT / "Saved/AesirTelemetry/BossEpisodes")
    path = base_dir / f"{episode_id}.json"
    if not path.is_file():
        return None
    raw = json.loads(path.read_text(encoding="utf-8-sig"))
    summary = raw.get("episode", {})
    decisions = raw.get("decisions", [])
    action_counts = Counter(int(d.get("action_id", -1)) for d in decisions if d.get("action_id") is not None)
    eval_ms = [float(d.get("policy_evaluation_milliseconds", 0.0)) for d in decisions]
    result = {
        "file": str(path),
        "schema_version": raw.get("observation_schema_version"),
        "summary": summary,
        "decision_rows": len(decisions),
        "action_counts": {ACTION_NAMES.get(k, str(k)): v for k, v in sorted(action_counts.items())},
        "use_ability_count": action_counts.get(6, 0),
        "mean_policy_eval_ms": round(statistics.mean(eval_ms), 3) if eval_ms else 0.0,
        "max_policy_eval_ms": round(max(eval_ms), 3) if eval_ms else 0.0,
    }
    if include_decisions:
        result["decisions"] = decisions
    return result


def read_retry_episodes(markers: list[str], telemetry_dir: Path | None = None) -> list[dict]:
    episodes = []
    for line in markers:
        if "MATCH_RETRY_SMOKE_EPISODE:" not in line:
            continue
        fields = extract_kv(line)
        episode_id = fields.get("episode")
        episodes.append({
            "round": fields.get("round"),
            "episode": episode_id,
            "policy": fields.get("policy"),
            "style": fields.get("style"),
            "telemetry": read_episode_telemetry(episode_id, telemetry_dir=telemetry_dir) if episode_id else None,
        })
    return episodes
