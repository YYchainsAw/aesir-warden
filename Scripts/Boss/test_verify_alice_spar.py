"""Offline validation of the Alice/solo comparison. No editor or model required."""
import unittest
from pathlib import Path
from unittest.mock import patch

from verify_alice_spar import verify


def fixture(row, alice, seed=7, hit=True):
    return f"""MATCH_SPAR_SEQUENCE_SETUP: round={row} profile=SparBalanced seed={seed} player=P boss=B distance=340 player_hp=150 boss_hp=1000 alice={int(alice)}
MATCH_SPAR_SEQUENCE_START: round={row} episode=id{row}
{"Companion combat GAS hit: target=BP_AesirBoss_C_1 damage=8" if hit else ""}
MATCH_SPAR_SEQUENCE_ROUND: round={row} profile=SparBalanced seed={seed} episode=id{row} initial_episode=id{row} status=terminal result=BossVictory policy_source=ReinforcementLearning policy=model alice={int(alice)}
"""


class AlicePairTests(unittest.TestCase):
    def run_pair(self, first, second, style="fixed_balanced"):
        log = first + second + "MATCH_SPAR_SEQUENCE_END: status=complete attempted=2 terminal=2"
        episodes = [dict(id=f"id{i}", source="ReinforcementLearning", style_id="balanced",
                         requested_style_id="balanced", style_selection_reason=style,
                         result="BossVictory", model_id="model", decisions=8, accepted=8,
                         duration_s=42, damage_received=100) for i in range(2)]
        with patch.object(Path, "glob", return_value=iter(episodes)), patch("verify_alice_spar.read_episode", lambda x: x):
            return verify(log, Path("fixture"))

    def test_team_first(self):
        pair, = self.run_pair(fixture(0, True), fixture(1, False, hit=False))
        self.assertEqual((pair["team"]["alice_damage"], pair["solo"]["alice_damage"]), (8, 0))

    def test_reject_mismatched_or_contaminated_controls(self):
        for solo, team, style in (
            (fixture(0, False, hit=False), fixture(1, True, seed=8), "fixed_balanced"),
            (fixture(0, False, hit=False), fixture(1, True), "mixed_profile"),
            (fixture(0, False), fixture(1, True), "fixed_balanced"),
            (fixture(0, False, hit=False), fixture(1, True, hit=False), "fixed_balanced"),
            (fixture(0, True), fixture(1, True), "fixed_balanced"),
        ):
            with self.subTest(solo=solo, team=team, style=style), self.assertRaises(ValueError):
                self.run_pair(solo, team, style)
