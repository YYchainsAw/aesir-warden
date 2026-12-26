"""Bake and verify Alice's local expression/gesture combinations before cooking.

Run in AesirWardenEditor after setup_alice_sparrow.py and
setup_companion_exploration.py. Pass -AesirRebakeDialogue to refresh the face
tracks of compatible generated combinations. Source gestures are preserved.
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
    if expression in ("Bright", "Pleased"):
        ref, pose = sample(base, .5), sample(clip, .5)
        for corner in ("L_lip_corner", "R_lip_corner"):
            if (pose[corner] - ref[corner]).length() < .80:
                raise RuntimeError(f"{name} smile is too subtle at {corner}")
    return tuple(signature)


def verify_wave(base):
    # Compare fingertips as well as wrist height to catch a raised but static arm.
    def position(time, bone, space=unreal.AnimPoseSpaces.WORLD):
        pose = unreal.AnimPoseExtensions.get_anim_pose_at_time(base, time, OPTIONS)
        return unreal.AnimPoseExtensions.get_bone_pose(pose, bone, space).translation

    for t in (.84, 1.16, 1.48):
        if position(t, "hand_r").z < position(t, "upperarm_r").z:
            raise RuntimeError("Wave did not lift the free hand to shoulder height")
    a, b, c = (position(t, "middle_03_r").x for t in (.84, 1.16, 1.48))
    if min(a - b, c - b) < 8:
        raise RuntimeError(f"Insufficient right-hand wave travel {a}, {b}, {c}")
    # The bow follows the breathing torso. Its grip must stay fixed in hand space.
    for t in (0., .45, .84, 1.16, 1.48, 2., base.get_play_length()):
        for bone in ("foot_l", "foot_r", "bow_base"):
            space = unreal.AnimPoseSpaces.LOCAL if bone == "bow_base" else unreal.AnimPoseSpaces.WORLD
            if (position(t, bone, space) - position(0., bone, space)).length() > .1:
                raise RuntimeError(f"Wave displaced {bone} at {t}")
    for bone in ("upperarm_r", "lowerarm_r", "hand_r", "middle_01_r"):
        def rotation(t):
            pose = unreal.AnimPoseExtensions.get_anim_pose_at_time(base, t, OPTIONS)
            return unreal.AnimPoseExtensions.get_bone_pose(pose, bone, unreal.AnimPoseSpaces.LOCAL).rotation
        if rotation(0.).angular_distance(rotation(base.get_play_length())) > .02:
            raise RuntimeError(f"Wave failed to settle at {bone}")
    unreal.log(f"ALICE_WAVE_PASS fingertip travel {a-b:.1f} / {c-b:.1f} cm")


if not unreal.EditorAssetLibrary.does_asset_exist(ROOT + "Exploration/AS_Alice_Wave"):
    if not unreal.AesirCompanionAnimationEditorLibrary.create_companion_exploration_assets():
        raise RuntimeError("Could not bake the right-hand wave")
if not unreal.AesirCompanionAnimationEditorLibrary.create_alice_dialogue_assets():
    raise RuntimeError("Alice dialogue bake failed. See the editor log.")
for gesture in ("Nod", "Agree", "Think", "LookAway", "Wave"):
    base = unreal.load_asset(ROOT + "Exploration/AS_Alice_" + gesture)
    if gesture == "Wave":
        verify_wave(base)
    if len({verify(gesture, expression, base) for expression in EXPRESSIONS}) != len(EXPRESSIONS):
        raise RuntimeError(f"Indistinguishable expressions for {gesture}")
unreal.log("ALICE_DIALOGUE_ASSETS_PASS")
