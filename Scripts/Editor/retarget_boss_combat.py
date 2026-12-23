"""Run in the UE 5.9 Python editor after importing the licensed source packs.

Rebuild only missing Kwang clips. The optional GreatSwordAnimV1 pack must
retain its original /Game root. Existing artist edits are left in place.
"""
import unreal


BOSS = "/Game/Aesir/Animations/Enemies/Boss/Combat"
PLAYER = "/Game/Aesir/Animations/Player"
KWANG = ("/Game/ThirdParty/Epic/ParagonKwang/Characters/Heroes/Kwang/Skins/"
         "Tier2/Kwang_Manbun_Zombie/Meshes/KwangFrostwalker")
GREYSTONE = ("/Game/ThirdParty/Epic/ParagonGreystone/Characters/Heroes/Greystone/"
             "Skins/Tough/Meshes/Greystone_Tough")
MANNY = "/Game/GreatSwordAnimV1/DEMO/Character_GreatSword/Mannequins/Meshes/SKM_Manny_Simple"


def retarget(mesh, entries, output):
    library = unreal.EditorAssetLibrary
    pending = [(path, name) for path, name in entries
               if not library.does_asset_exist(output + "/" + name)]
    if not pending:
        return
    source, target = unreal.load_asset(mesh), unreal.load_asset(KWANG)
    if not source or not target:
        raise RuntimeError(f"Required skeletal meshes are {mesh} and {KWANG}")
    src_rig, dst_rig = unreal.IKRigDefinition(), unreal.IKRigDefinition()
    rig = unreal.IKRetargeter()
    batch = unreal.IKRetargetBatchOperation
    batch.auto_generate_retarget_assets(source, target, src_rig, dst_rig, rig)
    for path, name in pending:
        data = library.find_asset_data(path)
        if not data.get_asset():
            raise RuntimeError(f"Missing source animation {path}")
        results = batch.duplicate_and_retarget(
            [data], source, target, rig, path.rsplit("/", 1)[-1], name,
            "", "", output, False, False, False)
        if len(results) != 1:
            raise RuntimeError(f"Expected one retargeted clip for {path}")
        clip = results[0].get_asset()
        if clip.get_name() != name or clip.get_play_length() <= 0:
            raise RuntimeError(f"Unexpected output for {path}")
        if not library.save_loaded_asset(clip, False):
            raise RuntimeError(f"Could not save {name}")
        unreal.log(f"Saved {clip.get_path_name()}")


def retarget_kneel():
    # The matched sword take starts upright. Use the complete one-knee stagger
    # and its matching breathing loop while waiting for the player's input.
    source = "/Game/ParagonSparrow/Characters/Heroes/Sparrow"
    retarget(source + "/Meshes/Sparrow",
             [(source + "/Animations/Stunned_" + part, "AS_Boss_Kneel_" + part)
              for part in ("Start", "Loop")], BOSS + "/Execution")


def main():
    retarget_kneel()
    entries = [(PLAYER + "/Actions/AS_SSH_" + name, "AS_Boss_" + name)
               for name in ("Target_01", "Target_02")]
    entries += [(PLAYER + "/Combat/Reactions/AS_SSH_" + name, "AS_Boss_" + name)
                for name in ("Die_01", "Die_02", "Hurt_Heavy_F", "Hurt_Light_F")]
    retarget(GREYSTONE, entries, BOSS + "/Execution")
    if unreal.EditorAssetLibrary.does_asset_exist(MANNY):
        prefix = "/Game/GreatSwordAnimV1/Animation/IP/A_GreatSwordCombatAnimationV1_AttackCombo"
        retarget(MANNY, [(prefix + str(index) + "_Stage1_Complete_IP", "AS_Boss_" + name)
                         for index, name in ((7, "Reversal"), (2, "Cleave"))], BOSS + "/Attack")
    else:
        unreal.log("Skipping optional GreatSwordAnimV1 sources (Manny mesh absent).")


if __name__ == "__main__":
    main()
