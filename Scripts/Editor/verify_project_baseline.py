"""Read-only dependency/default audit. Run with Unreal's PythonScriptPlugin."""
import json
import os
from pathlib import Path
import unreal

root = Path(unreal.Paths.project_dir()).resolve()
output = Path(os.environ.get("AESIR_BASELINE_AUDIT_OUTPUT", str(root / "Saved/Baseline/AssetAudit.json")))
assets = [
    "/Game/Aesir/Framework/BP_AesirGameMode",
    "/Game/Aesir/Framework/BP_AesirPlayerController",
    "/Game/Aesir/Framework/Flow/BP_AesirCampfireStart",
    "/Game/Aesir/Characters/Player/BP_AesirPlayerCharacter",
    "/Game/Aesir/Characters/Enemies/BP_AesirBoss",
    "/Game/Aesir/Characters/Companions/BP_AliceCompanion",
    "/Game/Aesir/AI/Boss/BP_AesirBossAIController",
    "/Game/Aesir/AI/Boss/BT_AesirBoss",
    "/Game/Aesir/AI/Boss/BB_AesirBoss",
]
results = []
for asset in assets:
    obj = unreal.load_asset(asset)
    results.append({"asset": asset, "loaded": obj is not None, "class": obj.get_class().get_name() if obj else None})

controller_class = unreal.EditorAssetLibrary.load_blueprint_class("/Game/Aesir/AI/Boss/BP_AesirBossAIController")
# The controller's serialized map can retain enum keys removed from native code.
# Only the eight executable schema-4 actions may have an ability (6 is reserved).
action = unreal.AesirBossAction
expected_abilities = {
    action.LIGHT_ATTACK: "GA_Boss_LightAttack",
    action.HEAVY_ATTACK: "GA_Boss_HeavyAttack",
    action.DEFEND: "GA_Boss_Defend",
    action.DODGE: "GA_Boss_Dodge",
    action.PURSUE: "Movement/GA_Boss_Pursue",
    action.DISENGAGE: "Movement/GA_Boss_Disengage",
    action.GAP_CLOSER_SKILL: "GA_Boss_GapCloser",
    action.UNBLOCKABLE_AREA_SKILL: "GA_Boss_UnblockableArea",
}
defaults = {}
bindings_valid = False
if controller_class:
    default = unreal.get_default_object(controller_class)
    try:
        component = default.get_editor_property("boss_action_component")
        bindings = component.get_editor_property("action_abilities")
        defaults["action_abilities"] = {str(k): v.get_path_name() if v else None for k, v in bindings.items()}
        bindings_valid = len(bindings) == len(expected_abilities) and all(
            bindings[k] and bindings[k].get_path_name() ==
            f"/Game/Aesir/Abilities/Enemies/Boss/{asset}.{asset.split('/')[-1]}_C"
            for k, asset in expected_abilities.items())
    except Exception as exc:
        defaults["action_abilities_error"] = str(exc)
    for field in ["bUseReinforcementLearningPolicy", "BossBehaviorTree"]:
        try:
            value = default.get_editor_property(field)
            defaults[field] = value.get_path_name() if isinstance(value, unreal.Object) else value
        except Exception as exc:
            defaults[field] = {"error": str(exc)}

report = {
    "project": str(root),
    "assets": results,
    "boss_controller_defaults": defaults,
    "main_present": (root / "Content/Main.umap").is_file(),
    "main_external_actors": len(list((root / "Content/__ExternalActors__/Main").rglob("*.uasset"))),
    "main_external_objects": len(list((root / "Content/__ExternalObjects__/Main").rglob("*.uasset"))),
    "assets_saved": False,
    "runtime_play_started": False,
}
report["passed"] = (report["main_present"] and all(item["loaded"] for item in results)
                    and bindings_valid
                    and defaults.get("bUseReinforcementLearningPolicy") is False
                    and defaults.get("BossBehaviorTree") == "/Game/Aesir/AI/Boss/BT_AesirBoss.BT_AesirBoss")
output.parent.mkdir(parents=True, exist_ok=True)
output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
if not report["passed"]:
    raise RuntimeError("BASELINE_ASSET_AUDIT_FAIL: " + str(output))
unreal.log("BASELINE_ASSET_AUDIT_PASS: " + str(output))
