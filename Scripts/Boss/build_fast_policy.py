"""Export the project's pinned SB3 actors and build a CPU-only Windows helper."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from fast_policy import select_action

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SOURCE = ROOT / "ThirdParty/BossPolicy/Windows"
FAST = SOURCE.with_name("WindowsFast")
MANIFEST = "release-manifest.json"
EXE = "aesir-boss-policy.exe"
SOURCE_HASH = "91b034ff8fffb6c117322598723c3a83e33475d2811f1d911d559f7df2292763"


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def export(work, evidence):
    import numpy as np
    import torch
    from sb3_contrib import MaskablePPO

    torch.set_num_threads(1)
    if sha(SOURCE / MANIFEST) != SOURCE_HASH:
        raise ValueError("Expected the pinned sim007 three-style release")
    source = json.loads((SOURCE / MANIFEST).read_text(encoding="utf-8"))
    archives = {sha(p): p for p in (SOURCE / "_internal/models/rl/boss/deployment").glob("*.zip")}
    styles = source["styles"]
    actors = {}
    # Include real observations, every availability mask, locked states and continuous features.
    observations = []
    for path in sorted(evidence.rglob("*.json")):
        episode = json.loads(path.read_text(encoding="utf-8-sig"))
        if episode.get("observation_schema_version") == 4:
            observations.extend(row["observation"] for row in episode["decisions"])
    real = len(observations)
    rng = np.random.default_rng(20261214)
    probes = rng.random((4096, 26), dtype=np.float32)
    probes[:, 17:] = (np.arange(len(probes))[:, None] >> np.arange(9)) & 1
    batch = np.asarray(observations + probes.tolist(), dtype=np.float32)
    masks = batch[:, 17:] >= 0.5
    masks[:, 6] = False
    allowed = masks.any(axis=1)
    for style, meta in styles.items():
        model = MaskablePPO.load(archives[meta["model_sha256"]], device="cpu")
        policy = model.policy
        net = policy.mlp_extractor.policy_net
        if ([type(x) for x in net] != [torch.nn.Linear, torch.nn.Tanh] * 2
                or type(policy.action_net) is not torch.nn.Linear):
            raise ValueError("Unsupported PPO architecture")
        layers = [(layer.weight.tolist(), layer.bias.tolist()) for layer in (net[0], net[2], policy.action_net)]
        actors[style] = layers
        expected, _ = model.predict(batch[allowed], deterministic=True, action_masks=masks[allowed])
        actual = [select_action(layers, row) for row in batch.tolist()]
        if any((a is not None) != bool(valid) for a, valid in zip(actual, allowed)):
            raise ValueError("Locked state mismatch")
        np.testing.assert_array_equal([a for a in actual if a is not None], expected)
        print(f"{style}: {len(batch)} masked decisions match ({real} recorded)", flush=True)
    # Both metadata and weights live inside the hashed exe, never in a mutable runtime sidecar.
    (work / "frozen_actors.py").write_text(f"STYLES = {styles!r}\nACTORS = {actors!r}\n", encoding="utf-8")
    return dict(format=source["format"], source_commit=source["source_commit"],
                source_manifest_sha256=SOURCE_HASH, model=source["model"], styles=styles,
                actor_runtime="python-stdlib-tanh-v1", runtime_source_sha256=sha(HERE / "fast_policy.py"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--builder", type=Path, required=True, help="Clean Python 3.11 with PyInstaller only")
    parser.add_argument("--episodes", type=Path, default=ROOT / "Saved/AesirTelemetry/BossEpisodes")
    parser.add_argument("--output", type=Path, default=FAST)
    args = parser.parse_args()
    if args.output.exists():
        parser.error("Choose a new directory for this release")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        manifest = export(work, args.episodes)
        subprocess.run([str(args.builder.resolve()), "-m", "PyInstaller", "--onedir", "--noupx",
                        "--log-level", "WARN", "--name", Path(EXE).stem, "--paths", str(work),
                        str(HERE / "fast_policy.py")], cwd=work, check=True,
                       env=dict(os.environ, PYTHONHASHSEED="0", SOURCE_DATE_EPOCH="1797206400"))
        bundle = work / "dist" / Path(EXE).stem
        (bundle / MANIFEST).write_bytes(json.dumps(manifest, indent=2, sort_keys=True).encode())
        shutil.copytree(SOURCE / "third-party-licenses", bundle / "third-party-licenses")
        shutil.copytree(bundle, args.output)
        print("Review and pin the executable and manifest hashes for this release:")
        print(sha(bundle / EXE), sha(bundle / MANIFEST), sep="\n")


if __name__ == "__main__":
    main()
