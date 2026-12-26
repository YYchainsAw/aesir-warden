"""Check UE decision telemetry without starting an editor or a policy process."""

import unittest

from collect_d0_comparison import audit_decisions


RL = "ReinforcementLearning"


def decision(**changes):
    row = {
        "decision_index": 0, "policy_source": RL, "observation_schema_version": 4,
        "observation_valid": True, "observation_sequence": 5,
        "observation": [0] * 17 + [1, 0, 0, 0, 0, 0, 0, 0, 1],
        "model_action_id": 0, "model_action": "LightAttack",
        "action_id": 0, "action": "LightAttack", "action_result": "Accepted",
    }
    return {**row, **changes}


class BossDecisionAuditTests(unittest.TestCase):
    def test_approach_uses_original_mask_and_keeps_both_actions(self):
        approach = decision(model_action_id=8, model_action="UnblockableAreaSkill",
                            policy_requested_action_id=8, action_id=4, action="Pursue")
        report = audit_decisions([approach], RL)
        self.assertEqual(report["model_actions"], {"UnblockableAreaSkill": 1})
        self.assertEqual(report["substitutions"], [
            {"sequence": 5, "from": "UnblockableAreaSkill", "to": "Pursue"}])
        approach["observation"][25] = 0
        with self.assertRaises(ValueError):
            audit_decisions([approach], RL)

    def test_legal_model_suggestion_can_be_refused_at_execution(self):
        report = audit_decisions([decision(action_result="Stunned")], RL)
        self.assertEqual(report["action_results"], {"Stunned": 1})

    def test_bt_and_fallback_can_request_but_never_activate_masked_actions(self):
        for source in ("BehaviorTree", "Fallback"):
            row = decision(policy_source=source, action_id=1, action="HeavyAttack", action_result="Busy")
            del row["model_action"], row["model_action_id"]
            self.assertEqual(audit_decisions([row], source)["action_results"], {"Busy": 1})
            row["action_result"] = "Accepted"
            with self.assertRaises(ValueError):
                audit_decisions([row], source)

    def test_rejects_bad_identity_invalid_mask_and_unexplained_substitution(self):
        for row in (decision(action_id=True), decision(action="Dodge"), decision(observation=[0] * 25),
                    decision(observation=[1] * 26), decision(action_id=6, action="UseAbility"),
                    decision(action_id=4, action="Pursue"), decision(model_action_id=-1),
                    decision(action_result="Unknown"), decision(observation_valid=False)):
            with self.subTest(row=row), self.assertRaises(ValueError):
                audit_decisions([row], RL)

    def test_increasing_observations_may_skip_sequences(self):
        audit_decisions([decision(), decision(decision_index=1, observation_sequence=8)], RL)
        with self.assertRaises(ValueError):
            audit_decisions([decision(), decision(decision_index=1)], RL)

    def test_early_fallback_can_have_no_rl_decisions(self):
        self.assertEqual(audit_decisions([], RL)["action_results"], {})


if __name__ == "__main__":
    unittest.main()
