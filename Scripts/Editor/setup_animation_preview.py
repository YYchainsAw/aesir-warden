"""Build the local preview in AesirWarden_UE59. Run after migrate_preview_sources.py."""
import math
from pathlib import Path
import unreal

LIB = unreal.EditorAssetLibrary
REG = unreal.AssetRegistryHelpers.get_asset_registry()
ROOT = "/Game/Aesir/Animations/"
MAP = "/Game/Aesir/Maps/AnimationPreview"
MESHES = {
    "Player": "/Game/ThirdParty/Epic/ParagonGreystone/Characters/Heroes/Greystone/Skins/Tough/Meshes/Greystone_Tough",
    "Boss": "/Game/ThirdParty/Epic/ParagonKwang/Characters/Heroes/Kwang/Skins/Tier2/Kwang_Manbun_Zombie/Meshes/KwangFrostwalker",
    "Alice": "/Game/ThirdParty/Epic/ParagonSparrow/Characters/Heroes/Sparrow/Meshes/Sparrow",
}
SOURCE = {
    "Player": "/Game/SimpleSwordShieldAnim/Animations",
    "Boss": "/Game/GreatSwordAnimV1/Animation",
    "Alice": "/Game/ParagonSparrow/Characters/Heroes/Sparrow/Animations",
}
DEST = {"Player": ROOT + "Player", "Boss": ROOT + "Enemies/Boss", "Alice": ROOT + "Preview/Alice"}
MANNY = {
    "Player": "/Game/SimpleSwordShieldAnim/Demo/Mannequins/Meshes/SKM_Manny_Simple",
    "Boss": "/Game/GreatSwordAnimV1/DEMO/Character_GreatSword/Mannequins/Meshes/SKM_Manny_Simple",
}


def sequences(folder):
    return {str(d.asset_name): d for d in REG.get_assets_by_path(folder, True)
            if str(d.asset_class_path.asset_name) == "AnimSequence"}


def mesh(role):
    result = unreal.load_asset(MESHES[role])
    if not result:
        raise RuntimeError("Missing character " + role)
    return result


def retarget(role, limit=0):
    source, target = unreal.load_asset(MANNY[role]), mesh(role)
    current = sequences(DEST[role])
    pending = [(name, data) for name, data in sequences(SOURCE[role]).items() if name not in current]
    if not pending:
        return 0
    src_rig, dst_rig = unreal.IKRigDefinition(), unreal.IKRigDefinition()
    rig = unreal.IKRetargeter()
    batch = unreal.IKRetargetBatchOperation
    batch.auto_generate_retarget_assets(source, target, src_rig, dst_rig, rig)
    pending.sort(key=lambda p: ("AttackCombo7_Stage1_Complete" not in p[0], p[0]))
    done = 0
    for name, data in pending[:limit or None]:
        sub = str(data.package_path).split("/")[-1]
        dest = DEST[role] + "/Library/" + sub
        if LIB.does_asset_exist(dest + "/" + name):
            raise RuntimeError("Target already exists: " + name)
        args = unreal.IKRetargetBatchOperationInputs(
            assets_to_retarget=[data], source_mesh=source, target_mesh=target,
            ik_retarget_asset=rig, target_path=dest, use_source_path=False,
            include_referenced_assets=False, overwrite_existing_files=False)
        result = batch.run_batch_retarget(args)
        if len(result) != 1:
            raise RuntimeError("Cannot retarget " + name)
        clip = result[0].get_asset()
        if clip.get_name() != name or clip.get_play_length() <= 0 or clip.get_editor_property("skeleton") != target.get_editor_property("skeleton"):
            raise RuntimeError("Invalid output " + clip.get_path_name())
        if not LIB.save_loaded_asset(clip, False):
            raise RuntimeError("Cannot save " + name)
        done += 1
        if done % 20 == 0:
            unreal.log(f"PREVIEW_RETARGET {role} {done}/{len(pending)}")
    return done


