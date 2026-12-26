"""Verify Main result flows and combat feedback in a cooked Windows Development package."""

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[2]
FEEDBACK = {
    "Combo": ("Aesir.Player.ComboSmoke", "PLAYER_COMBO_SMOKE_", "PASS: cases=15 "),
    "BossHUD": ("Aesir.HUD.Smoke", "HUD_MAIN_SMOKE_", "PASS: real WBP_CombatHUD viewport_count=1;"),
    "GuardAudio": ("Aesir.Match.Smoke Victory", "MATCH_MAIN_SMOKE_", "PASS: case=Victory "),
}


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def combo_checks(text):
    expected = {f"H{kind}{ms}" for kind in "HL" for ms in (100, 200, 300, 400)}
    expected.update(("LL033", "LL100", "LH200", "HH200_Guard", "HH200_Evade", "Light_HitStop", "HH200_HitStop"))
    sounds = {"A": "Combat/Boss/S_Boss_Heavy", "B": "Combat/Alice/S_Alice_Basic"}
    contact = {"Light_HitStop": sounds["B"], "HH200_HitStop": sounds["A"]}
    cases = {}
    start = 0
    for match in re.finditer(r"PLAYER_COMBO_SMOKE_CASE_PASS: case=(\w+) .*?steps=(\d+)", text):
        name, steps = match.groups()
        block = text[start:match.start()]
        start = match.end()
        # Check each case separately so a missing swing cannot offset an extra cue elsewhere.
        types = re.findall(rf"PLAYER_COMBO_SMOKE_EVENT: case={name} event=step .*?montage=AM_Player_Attack_([AB])_", block)
        swings = re.findall(r"Encounter audio cue: cue=(\S+)_Windup ", block)
        impacts = re.findall(r"Encounter audio cue: cue=(\S+)_Impact ", block)
        hits = sum(float(before) > float(after) for before, after in re.findall(
            r"GAS hit: target=\S+ Health=([\d.]+)->([\d.]+)", block))
        hit_ok = not hits and not impacts
        if name in contact:
            hit_ok = (hits > 0 and impacts == [contact[name]] * hits
                      and f"PLAYER_COMBO_SMOKE_CONTACT: case={name} " in block)
        cases[name] = {"steps": int(steps), "swings": len(swings), "hits": hits, "impacts": len(impacts),
                       "passed": name not in cases and len(types) == int(steps) > 0
                                 and swings == [sounds[t] for t in types] and hit_ok}
    # The companion can walk into range while the player tries combos at the campfire.
    ally_hits = len(re.findall(r"GAS hit: target=BP_AliceCompanion\S*", text))
    return {"combo_cases": cases, "ally_hits": ally_hits,
            "passed": not ally_hits and set(cases) == expected and all(c["passed"] for c in cases.values())}


