"""Build Alice's local Sparrow montages and greetings before cooking.

Requires /Game/ParagonSparrow and the existing ThirdParty Alice skeleton.
Run from UE's Execute Python Script after building AesirWardenEditor.
For a standalone check use /Game/Main -game -AesirSparrowSmoke
-ExecCmds="Aesir.Companion.AutonomySmoke".
"""
import unreal


def string_distance(sequence, time):
    poses = unreal.AnimPoseExtensions
    pose = poses.get_anim_pose_at_time(sequence, time, unreal.AnimPoseEvaluationOptions())
    grip, string = [
        poses.get_bone_pose(pose, name, unreal.AnimPoseSpaces.WORLD).translation
        for name in ("bow_base", "bow_string_mid")
    ]
    return (grip - string).length()


if not unreal.AesirCompanionAnimationEditorLibrary.create_alice_sparrow_assets():
    raise RuntimeError("Alice Sparrow asset generation failed. See the editor log.")

root = "/Game/Aesir/Animations/Companions/Alice/Sparrow/"
for shot in ("Primary_Fire_Med", "Primary_Fire_Fast", "Primary_Fire_Slow",
             "R_Ability_Slow_Fire", "R_Ability_Med_Fire"):
    clip = unreal.load_asset(root + "AS_Alice_" + shot)
    before = string_distance(clip, 0.0)
    after = string_distance(clip, 1.0 / 30.0)
    if before - after < 30.0:
        raise RuntimeError(f"{shot} no longer releases on frame 1. Review hit timing.")
    unreal.log(f"Alice {shot} release verified at 30 Hz ({before:.1f} -> {after:.1f} cm)")
for direction in ("Left", "Right", "Bwd"):
    clip = unreal.load_asset(root + "AS_Alice_Jog_" + direction)
    if (not isinstance(clip, unreal.AnimSequence) or clip.get_play_length() < 0.45
            or clip.get_editor_property("additive_anim_type") != unreal.AdditiveAnimationType.AAT_NONE
            or unreal.AnimationLibrary.get_animation_notify_events(clip)):
        raise RuntimeError(f"Invalid standalone Alice step animation for {direction}")
for name in ("Bow_M1", "BowBalance_T1", "BowBalance_Rouge", "Taunt_KickUpDust_M2"):
    clip = unreal.load_asset(root + "AS_Alice_Emote_" + name)
    if (not isinstance(clip, unreal.AnimSequence) or clip.get_play_length() <= 0
            or clip.get_editor_property("enable_root_motion")
            or not clip.get_editor_property("force_root_lock")
            or unreal.AnimationLibrary.get_animation_notify_events(clip)):
        raise RuntimeError(f"Invalid Alice emote {name}")
unreal.log("ALICE_SPARROW_ASSETS_PASS")
