"""Run in UE Python on Main with the local Feng Mao pack installed. Only save encounter actors."""
from pathlib import Path
import shutil
import unreal as u

if not u.get_editor_subsystem(u.LevelEditorSubsystem).load_level("/Game/Main"):
    raise RuntimeError("Unable to load Main")
partition = u.WorldPartitionBlueprintLibrary
partition.load_actors([d.get_editor_property("guid") for d in partition.get_actor_descs()
                       if "Aesir" in str(d.get_editor_property("native_class"))])
ed = u.get_editor_subsystem(u.EditorActorSubsystem)
actors = {a.get_actor_label(): a for a in ed.get_all_level_actors()}
lesson = actors["Aesir Cave Combat Tutorial"]
trainer = actors["Aesir Tutorial Opponent"]
beach = actors["Aesir Beach Practice Actor"]
cls = u.EditorAssetLibrary.load_blueprint_class("/Game/Aesir/Characters/Enemies/FengMao/BP_FengMaoGuard")
if not cls or "BP_AesirBoss_C" not in str(trainer) or "BP_AesirBoss_C" not in str(beach):
    raise RuntimeError("Check the Main actor assignments")
project = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
for a in (lesson, trainer, beach):
    if a.actor_has_tag("Aesir.MatchBoss"):
        raise RuntimeError("Unexpected objective actor")
    rel = a.get_package().get_name().removeprefix("/Game/") + ".uasset"
    backup = project / "Saved" / "FengMaoBackup" / rel
    if not backup.exists():
        backup.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(project / "Content" / rel, backup)

# Navmesh floor positions on the route between the training cave and the drop gate.
posts = [
    ("Cave", 6676, -668, 2545, -135),
    ("Stone Bridge", 9730, 2130, 3340, -150),
    ("Dungeon", 15100, 3200, 4230, -108),
    ("Upper Walk", 17160, 7100, 4500, -105),
]
created = []
for index, (name, x, y, z, yaw) in enumerate(posts):
    label = "Feng Mao - " + name
    if label in actors:
        if actors[label].get_class() != cls:
            raise RuntimeError("Unexpected actor " + label)
        continue
    guard = ed.spawn_actor_from_class(cls, u.Vector(x, y, z + 110), u.Rotator(yaw=yaw))
    if not guard:
        raise RuntimeError(f"Cannot place {label}")
    guard.set_actor_label(label)
    if index == 0:
        guard.set_editor_property("tags", ["Aesir.TutorialOpponent"])
        lesson.set_editor_property("training_opponent", guard)
    created.append(guard)
    u.log(f"FM_PLACED {label} {guard.get_actor_location()} {guard.get_package()}")
if not created:
    u.log("Feng Mao posts already placed")
else:
    # Preserve the original two practice actors in the editor, exclude them from gameplay.
    for old in (trainer, beach):
        old.modify()
        old.set_editor_property("is_editor_only_actor", True)
        old.set_editor_property("hidden", True)
        old.set_editor_property("tags", [t for t in old.tags if str(t) != "Aesir.TutorialOpponent"])
        old.set_actor_enable_collision(False)
        old.set_editor_property("auto_possess_ai", u.AutoPossessAI.DISABLED)
    packages = [a.get_package() for a in created + [lesson, trainer, beach]]
    if not all(pkg.get_name().startswith("/Game/__ExternalActors__/Main/") for pkg in packages):
        raise RuntimeError("Expected external actors")
    if not u.EditorLoadingAndSavingUtils.save_packages(packages, False):
        raise RuntimeError("Failed to save Main encounter actors")
    u.log("FM_PLACED saved")
