#!/usr/bin/env python3
"""Semantic lint for custom/res/mavlink-actions/*.json.

Catches parameter-layout mistakes that the JSON schema cannot (MAVLink common +
PX4 custom_mode encoding). Exit 1 on any finding; run in CI (checks.yml).
"""
from __future__ import annotations

import json
import sys
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
ACTIONS_GLOB = "custom/res/mavlink-actions/*.json"

# PX4 src/modules/commander/px4_custom_mode.h
PX4_MAIN = {1: "MANUAL", 2: "ALTCTL", 3: "POSCTL", 4: "AUTO", 5: "ACRO", 6: "OFFBOARD", 7: "STABILIZED"}
PX4_AUTO_SUB = {1: "READY", 2: "TAKEOFF", 3: "LOITER", 4: "MISSION", 5: "RTL", 6: "LAND", 8: "FOLLOW_TARGET", 9: "PRECLAND"}
FORBIDDEN_MAIN = {5, 6}  # ACRO / OFFBOARD — never from a one-tap GCS button

MAV_CMD_NAV_TAKEOFF = 22
MAV_CMD_DO_SET_MODE = 176
MAV_CMD_DO_SET_HOME = 179
MAV_CMD_DO_MOUNT_CONTROL = 205
MAV_CMD_DO_GRIPPER = 211
MAV_CMD_PREFLIGHT_REBOOT_SHUTDOWN = 246
MAV_CMD_IMAGE_START_CAPTURE = 2000

MUST_BE_DISARMED = {MAV_CMD_PREFLIGHT_REBOOT_SHUTDOWN, MAV_CMD_DO_SET_HOME}


def _param(action: dict[str, Any], n: int) -> float:
    return float(action.get(f"param{n}", 0.0))


def check_action(action: dict[str, Any]) -> list[str]:
    """Return human-readable findings for one action (empty list = OK)."""
    cmd = int(action["mavCmd"])
    findings: list[str] = []

    if cmd == MAV_CMD_DO_SET_MODE:
        main, sub = int(_param(action, 2)), int(_param(action, 3))
        if main not in PX4_MAIN:
            findings.append(f"DO_SET_MODE: unknown PX4 main_mode {main}")
        elif main in FORBIDDEN_MAIN:
            findings.append(f"DO_SET_MODE: main_mode {PX4_MAIN[main]} must not be a GCS action")
        elif main == 4 and sub not in PX4_AUTO_SUB:
            findings.append(f"DO_SET_MODE: AUTO requires a valid sub_mode in param3 (got {sub})")
        if int(_param(action, 1)) & 1 == 0:
            findings.append("DO_SET_MODE: param1 must set MAV_MODE_FLAG_CUSTOM_MODE_ENABLED (1)")
    elif cmd == MAV_CMD_DO_GRIPPER and "param2" not in action:
        findings.append("DO_GRIPPER: action (0 release / 1 grab) belongs in param2; param1 is the instance")
    elif cmd == MAV_CMD_IMAGE_START_CAPTURE and _param(action, 2) == 0 and _param(action, 3) == 0:
        findings.append("IMAGE_START_CAPTURE: interval=0 with unlimited count is undefined")
    elif cmd == MAV_CMD_DO_MOUNT_CONTROL and "param2" in action and "param1" not in action:
        findings.append("DO_MOUNT_CONTROL: pitch is param1 (param2 is roll)")
    elif cmd == MAV_CMD_NAV_TAKEOFF:
        findings.append("NAV_TAKEOFF: param7 is AMSL on PX4 and relative on ArduPilot — use guided takeoff")

    if cmd in MUST_BE_DISARMED and action.get("disarmedOnly") is False:
        findings.append("command must not be sendable while armed (disarmedOnly)")
    return findings


def main() -> int:
    files = sorted(ROOT.glob(ACTIONS_GLOB))
    if not files:
        print(f"no files match {ACTIONS_GLOB}", file=sys.stderr)
        return 1
    failed = False
    for path in files:
        try:
            doc = json.loads(path.read_text(encoding="utf-8"))
            actions = doc["actions"]
        except (OSError, ValueError, KeyError) as exc:
            print(f"{path.name}: cannot parse: {exc}")
            failed = True
            continue
        for action in actions:
            for finding in check_action(action):
                print(f"{path.name}: [{action.get('label', '?')}] {finding}")
                failed = True
    print("MAVLink actions FAILED" if failed else f"MAVLink actions OK ({len(files)} files)")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
