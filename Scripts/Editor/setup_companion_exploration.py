"""Bake and verify Alice's local exploration clips before cooking.

Build AesirWardenEditor, then run via Execute Python Script or with
-run=pythonscript -script=<absolute path to this file>. Requires Sparrow idle,
AS_Alice_Land and the Greystone AS_SSH walk, jog and sit animations. Generated
sequences are ignored by Git. Existing assets are checked and preserved.

Test with /Game/Main -AesirGestureSmoke -ExecCmds=Aesir.MainRoute.Smoke
and add -AesirFollowWalk to test both gaits on the path to the tutorial.
"""
import unreal


def sample_pose(sequence, fraction):
    poses = unreal.AnimPoseExtensions
    pose = poses.get_anim_pose_at_time(
        sequence, sequence.get_play_length() * fraction, unreal.AnimPoseEvaluationOptions()
    )
    return {
        bone: poses.get_bone_pose(pose, bone, unreal.AnimPoseSpaces.WORLD).translation
        for bone in ("root", "pelvis", "clavicle_l", "hand_l", "hand_r", "foot_l", "foot_r", "head")
    }


def validate_clip(name):
    path = f"/Game/Aesir/Animations/Companions/Alice/Exploration/AS_Alice_{name}"
    sequence = unreal.load_asset(path)
    if not isinstance(sequence, unreal.AnimSequence) or sequence.get_play_length() < 0.5:
        raise RuntimeError(f"Missing or invalid Alice animation {path}")
    samples = [sample_pose(sequence, frame / 16) for frame in range(17)]
    for sample in samples:
        if sample["root"].length() > 0.1:
            raise RuntimeError(f"{name} has root movement")
        if name not in ("Sit", "Rise", "Rest", "Walk", "Jog"):
            if max(sample["hand_l"].z, sample["hand_r"].z) > sample["clavicle_l"].z - 15:
                raise RuntimeError(f"{name} still uses the aiming pose")
            if (sample["pelvis"] - samples[0]["pelvis"]).length() > 1.0:
                raise RuntimeError(f"{name} moved the standing pose")
    if name in ("Walk", "Jog"):
        stride = [p["foot_l"].y - p["foot_r"].y for p in samples]
        if min(stride) > -45 or max(stride) < 45:
            raise RuntimeError(f"{name} failed to alternate the feet")
        if any(max(p["hand_l"].z, p["hand_r"].z) >= p["clavicle_l"].z for p in samples):
            raise RuntimeError(f"{name} left Alice aiming")
    if name == "Rest" and any(not 12 <= p["pelvis"].z <= 26 for p in samples):
        raise RuntimeError("Unexpected height in the seated loop")
    unreal.log(f"ALICE_GESTURE_CHECK {name} duration={sequence.get_play_length():.3f}")
    return samples


if not unreal.AesirCompanionAnimationEditorLibrary.create_companion_exploration_assets():
    raise RuntimeError("Unable to create Alice exploration gestures")
clips = {name: validate_clip(name) for name in (
    "Relaxed", "Nod", "Agree", "Think", "LookAway", "LookAround",
    "GlanceLeft", "GlanceRight", "NodLeft", "NodRight",
    "Walk", "Jog", "Sit", "Rest", "Rise",
)}
for previous, following in (("Sit", "Rest"), ("Rest", "Rise"), ("Rest", "Rest"),
                            ("Walk", "Walk"), ("Jog", "Jog")):
    for bone, end in clips[previous][-1].items():
        if (end - clips[following][0][bone]).length() > 3:
            raise RuntimeError(f"Discontinuous {bone} between {previous} and {following}")
unreal.log("ALICE_EXPLORATION_ASSETS_PASS")