def sparrow(limit=0):
    folder = DEST["Alice"]
    target = mesh("Alice")
    sources = sequences(SOURCE["Alice"])
    existing = sequences(folder)
    created = set()

    def duplicate(name):
        if name in existing:
            return existing[name].get_asset()
        if name in created:
            return unreal.load_asset(folder + "/" + name)
        data = sources[name]
        clip = data.get_asset()
        base = clip.get_editor_property("ref_pose_seq")
        pose = duplicate(base.get_name()) if base and base != clip else None
        out = folder + "/" + name
        if LIB.does_asset_exist(out):
            raise RuntimeError("Name conflict " + out)
        copy = LIB.duplicate_asset(str(data.package_name), out)
        if not copy or not unreal.AesirAnimationPreviewMode.bind_sparrow_preview(copy, target, pose):
            raise RuntimeError("Skeleton hierarchy mismatch on " + name)
        if not LIB.save_loaded_asset(copy, False):
            raise RuntimeError("Cannot save " + name)
        created.add(name)
        return copy

    for name in sorted(sources, key=lambda s: (not s.startswith("RMB_"), s)):
        if name not in existing:
            duplicate(name)
            if limit and len(created) >= limit:
                break
    return len(created)


def validate():
    results = {}
    for role in SOURCE:
        src, dst = sequences(SOURCE[role]), sequences(DEST[role])
        count = {"Player": 178, "Boss": 205, "Alice": 152}[role]
        if len(src) != count or src.keys() - dst.keys():
            raise RuntimeError(f"Missing {role} assets: {list(src.keys() - dst.keys())[:5]}")
        skeleton = mesh(role).get_editor_property("skeleton")
        invalid = []
        for key in src:
            clip = dst[key].get_asset()
            if not clip or clip.get_editor_property("skeleton") != skeleton or clip.get_play_length() <= 0:
                invalid.append(key)
        if invalid:
            raise RuntimeError(f"{role} validation failed: {invalid[:5]}")
        results[role] = count
    systems = [f for f in REG.get_assets_by_path("/Game/SlashTrail_SoftTofu/Niagara", True)
               if str(f.asset_class_path.asset_name) == "NiagaraSystem"]
    if len(systems) != 93:
        raise RuntimeError(f"Expected 93 effects, found {len(systems)}")
    results["Niagara"] = len(systems)
    return results


