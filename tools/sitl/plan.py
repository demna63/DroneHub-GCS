"""The plan in the vehicle: mission, geofence and rally points. Read without the app and compared with a scenario.

Compared is what the vehicle holds after the upload, not the messages that brought it there.
"""
import time
from types import SimpleNamespace

from pymavlink.dialects.v20 import ardupilotmega as mavlink

PARTS = {'mission': mavlink.MAV_MISSION_TYPE_MISSION, 'fence': mavlink.MAV_MISSION_TYPE_FENCE,
         'rally': mavlink.MAV_MISSION_TYPE_RALLY}
VEHICLE, AUTOPILOT, READER = 1, 1, 240

VERTEX = {True: mavlink.MAV_CMD_NAV_FENCE_POLYGON_VERTEX_INCLUSION,
          False: mavlink.MAV_CMD_NAV_FENCE_POLYGON_VERTEX_EXCLUSION}
CIRCLE = {True: mavlink.MAV_CMD_NAV_FENCE_CIRCLE_INCLUSION, False: mavlink.MAV_CMD_NAV_FENCE_CIRCLE_EXCLUSION}
# The _INT frames are other names of the same ones
FRAMES = {mavlink.MAV_FRAME_GLOBAL_INT: mavlink.MAV_FRAME_GLOBAL,
          mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT_INT: mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT,
          mavlink.MAV_FRAME_GLOBAL_TERRAIN_ALT_INT: mavlink.MAV_FRAME_GLOBAL_TERRAIN_ALT}


class Unreadable(Exception):
    pass


def clear_fence(vehicle, timeout=10):
    """What another ground station does; the app gets no word of it but the parameter FENCE_TOTAL."""
    mav = mavlink.MAVLink(None, srcSystem=READER)
    mav.robust_parsing = True
    message = mavlink.MAVLink_mission_clear_all_message(VEHICLE, AUTOPILOT, PARTS['fence']).pack(mav)
    end = time.monotonic() + timeout
    with vehicle.connect() as link:
        link.settimeout(0.5)
        while time.monotonic() < end:
            link.sendall(message)
            again = time.monotonic() + 1
            while time.monotonic() < again:
                try:
                    data = link.recv(65535)
                except TimeoutError:
                    continue
                if any(m.get_type() == 'MISSION_ACK' and m.target_system == READER for m in mav.parse_buffer(data) or []):
                    return
    raise Unreadable('the vehicle did not clear the geofence')


def read(vehicle, timeout=30):
    """{'mission': [...], 'fence': [...], 'rally': [...]} of MISSION_ITEM_INT; the mission without its item 0 when
    that is the home position (ArduPilot)."""
    mav = mavlink.MAVLink(None, srcSystem=READER)
    mav.robust_parsing = True
    end, plan = time.monotonic() + timeout, {}
    with vehicle.connect() as link:
        link.settimeout(0.5)

        def ask(message, kind, wanted):
            """Repeats the question until the answer comes. The vehicle refuses while an upload is open."""
            packed = message.pack(mav)
            while time.monotonic() < end:
                link.sendall(packed)
                again = time.monotonic() + 1
                while time.monotonic() < again:
                    try:
                        data = link.recv(65535)
                    except TimeoutError:
                        continue
                    if not data:
                        raise Unreadable('the vehicle closed the link')
                    for answer in mav.parse_buffer(data) or []:
                        if answer.get_type() == kind and answer.target_system == READER and wanted(answer):
                            return answer
            raise Unreadable(f'no {kind} in {timeout} s')

        for part, number in PARTS.items():
            count = ask(mavlink.MAVLink_mission_request_list_message(VEHICLE, AUTOPILOT, number),
                        'MISSION_COUNT', lambda m: m.mission_type == number).count
            items = [ask(mavlink.MAVLink_mission_request_int_message(VEHICLE, AUTOPILOT, i, number),
                         'MISSION_ITEM_INT', lambda m: m.mission_type == number and m.seq == i) for i in range(count)]
            # The end of the reading: without it PX4 waits for more questions and complains
            link.sendall(mavlink.MAVLink_mission_ack_message(VEHICLE, AUTOPILOT, mavlink.MAV_MISSION_ACCEPTED, number).pack(mav))
            plan[part] = items
    if vehicle.home_is_item_0:
        del plan['mission'][:1]
    else:       # the vehicle counts from 0; in a scenario the first item is 1, also as a target
        for item in plan['mission']:
            if item.command == mavlink.MAV_CMD_DO_JUMP:
                item.param1 += 1
    return plan


def number(name):
    return getattr(mavlink, name)


def command(step):
    """The step as the app gets it: names of MAVLink become numbers."""
    items = [{**item, 'command': number(item['command']), 'params': item.get('params', [0, 0, 0, 0]),
              'frame': number(item['frame']) if 'frame' in item else mavlink.MAV_FRAME_MISSION}
             for item in step['mission']]
    return {'home': step['home'], 'mission': items, 'fence': step['fence'], 'rally': step['rally']}


def near(a, b, tolerance):
    return abs(a - b) <= tolerance


def same_place(item, lat, lon):
    return near(item.x, lat * 1e7, 1.01) and near(item.y, lon * 1e7, 1.01)      # one unit of MAVLink: 1 cm