def feedback_checks(case, text, user_dir):
    if case == "Combo":
        return combo_checks(text)
    if case == "GuardAudio":
        # Block and perfect guard share one asset. The three resolved outcomes have distinct mixes.
        cues = re.findall(r"Encounter audio cue: cue=(S_Encounter_(?:PerfectGuard|PoiseBreak)) .*?"
                          r"pitch=([\d.]+) gain=([\d.]+)", text)
        expected = [("S_Encounter_PerfectGuard", "0.720", "0.32"),
                    ("S_Encounter_PerfectGuard", "1.000", "0.56"),
                    ("S_Encounter_PoiseBreak", "1.230", "0.53")]
        return {"guard_cues": cues, "passed": cues == expected}
    preview = user_dir / "Saved/HUD/Preview"
    images = (preview / f"{name}.png" for name in ("Menu", "Gameplay", "VitalsAndBoss", "PoiseBreak"))
    sizes = {str(p): p.stat().st_size if p.is_file() else 0 for p in images}
    restored = any("HUD_MAIN_SMOKE_PASS:" in line and "boss=real;" in line and "poise_recovered=true;" in line
                   and "player_attributes_restored=true;" in line for line in text.splitlines())
    return {"screenshot_bytes": sizes, "restored": restored, "passed": restored and all(sizes.values())}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, default=ROOT / "Saved/Builds/WindowsBT",
                        help="Staged Windows directory containing AesirWarden/Binaries/Win64.")
    cases = parser.add_mutually_exclusive_group()
    cases.add_argument("--only", choices=("Victory", "Defeat", "Retry", "MenuQuit", "VictoryQuit", "DefeatQuit", "BTCombat",
                                        "Checkpoint", "CheckpointFromBeginning", "FollowWalk", *FEEDBACK))
    cases.add_argument("--quit", action="store_true", help="Verify the menu and both result Quit buttons")
    args = parser.parse_args()
    package = args.package.resolve()
    executable = package / "AesirWarden/Binaries/Win64/AesirWarden.exe"
    paks = package / "AesirWarden/Content/Paks"
    if not executable.is_file():
        parser.error(f"Packaged game executable not found: {executable}")
    if not paks.is_dir() or not any(paks.iterdir()):
        parser.error(f"Packaged Content/Paks directory is missing or empty: {paks}")

    output = ROOT / "Saved/Verification/WindowsRuntime" / datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    output.mkdir(parents=True, exist_ok=False)
    env = os.environ.copy()
    env.update(AESIR_NPC_BASE_URL="http://127.0.0.1:9", AESIR_NPC_SAVE_ID="disabled-baseline")
    env.pop("AESIR_NPC_BEARER_TOKEN", None)
    checkpoint = args.only in ("Checkpoint", "CheckpointFromBeginning")
    report = {
        "package": str(package),
        "executable": str(executable),
        "exe_sha256": sha256(executable),
        "scope": {
            "runtime": "cooked Windows Development game",
            "death_trigger": "normal Boss GAS attacks" if args.only == "BTCombat" else "GAS test health adjustment",
            "boss_entry": "authored drop gate" if checkpoint else "native encounter entry",
            "player_test_placement": checkpoint or args.only == "BTCombat",
            "full_manual_combat": False,
        },
        "cases": {},
    }
    follow_walk = args.only == "FollowWalk"
    if follow_walk:
        report["scope"].update(
            boss_entry=None, death_trigger=None, scenario="continuous player walk from the campfire to the tutorial",
            follow_mode="default behavior tree",
        )
    if args.only in FEEDBACK:
        report["scope"].update({
            "Combo": {"boss_entry": None, "death_trigger": "real tutorial contact", "player_test_placement": True,
                      "scenario": "scripted pawn attacks, misses and real hits on the training opponent"},
            "BossHUD": {"boss_entry": None, "death_trigger": None,
                        "scenario": "real HUD and Boss with synthetic vitals and poise preview"},
            "GuardAudio": {"scenario": "synthetic blocked, perfect guard and guard broken events before forced Victory"},
        }[args.only])
        if args.only != "BossHUD":
            report["scope"]["audio_evidence"] = "logged cue requests only, audibility and mix quality untested"
    selected_cases = ("MenuQuit", "VictoryQuit", "DefeatQuit") if args.quit else ("Victory", "Defeat")
    for case in ((args.only,) if args.only else selected_cases):
        log = output / f"{case}.log"
        is_quit = case.endswith("Quit")
        smoke_command = "Aesir.Match.RetrySmoke" if case == "Retry" else f"Aesir.Match.Smoke {case}"
        marker_prefix = "MATCH_RETRY_SMOKE_" if case == "Retry" else "MATCH_MAIN_SMOKE_"
        success_marker = (f"{marker_prefix}PASS: retries=2 returned_to_menu=true restarted=true"
                          if case == "Retry" else f"{marker_prefix}PASS: case={case}")
        if checkpoint or follow_walk:
            smoke_command = "Aesir.MainRoute.Smoke"
            marker_prefix = "CHECKPOINT_SMOKE_" if checkpoint else "FOLLOW_WALK_"
            success_marker = f"{marker_prefix}PASS:"
        if is_quit:
            success_marker = f"{marker_prefix}QUIT: case={case}"
        if case in FEEDBACK:
            smoke_command, marker_prefix, suffix = FEEDBACK[case]
            success_marker = marker_prefix + suffix
        user_dir = output / (case + "_UEUser")
        audio = "-AudioMixer" if case in FEEDBACK else "-nosound"
        command = [str(executable), "/Game/Main", "-unattended", "-nop4", audio, "-NoSplash",
                   "-RenderOffscreen", "-windowed", "-ForceRes", "-ResX=1920", "-ResY=1080",
                   f"-UserDir={user_dir}", f"-AbsLog={log}",
                   f"-ExecCmds=DisableAllScreenMessages,{smoke_command}"]
        if case == "BTCombat" or case in FEEDBACK or follow_walk:
            command.append("-AesirBossPolicy=BT")
        if follow_walk:
            command.append("-AesirFollowWalk")
        if case == "Combo" or follow_walk:
            command.extend(("-UseFixedTimeStep", "-FPS=60"))
        elif case == "GuardAudio":
            command.append("-AesirGuardFeedbackProbe")
        if checkpoint:
            command.append("-AesirCheckpointSmoke")
            if case == "CheckpointFromBeginning":
                command.append("-AesirCheckpointFromBeginning")
        exit_code = None
        error = None
        try:
            with (output / f"{case}.console.log").open("wb") as console:
                exit_code = subprocess.run(command, cwd=package, env=env, stdout=console,
                                           stderr=subprocess.STDOUT, timeout=300,
                                           creationflags=subprocess.CREATE_NO_WINDOW).returncode
        except subprocess.TimeoutExpired:
            error = "Game process exceeded the 300-second timeout."
        except OSError as exc:
            error = str(exc)
        text = log.read_text(encoding="utf-8-sig", errors="replace") if log.is_file() else ""
        quit_requested = "FPlatformMisc::RequestExit(0, UGameEngine::HandleExitCommand)" in text
        result = {
            "command": command,
            "exit_code": exit_code,
            "error": error,
            "log": str(log),
            "log_sha256": sha256(log) if log.is_file() else None,
            "markers": [line for line in text.splitlines() if marker_prefix in line],
            "quit_requested_by_game": quit_requested,
            "passed": (exit_code == 0 and success_marker in text and f"{marker_prefix}FAIL" not in text
                       and (not is_quit or quit_requested)
                       and (not checkpoint or ("MAIN_ROUTE_SMOKE_PASS:" in text
                                                and "MAIN_ROUTE_SMOKE_FAIL:" not in text
                                                and "Blueprint Runtime Error" not in text))),
        }
        if follow_walk:
            stops = re.findall(r"FOLLOW_WALK_READY: stop=(\d+)\b", text)
            result["follow_stops"] = stops
            result["passed"] &= (stops == ["1", "2", "3"] and "FOLLOW_WALK_JUMP:" not in text
                                 and "FOLLOW_WALK_COMMAND:" not in text and "MAIN_ROUTE_SMOKE_FAIL:" not in text
                                 and text.count("FOLLOW_WALK_PASS:") == 1 and "FOLLOW_WALK_PASS: waits=3 " in text
                                 and "Blueprint Runtime Error" not in text)
        if case in FEEDBACK:
            checks = feedback_checks(case, text, user_dir)
            result["passed"] &= checks["passed"] and "Blueprint Runtime Error" not in text
            result["checks"] = checks
        if checkpoint:
            seconds = [float(value) for value in re.findall(
                r"CHECKPOINT_SMOKE_READY: target=boss retry=[1-3] click_to_control_s=([0-9.]+)", text)]
            result["boss_retry_seconds"] = seconds
            result["intro_plays"] = text.count("Boss intro started: gate=")
            result["within_10s"] = len(seconds) == 3 and max(seconds) <= 10.0
            result["passed"] &= len(seconds) == 3 and result["intro_plays"] == 1
        report["cases"][case] = result
        print(f"{case}: {'PASS' if result['passed'] else 'FAIL'} {log}", flush=True)
    report["passed"] = all(case["passed"] for case in report["cases"].values())
    result_file = output / "summary.json"
    result_file.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"Report: {result_file}", flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
