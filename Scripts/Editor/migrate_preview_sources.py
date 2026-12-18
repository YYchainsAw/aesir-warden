"""Run in Animations (UE Editor). Recreate the source packs needed by the preview."""
from pathlib import Path
from collections import Counter
import unreal


def migrate():
    source = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir()))
    destination = source.parents[1] / "AesirWarden_UE59" / "Content"
    if source.parent.name != "Animations" or not (destination.parent / "AesirWarden.uproject").is_file():
        raise RuntimeError("Expected Animations and AesirWarden_UE59 as sibling projects")

    registry = unreal.AssetRegistryHelpers.get_asset_registry()
    registry.wait_for_completion()
    registry.scan_paths_synchronous(["/Game/" + name for name in
        ("SimpleSwordShieldAnim", "GreatSwordAnimV1", "ParagonSparrow", "SlashTrail_SoftTofu")], True)
    roots = set()
    assets = {}
    for pack in ("SimpleSwordShieldAnim", "GreatSwordAnimV1", "ParagonSparrow", "SlashTrail_SoftTofu"):
        for item in registry.get_assets_by_path("/Game/" + pack, True, True):
            package = str(item.package_name)
            assets[package] = item
            kind = str(item.asset_class_path.asset_name)
            if pack == "SlashTrail_SoftTofu":
                include = kind in ("NiagaraSystem", "SoundWave")
            else:
                include = ((kind == "AnimSequence" and "/DEMO/" not in package.upper())
                           or str(item.asset_name) == "SKM_Manny_Simple")
            if include:
                roots.add(package)
    if len(roots) != 659:
        raise RuntimeError(f"Expected 659 reviewed inputs, found {len(roots)}. Check the installed packs.")

    options = unreal.AssetRegistryDependencyOptions(
        include_hard_package_references=True, include_soft_package_references=True,
        include_game_package_references=True, include_editor_only_package_references=True)
    seen = set()
    queue = roots.copy()
    while queue:
        key = queue.pop()
        if key in seen:
            continue
        seen.add(key)
        if key in assets:
            queue.update(str(p) for p in registry.get_dependencies(key, options) or []
                         if str(p).startswith('/Game/') and str(p) not in seen)

    # Old preview-mesh soft references point outside these packs, to files absent in the source.
    for key in sorted(seen - assets.keys()):
        if (source / (key[6:] + ".uasset")).exists():
            raise RuntimeError("Unexpected external dependency " + key)
        unreal.log_warning("Unresolved source preview reference " + key)

    # UE 5.9 no longer loads this obsolete UE4 Rig export (not the Sparrow Skeleton).
    legacy_rig = "/Game/ParagonSparrow/Characters/Heroes/Sparrow/Meshes/Orion_Proto_Retarget"
    packages = sorted((seen & assets.keys()) - {legacy_rig})
    def missing():
        return [k for k in packages if not (destination / (k[6:] + ".uasset")).is_file()]

    pending = missing()
    if pending:
        # The dependency set above includes Niagara materials in DemoRoom, but excludes demo maps.
        migration = unreal.MigrationOptions(prompt=False, ignore_dependencies=True,
                                            asset_conflict=unreal.AssetMigrationConflict.SKIP)
        unreal.AssetToolsHelpers.get_asset_tools().migrate_packages(
            pending, destination.as_posix() + "/", migration)
    remaining = missing()
    if remaining:
        raise RuntimeError(f"{len(remaining)} missing packages, first: {remaining[:4]}")
    return dict(Counter(k.split("/")[2] for k in packages))


if __name__ == "__main__":
    unreal.log(str(migrate()))
