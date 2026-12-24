"""Bake and verify Alice's local expression/gesture combinations before cooking.

Run in AesirWardenEditor after setup_alice_sparrow.py and
setup_companion_exploration.py. Existing animation packages are preserved.
"""
import unreal


ROOT = "/Game/Aesir/Animations/Companions/Alice/"
EXPRESSIONS = ("Bright", "Excited", "Pleased", "Concerned", "Shy", "Teasing", "Serious", "Thoughtful")
FACE = ("C_brow_mid", "L_brow_mid", "R_brow_mid", "L_lip_corner", "R_lip_corner", "L_eye_lid_upper_mid")
BODY = ("root", "pelvis", "head", "hand_l", "hand_r", "bow_base", "foot_l", "foot_r")
OPTIONS = unreal.AnimPoseEvaluationOptions()
OPTIONS.set_editor_property("optional_skeletal_mesh", unreal.load_asset(
    "/Game/ThirdParty/Epic/ParagonSparrow/Characters/Heroes/Sparrow/Meshes/Sparrow"))


def sample(clip, fraction):
    poses = unreal.AnimPoseExtensions
    pose = poses.get_anim_pose_at_time(clip, clip.get_play_length() * fraction, OPTIONS)
    return {bone: poses.get_bone_pose(pose, bone, space).translation
            for bones, space in ((FACE, unreal.AnimPoseSpaces.LOCAL), (BODY, unreal.AnimPoseSpaces.WORLD))
            for bone in bones}


def verify(gesture, expression, base):
    name = f"AS_Alice_{gesture}_{expression}"
    clip = unreal.load_asset(ROOT + "Sparrow/Dialogue/" + name)
    if (not isinstance(clip, unreal.AnimSequence)
            or clip.get_editor_property("skeleton") != base.get_editor_property("skeleton")
            or abs(clip.get_play_length() - base.get_play_length()) > 0.001
            or clip.get_editor_property("enable_root_motion")
            or unreal.AnimationLibrary.get_animation_notify_events(clip)):
        raise RuntimeError(f"Invalid dialogue animation: {name}")
    signature = []
    for fraction in (0, .25, .5, .75, 1):
        reference = sample(base, fraction)
        animated = sample(clip, fraction)
        offsets = {bone: (animated[bone] - reference[bone]).length() for bone in reference}
        if max(offsets[bone] for bone in BODY) > .1:
            raise RuntimeError(f"{name} changed the body gesture at {fraction}")
        if fraction in (0, 1) and max(offsets[bone] for bone in FACE) > .03:
            raise RuntimeError(f"{name} does not return to neutral at {fraction}")
        signature.extend(round(offsets[bone], 2) for bone in FACE)
    if max(signature) < .05:
        raise RuntimeError(f"{name} has no facial motion")
    return tuple(signature)


if not unreal.AesirCompanionAnimationEditorLibrary.create_alice_dialogue_assets():
    raise RuntimeError("Alice dialogue bake failed. See the editor log.")
for gesture in ("Nod", "Agree", "Think", "LookAway"):
    base = unreal.load_asset(ROOT + "Exploration/AS_Alice_" + gesture)
    if len({verify(gesture, expression, base) for expression in EXPRESSIONS}) != len(EXPRESSIONS):
        raise RuntimeError(f"Indistinguishable expressions for {gesture}")
unreal.log("ALICE_DIALOGUE_ASSETS_PASS")
