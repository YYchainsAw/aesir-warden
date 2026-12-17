"""Export complete v4 RL episodes as one JSONL row per model step.

Example: py -3 Scripts/Boss/export_boss_transitions.py Saved boss-steps.jsonl
The reward belongs to the whole step, including a possible rule-controlled
follow-up. The next observation is the next model decision, not the next frame.
Split datasets by episode_id to avoid leaking adjacent observations.
"""
import argparse
from collections import Counter
import json
import math
from pathlib import Path


ACTIONS = {0: "LightAttack", 1: "HeavyAttack", 2: "Defend", 3: "Dodge", 4: "Pursue",
           5: "Disengage", 7: "GapCloserSkill", 8: "UnblockableAreaSkill"}
FOLLOW_UP = {0: 1, 1: 0, 7: 1, 8: 1}
RL = "ReinforcementLearning"


def transitions(data):
    episode, rows = data["episode"], data["decisions"]
    if (episode["policy_source"] != RL or episode["result"] not in {"BossVictory", "BossDefeat"}
            or data["observation_schema_version"] != 4 or not rows
            or "phase_two_at_decision" not in rows[0]):
        return []
    if len(rows) != episode["decision_count"] or len(rows) >= 10000:
        raise ValueError("incomplete or capped episode")
    result = []
    for i, row in enumerate(rows):
        obs = row["observation"]
        if (row["decision_index"] != i or row["policy_source"] != RL
                or row["observation_valid"] is not True or len(obs) != 26
                or not all(math.isfinite(v) for v in obs)
                or not math.isfinite(row["reward"])):
            raise ValueError(f"invalid decision {i}")
        model, actual = row["model_action_id"], row["action_id"]
        if (model not in ACTIONS or actual not in ACTIONS or obs[17 + model] < 0.5
                or row["model_action"] != ACTIONS[model] or row["action"] != ACTIONS[actual]
                or model != row.get("policy_requested_action_id", actual)):
            raise ValueError(f"invalid action or substitution at {i}")
        combo = row.get("phase_combo")
        if combo is not None and (
            combo["source"] != "phase_two_rule" or row["action_result"] != "Accepted"
            or actual not in FOLLOW_UP or FOLLOW_UP[actual] != combo["candidate_id"]
            or ACTIONS[combo["candidate_id"]] != combo["candidate"]
            or combo["world_time_seconds"] < row["action_world_time_seconds"]
        ):
            raise ValueError(f"invalid follow-up at {i}")
        terminal = i == len(rows) - 1
        result.append({
            "episode_id": episode["episode_id"], "decision_index": i, "style_id": episode["style_id"],
            "policy_identifier": episode["policy_identifier"], "observation_schema_version": 4,
            "observation": obs, "phase_two_at_decision": row["phase_two_at_decision"],
            "model_action_id": model, "runtime_action_id": actual, "action_result": row["action_result"],
            "phase_combo": combo, "reward": row["reward"], "terminal": terminal,
            "next_observation": None if terminal else rows[i + 1]["observation"],
        })
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="BossEpisodes directory or a parent containing multiple runs")
    parser.add_argument("output", type=Path, help="new JSONL file")
    args = parser.parse_args()
    paths = (args.root.glob("*.json") if args.root.name == "BossEpisodes"
             else args.root.rglob("BossEpisodes/*.json"))
    seen, counts = set(), Counter()
    # Validate all inputs before publishing a dataset. Never overwrite an existing export.
    lines = []
    for path in sorted(paths):
        try:
            rows = transitions(json.loads(path.read_text(encoding="utf-8-sig")))
            if not rows:
                counts["skipped"] += 1
                continue
            key = rows[0]["episode_id"]
            if key in seen:
                raise ValueError(f"duplicate episode {key}")
            seen.add(key)
            for row in rows:
                lines.append(json.dumps(row, allow_nan=False))
                if row["phase_combo"]:
                    counts[row["phase_combo"]["result"]] += 1
        except (KeyError, ValueError, TypeError) as exc:
            parser.error(f"{path}: {exc}")
    if not lines:
        parser.error("no complete RL episodes with phase telemetry")
    with args.output.open("x", encoding="utf-8", newline="\n") as output:
        for line in lines:
            output.write(line + "\n")
    print(f"episodes={len(seen)} transitions={len(lines)} {dict(counts)}")


if __name__ == "__main__":
    main()
