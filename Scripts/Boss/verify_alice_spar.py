"""Verify matched solo/Alice rounds from Aesir.Match.RetrySmoke SparSequence.

Use -AesirBossPolicy=RL -AesirBossManaged -AesirBossStyleSelection=FixedBalanced
-AesirSparSequence=SparBalanced:7,SparBalanced:7:Alice,SparCounter:11:Alice,SparCounter:11
-AesirSkipRetryScreenshots in a fresh -UserDir, then pass the log and UserDir here.
"""
import argparse
import json
from pathlib import Path

from collect_d0_comparison import TERMINAL, fields, number, one, read_episode, same, selected, setup


def verify(log: str, user_dir: Path) -> list[dict]:
    lines = log.splitlines()
    end = fields(one(selected(lines, "MATCH_SPAR_SEQUENCE_END"), "sequence end"))
    starts = [i for i, line in enumerate(lines) if "MATCH_SPAR_SEQUENCE_SETUP:" in line]
    if not starts or len(starts) % 2 or selected(lines, "MATCH_RETRY_SMOKE_FAIL"):
        raise ValueError("expected complete pairs of sparring rounds")
    same(end, {"status": "complete", "attempted": str(len(starts)), "terminal": str(len(starts))}, "end")
    episodes = {ep["id"]: ep for ep in map(read_episode, (user_dir / "Saved/AesirTelemetry/BossEpisodes").glob("*.json"))}
    pairs = []
    for index, offset in enumerate(starts):
        section = lines[offset:starts[index + 1] if index + 1 < len(starts) else len(lines)]
        initial = fields(lines[offset])
        placement = setup(lines[offset])
        start = fields(one(selected(section, "MATCH_SPAR_SEQUENCE_START"), "episode start"))
        result = fields(one(selected(section, "MATCH_SPAR_SEQUENCE_ROUND"), "episode result"))
        same(start, {"round": str(index)}, "start")
        same(initial, {"round": str(index)}, "setup")
        same(result, {**{k: initial[k] for k in ("round", "profile", "seed", "alice")},
                      "episode": start["episode"], "initial_episode": start["episode"],
                      "status": "terminal", "policy_source": "ReinforcementLearning"}, "round")
        ep = episodes.pop(start["episode"])
        same(ep, {"source": "ReinforcementLearning", "style_id": "balanced",
                  "requested_style_id": "balanced", "style_selection_reason": "fixed_balanced",
                  "result": result["result"], "model_id": result["policy"]}, "episode")
        if ep["result"] not in TERMINAL or not ep["accepted"] or initial["alice"] not in ("0", "1"):
            raise ValueError("round lacks a natural result, accepted decision or team label")
        hits = [fields(line) for line in selected(section, "Companion combat GAS hit")]
        damage = sum(number(h["damage"]) for h in hits if h["target"].startswith("BP_AesirBoss_"))
        team = initial["alice"] == "1"
        if (team and not damage) or (not team and hits):
            raise ValueError(f"companion participation mismatch in round {index}")
        match = {"profile": initial["profile"], "seed": int(initial["seed"]),
                 "model": ep["model_id"], "placement": placement}
        if index % 2 == 0:
            pairs.append({"match": match})
        role = "team" if team else "solo"
        if match != pairs[-1]["match"] or role in pairs[-1]:
            raise ValueError("pair must differ only in Alice participation")
        pairs[-1][role] = {"result": ep["result"], "seconds": round(ep["duration_s"], 2),
                            "decisions": ep["decisions"], "boss_damage_taken": ep["damage_received"],
                            "alice_damage": round(damage, 2), "team_hits": len(selected(section, "ALICE_TEAM_HIT"))}
    if episodes:
        raise ValueError("unexpected episodes in UserDir")
    return pairs


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("user_dir", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(verify(args.log.read_text(encoding="utf-8-sig", errors="replace"), args.user_dir), indent=2))
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.error(str(error))
