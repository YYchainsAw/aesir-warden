"""Run with UE Python in the sibling Animations project before opening AesirWarden."""
import filecmp
from pathlib import Path
import shutil
import unreal as u


def migrate():
    content = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_content_dir()))
    target = content.parents[1] / "AesirWarden_UE59" / "Content"
    if content.parent.name != "Animations" or not (target.parent / "AesirWarden.uproject").is_file():
        raise RuntimeError("Expected sibling Animations and AesirWarden_UE59 projects")
    root = "/Game/ParagonFengMao/Characters/Heroes/FengMao/"
    clips = ["Idle", "Jog_Fwd", "Primary_A", "Primary_B", "Primary_C", "Primary_D",
             "Ultimate_V2",
             "HitReact_Fwd", "Stunned_Loop", "Death_Fwd"]
    queue = [root + "Meshes/FengMao_GDC"] + [root + "Animations/" + clip for clip in clips]
    reg = u.AssetRegistryHelpers.get_asset_registry()
    reg.search_all_assets(True)
    options = u.AssetRegistryDependencyOptions(include_hard_package_references=True,
                                               include_soft_package_references=True)
    packages = set()
    files = []
    while queue:
        package = queue.pop()
        if package in packages or not package.startswith("/Game/"):
            continue
        if not package.startswith("/Game/ParagonFengMao/"):
            raise RuntimeError(f"Review dependency outside the source pack: {package}")
        packages.add(package)
        asset = content / (package[6:] + ".uasset")
        # Primary_A retains a soft preview link to Epic's original, unpublished ArcBlade mesh.
        if package == "/Game/ParagonFengMao/Characters/Heroes/Arcblade/Meshes/ArcBlade" and not asset.exists():
            continue
        if not asset.is_file():
            raise FileNotFoundError(asset)
        for src in asset.parent.glob(asset.stem + ".*"):
            dst = target / src.relative_to(content)
            if not dst.exists():
                files.append((src, dst))
            elif not filecmp.cmp(src, dst, shallow=False):
                raise RuntimeError(f"Refusing to overwrite modified asset {dst}")
        queue.extend(map(str, reg.get_dependencies(package, options) or []))
    for src, dst in files:
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
    u.log(f"Feng Mao: copied {len(files)} files for {len(packages)} packages")


migrate()
