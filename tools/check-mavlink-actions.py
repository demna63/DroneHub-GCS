#!/usr/bin/env python3
"""Semantic lint for custom/res/mavlink-actions/*.json.

Catches parameter-layout mistakes that the JSON schema cannot (MAVLink common +
PX4 custom_mode encoding), and checks that the Fly View file's English labels,
descriptions and categories are translatable: listed in the panel's
QT_TRANSLATE_NOOP("MavlinkActionLabel", ...) array and translated in qgc_ka.ts.
Exit 1 on any finding; run in CI (checks.yml).
"""
from __future__ import annotations

import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
ACTIONS_GLOB = "custom/res/mavlink-actions/*.json"

MAV_CMD_NAV_TAKEOFF = 22
MAV_CMD_DO_SET_MODE = 176
MAV_CMD_DO_SET_HOME = 179
MAV_CMD_DO_MOUNT_CONTROL = 205
MAV_CMD_DO_GRIPPER = 211
MAV_CMD_PREFLIGHT_REBOOT_SHUTDOWN = 246
MAV_CMD_IMAGE_START_CAPTURE = 2000

MUST_BE_DISARMED = {MAV_CMD_PREFLIGHT_REBOOT_SHUTDOWN, MAV_CMD_DO_SET_HOME}

# Fly View actions are shown translated; joystick labels are button-mapping keys and stay as-is.
TRANSLATED_FILE = "DroneHub-flyview-actions.json"
PANEL_QML = "custom/res/Custom/qml/QGroundControl/FlightDisplay/FlyViewAdditionalActionsPanel.qml"
KA_TS = "translations/qgc_ka.ts"
TR_CONTEXT = "MavlinkActionLabel"


def _param(action: dict[str, Any], n: int) -> float:
    return float(action.get(f"param{n}", 0.0))


def check_action(action: dict[str, Any]) -> list[str]:
    """Return human-readable findings for one action (empty list = OK)."""
    cmd = int(action["mavCmd"])
    findings: list[str] = []

    if cmd == MAV_CMD_DO_SET_MODE:
        # custom_mode encoding is firmware-specific: PX4 main/sub (param2/param3) vs ArduPilot
        # mode number (param2). The same action means AUTO.LOITER on PX4 and GUIDED on
        # ArduCopter (p2=4), POSCTL on PX4 and AUTO (starts the mission) on ArduCopter (p2=3).
        # Mode changes go through the firmware-aware flight mode indicator instead.
        findings.append("DO_SET_MODE: firmware-specific custom_mode — not allowed as a generic action")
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


def _translatable_texts(actions: list[dict[str, Any]]) -> list[str]:
    texts: list[str] = []
    for action in actions:
        for key in ("label", "description"):
            if action.get(key):
                texts.append(action[key])
        desc = action.get("description", "")
        if " · " in desc:
            texts.append(desc.split(" · ", 1)[0])
    return list(dict.fromkeys(texts))


def check_translations(actions: list[dict[str, Any]]) -> list[str]:
    """Every shown text needs a NOOP entry in the panel and a finished ka translation."""
    qml = (ROOT / PANEL_QML).read_text(encoding="utf-8")
    noop = {
        json.loads(m.group(1))
        for m in re.finditer(r'QT_TRANSLATE_NOOP\("%s",\s*("(?:[^"\\]|\\.)*")\)' % TR_CONTEXT, qml)
    }
    translated: set[str] = set()
    for context in ET.parse(ROOT / KA_TS).getroot().iter("context"):
        if context.findtext("name") != TR_CONTEXT:
            continue
        for message in context.iter("message"):
            tr = message.find("translation")
            if tr is not None and (tr.text or "").strip() and tr.get("type") not in ("unfinished", "vanished", "obsolete"):
                translated.add(message.findtext("source") or "")
    findings: list[str] = []
    for text in _translatable_texts(actions):
        if text not in noop:
            findings.append(f'"{text}": missing QT_TRANSLATE_NOOP("{TR_CONTEXT}", ...) in {PANEL_QML}')
        if text not in translated:
            findings.append(f'"{text}": no finished ka translation in {KA_TS} ({TR_CONTEXT})')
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
        if path.name == TRANSLATED_FILE:
            for finding in check_translations(actions):
                print(f"{path.name}: {finding}")
                failed = True
    print("MAVLink actions FAILED" if failed else f"MAVLink actions OK ({len(files)} files)")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