def build_stage():
    level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    if LIB.does_asset_exist(MAP):
        raise RuntimeError("Existing stage preserved. Load " + MAP + " in the editor.")
    if not level.new_level(MAP, False):
        raise RuntimeError("Unable to create " + MAP)
    world = editor.get_editor_world()
    world.get_world_settings().set_editor_property("default_game_mode", unreal.AesirAnimationPreviewMode.static_class())

    def spawn(kind, label, xyz, yaw=0, pitch=0):
        actor = actors.spawn_actor_from_class(kind, unreal.Vector(*xyz), unreal.Rotator(yaw=yaw, pitch=pitch))
        actor.set_actor_label(label)
        return actor

    def surface(label, rgb):
        path = "/Game/Aesir/Maps/PreviewMaterials"
        if LIB.does_asset_exist(path + "/" + label):
            return unreal.load_asset(path + "/" + label)
        mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            label, path, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        edit = unreal.MaterialEditingLibrary
        edit.set_material_instance_parent(mat, unreal.load_asset("/Engine/BasicShapes/BasicShapeMaterial"))
        edit.set_material_instance_vector_parameter_value(mat, "Color", unreal.LinearColor(*rgb, 1.0))
        edit.set_material_instance_scalar_parameter_value(mat, "Roughness", 0.78)
        edit.update_material_instance(mat)
        if not LIB.save_loaded_asset(mat, False):
            raise RuntimeError(label)
        return mat

    def platform(label, radius, z, mat):
        actor = spawn(unreal.StaticMeshActor, label, (0, 0, z-4))
        component = actor.static_mesh_component
        component.set_static_mesh(unreal.load_asset("/Engine/BasicShapes/Cylinder"))
        component.set_material(0, mat)
        actor.set_actor_scale3d(unreal.Vector(radius/50, radius/50, .08))

    slate = surface("MI_StageSlate", (.052, .078, .106))
    dark = surface("MI_StageDark", (.009, .016, .025))
    trim = surface("MI_StageBrass", (.33, .21, .09))
    platform("Floor", 2500, -2, dark)
    platform("Brass edge", 299, -.75, trim)
    platform("Outer stage", 297, -.5, slate)
    platform("Distance mark", 150, -.25, trim)
    platform("Center", 148.5, 0, slate)

    def sun(label, yaw, pitch, power, color):
        light = spawn(unreal.DirectionalLight, label, (0, 0, 500), yaw, pitch).light_component
        light.set_mobility(unreal.ComponentMobility.MOVABLE)
        light.set_intensity(power)
        light.set_light_color(unreal.LinearColor(*color, 1.0))
        if label != "Key":
            light.set_cast_shadows(False)

    sun("Key", 145, -38, 3.2, (1, .82, .66))
    sun("Fill", -105, -12, 1.7, (.5, .72, 1))
    sun("Rim", -8, -26, 4.5, (.55, .8, 1))
    for role, offset in zip(MESHES, (0, -210, 210)):
        actor = spawn(unreal.SkeletalMeshActor, role, (0, offset, 0), -90)
        actor.set_editor_property("tags", [role])
        component = actor.skeletal_mesh_component
        component.set_skeletal_mesh_asset(mesh(role))
        component.set_editor_property("animation_mode", unreal.AnimationMode.ANIMATION_SINGLE_NODE)

    # Keep a continuous backdrop for the orbit camera, with distance marks on the floor.
    wall = surface("MI_StageWall", (.014, .027, .05))
    cube = unreal.load_asset("/Engine/BasicShapes/Cube")
    def panel(label, yaw, radius, height, width, thickness, z, material):
        theta = math.radians(yaw)
        actor = spawn(unreal.StaticMeshActor, label,
                      (radius*math.cos(theta), radius*math.sin(theta), z), yaw)
        comp = actor.static_mesh_component
        comp.set_static_mesh(cube)
        comp.set_material(0, material)
        comp.set_cast_shadow(False)
        actor.set_actor_scale3d(unreal.Vector(thickness/100, width/100, height/100))
    for i in range(24):
        angle = i * 15
        panel(f"Panel {i:02}", angle, 1750, 2500, 470, 15, 1100, wall)
        panel(f"Rib {i:02}", angle, 1738, 2500, 12, 15, 1100, dark)
        panel(f"Mark {i:02}", angle, 282, .16, 2, 22 if i % 3 == 0 else 9, -.32, trim)
        panel(f"Base {i:02}", angle, 1738, 16, 462, 6, 14, trim)

    idle = {"Player": "AS_SSH_Guard_Loop", "Boss": "A_GreatSwordCombatAnimationV1_Idle_IP",
            "Alice": "Travel_Mode_Idle_BowDown"}
    for actor in actors.get_all_level_actors():
        for role, name in idle.items():
            if actor.actor_has_tag(role):
                actor.skeletal_mesh_component.override_animation_data(
                    sequences(DEST[role])[name].get_asset(), True, False, 0, 1)

    editor.set_level_viewport_camera_info(unreal.Vector(830, 25, 224), unreal.Rotator(yaw=180, pitch=-9))
    actors.set_selected_level_actors([])
    if not level.save_current_level():
        raise RuntimeError("Cannot save preview map")
    return world.get_path_name()


def main():
    project = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()))
    if not (project / "AesirWarden.uproject").is_file():
        raise RuntimeError("Run inside AesirWarden")
    REG.wait_for_completion()
    for role in ("Player", "Boss"):
        retarget(role)
    sparrow()
    unreal.log("PREVIEW_VALID " + str(validate()))
    if not LIB.does_asset_exist(MAP):
        build_stage()


if __name__ == "__main__":
    main()