def wrong_mission(step, items):
    wanted, problems = command(step)['mission'], []
    if len(items) != len(wanted):
        problems.append(f'{len(items)} items instead of {len(wanted)}')
    for index, (want, has) in enumerate(zip(wanted, items), 1):
        name = f'item {index} ({step["mission"][index - 1]["command"]})'
        params = [has.param1, has.param2, has.param3, has.param4]
        if has.command != want['command']:
            problems.append(f'{name}: the vehicle has command {has.command}')
            continue
        if not all(near(a, b, 1e-4) for a, b in zip(params, want['params'])):
            problems.append(f'{name}: params {want["params"]}, the vehicle has {params}')
        if 'lat' in want and not (same_place(has, want['lat'], want['lon']) and near(has.z, want['alt'], 0.011)
                                  and FRAMES.get(has.frame, has.frame) == FRAMES.get(want['frame'], want['frame'])):
            problems.append(f'{name}: {want["lat"]}, {want["lon"]}, {want["alt"]} in frame {want["frame"]}, '
                            f'the vehicle has {has.x / 1e7}, {has.y / 1e7}, {has.z} in frame {has.frame}')
    return problems


def shapes(items):
    """[(command, radius or number of vertices, [items])]: vertices that follow each other are one polygon"""
    result, rest = [], list(items)
    while rest:
        size = max(1, int(rest[0].param1)) if rest[0].command in VERTEX.values() else 1
        result.append((rest[0].command, rest[0].param1, rest[:size]))
        rest = rest[size:]
    return result


def wrong_fence(step, items):
    """In any order: a fence is the same whichever shape comes first."""
    wanted = [(VERTEX[p['inclusion']], len(p['points']), p['points']) for p in step['fence']['polygons']]
    wanted += [(CIRCLE[c['inclusion']], c['radius'], [c['center']]) for c in step['fence']['circles']]
    has, problems = shapes(items), []
    for kind, size, points in wanted:
        for shape in has:
            if shape[0] == kind and near(shape[1], size, 1e-4) and len(shape[2]) == len(points) \
                    and all(item.command == kind and same_place(item, *point) for item, point in zip(shape[2], points)):
                has.remove(shape)
                break
        else:
            problems.append(f'not in the vehicle: command {kind}, {size}, {points}')
    problems += [f'also in the vehicle: command {kind}, {size}, {[(i.x, i.y) for i in points]}' for kind, size, points in has]
    return problems


def wrong_rally(step, items):
    problems = [] if len(items) == len(step['rally']) else [f'{len(items)} points instead of {len(step["rally"])}']
    for index, (want, has) in enumerate(zip(step['rally'], items), 1):
        if not (has.command == mavlink.MAV_CMD_NAV_RALLY_POINT and same_place(has, *want[:2]) and near(has.z, want[2], 0.011)
                and FRAMES.get(has.frame, has.frame) == mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT):
            problems.append(f'point {index}: {want}, the vehicle has {has.x / 1e7}, {has.y / 1e7}, {has.z} in frame {has.frame}')
    return problems


WRONG = {'mission': wrong_mission, 'fence': wrong_fence, 'rally': wrong_rally}


def check_upload(step, answer, after):
    """What the app says about each part must be what the vehicle has."""
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    uploaded, missing = answer.get('uploaded', []), answer.get('not_uploaded', [])
    expected_missing, problems = step.get('not_uploaded', []), []
    if sorted(uploaded + missing) != sorted(PARTS):
        problems.append(f'the answer is not about each part once: {uploaded}, {missing}')
    if answer['ok'] != (not missing):
        problems.append(f'ok is {answer["ok"]} with {missing} not uploaded')
    if missing and not answer.get('message'):
        problems.append(f'{missing} not uploaded, and the user is not told why')
    problems += [f'{part}: the user is not told that this part has failed ({answer.get("message")})'
                 for part in expected_missing if f'{part}: ' not in (answer.get('message') or '')]
    if step.get('says', '') not in (answer.get('message') or ''):
        problems.append(f'the user should read {step["says"]!r}, shown is: {answer.get("message")!r}')
    if unexpected := [part for part in missing if part not in expected_missing]:
        problems.append(f'not uploaded: {unexpected} ({answer.get("message")})')
    if bool(answer.get('warning')) != bool(missing):
        problems.append(f'{missing} not uploaded, the Fly view shows about the plan: {answer.get("warning")!r}')
    if any(part not in missing for part in expected_missing):
        problems.append(f'should be reported as not uploaded: {expected_missing}, reported: {missing}')
    for part, wrong in WRONG.items():
        found = wrong(step, after[part])
        if part in uploaded:
            problems += [f'{part}: reported as uploaded, but {text}' for text in found]
        elif part in missing and not found:
            problems.append(f'{part}: reported as not uploaded, but the vehicle has it')
    return problems


def check_download(step, answer, loss, home_is_item_0):
    """What the app has read must be the plan of the upload step `step`, each item once and in its place."""
    if step is None:
        return ['the scenario has no upload_mission before this step, so there is nothing to compare with']
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    problems = [] if answer['ok'] else [f'the app says: {answer["message"]}']
    for part, wrong in WRONG.items():
        numbers = [item['seq'] for item in answer[part]]
        if numbers != list(range(len(numbers))):
            problems.append(f'{part}: the items have the numbers {numbers}')
        problems += [f'{part}: item {n} never came from the vehicle in this step' for n in numbers
                     if not loss.seen[f'MISSION_ITEM_INT:{part}:{n}:to app']]
        items = []
        for item in answer[part]:
            p = item['params']
            scale = 1 if item['frame'] == mavlink.MAV_FRAME_MISSION else 1e7
            items.append(SimpleNamespace(command=item['command'], frame=item['frame'], param1=p[0], param2=p[1], param3=p[2],
                                         param4=p[3], x=p[4] * scale, y=p[5] * scale, z=p[6]))
        if part == 'mission' and home_is_item_0:
            del items[:1]
        problems += [f'{part}: the app has something else: {text}' for text in wrong(step, items)]
    return problems
