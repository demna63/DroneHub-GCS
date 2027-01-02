"""The flight as the autopilot tells it, on a link of its own: HEARTBEAT, GLOBAL_POSITION_INT, EXTENDED_SYS_STATE and
MISSION_ITEM_REACHED. The app and the proxy have no part in it, so it goes on when their link is cut.
"""
import math
import re
import threading
import time

from pymavlink.dialects.v20 import ardupilotmega as mavlink

from vehicles import HOME

READER = 240
STEPS = {'act', 'wait', 'cut_link', 'restore_link', 'break_engine', 'hang_app', 'set_params_in_flight'}
STREAMS = (mavlink.MAVLINK_MSG_ID_GLOBAL_POSITION_INT, mavlink.MAVLINK_MSG_ID_EXTENDED_SYS_STATE,
           mavlink.MAVLINK_MSG_ID_EKF_STATUS_REPORT, mavlink.MAVLINK_MSG_ID_ESTIMATOR_STATUS)      # ArduPilot, PX4


def meters(a, b):
    """Between two (lat, lon) that are near each other"""
    north = (b[0] - a[0]) * 111319.5
    east = (b[1] - a[1]) * 111319.5 * math.cos(math.radians(a[0]))
    return math.hypot(north, east)


class Watcher:
    """Reads the vehicle until close(). `now` is the last state; the rest is what has happened since the start."""

    def __init__(self, vehicle):
        self.vehicle = vehicle
        self.now = {}               # armed, mode, altitude (above home), position, landed, navigates (the estimator has a position)
        self.reached = []           # [(seq, position, altitude, time)] of MISSION_ITEM_REACHED, each item once
        self.modes = []             # [(mode, time)], each change
        self.was_armed = False
        self.armed_at = None
        self.highest = 0.0
        self.heartbeats = 0
        self.texts = []
        self.step_texts = 0         # the ones before belong to earlier steps
        self.error = None
        self.changed = threading.Condition()
        self.stopping = False
        self.link = vehicle.connect()
        self.link.settimeout(0.5)
        self.mav = mavlink.MAVLink(None, srcSystem=READER)
        self.mav.robust_parsing = True
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def close(self):
        self.stopping = True
        self.thread.join(5)
        self.link.close()

    def _run(self):
        try:
            next_ask = 0
            while not self.stopping:
                if time.monotonic() >= next_ask and len(self.now) < 6:      # until every message comes
                    next_ask = time.monotonic() + 2
                    for message in STREAMS:
                        self.link.sendall(self.mav.command_long_encode(
                            1, 1, mavlink.MAV_CMD_SET_MESSAGE_INTERVAL, 0, message, 100000, 0, 0, 0, 0, 0).pack(self.mav))
                try:
                    data = self.link.recv(65535)
                except TimeoutError:
                    continue
                if not data:
                    raise ConnectionError('the vehicle closed the link')
                with self.changed:
                    for message in self.mav.parse_buffer(data) or []:
                        self._take(message)
                    self.changed.notify_all()
        except Exception as error:      # said by the runner: a dead reader would look like a vehicle that does nothing
            with self.changed:
                self.error = error
                self.changed.notify_all()

    def _take(self, message):
        name = message.get_type()
        if name == 'HEARTBEAT' and message.get_srcComponent() == mavlink.MAV_COMP_ID_AUTOPILOT1:
            self.heartbeats += 1
            self.now['armed'] = bool(message.base_mode & mavlink.MAV_MODE_FLAG_SAFETY_ARMED)
            if self.now['armed'] and not self.was_armed:
                self.was_armed, self.armed_at = True, time.monotonic()
            mode = self.vehicle.mode_of(message.custom_mode)
            if mode != self.now.get('mode'):
                self.modes.append((mode, time.monotonic()))
            self.now['mode'] = mode
        elif name == 'GLOBAL_POSITION_INT':
            self.now['altitude'] = message.relative_alt / 1000
            self.now['position'] = (message.lat / 1e7, message.lon / 1e7)
            self.highest = max(self.highest, self.now['altitude'])
        elif name == 'EXTENDED_SYS_STATE':
            self.now['landed'] = message.landed_state == mavlink.MAV_LANDED_STATE_ON_GROUND
        elif name in ('EKF_STATUS_REPORT', 'ESTIMATOR_STATUS'):         # the same bits in both
            self.now['navigates'] = bool(message.flags & mavlink.EKF_POS_HORIZ_ABS)
        elif name == 'MISSION_ITEM_REACHED':
            if message.seq not in [seq for seq, *_ in self.reached]:
                self.reached.append((message.seq, self.now.get('position'), self.now.get('altitude', math.nan),
                                     time.monotonic()))
        elif name == 'STATUSTEXT':
            self.texts.append(message.text)


AGREES = 30                 # seconds for the engine to check the parameters and the plan before it asks
APP_AGREES = 5              # seconds for the app to show what the vehicle says
ALTITUDE_UNIT = {'metric': ('m', 1.0), 'imperial': ('ft', 0.3048)}


def unfulfilled(wanted, watcher, home, numbering):
    """What is still missing of `vehicle` of a step (README.md)"""
    now, missing = watcher.now, []
    for name in ('armed', 'landed', 'navigates'):
        if name in wanted and now.get(name) != wanted[name]:
            missing.append(f'{name} is {now.get(name)}')
    if 'mode' in wanted and wanted['mode'] not in now.get('mode', []):
        missing.append(f'the mode is {now.get("mode")}, not {wanted["mode"]}')
    if 'altitude' in wanted:
        target, tolerance = wanted['altitude']
        if not abs(now.get('altitude', math.nan) - target) <= tolerance:
            missing.append(f'the altitude is {now.get("altitude")} m, not {target} ± {tolerance}')
    for name, place in (('home', home), ('near', wanted.get('near', [])[:2])):
        if name in wanted:
            most = wanted[name][-1] if name == 'near' else wanted[name]
            distance = meters(place, now['position']) if 'position' in now else math.nan
            if not distance <= most:
                missing.append(f'{distance:.1f} m from {name}, not {most}')
    if 'says' in wanted and not any(re.search(wanted['says'], text) for text in watcher.texts[watcher.step_texts:]):
        missing.append(f'the vehicle has not said {wanted["says"]!r}')
    if 'reached' in wanted:
        reached = [seq + numbering for seq, *_ in watcher.reached]
        if reached != wanted['reached']:
            missing.append(f'reached are the items {reached}, not {wanted["reached"]}')
    return missing


def wait(step, watcher, home, numbering=0):
    """Until the vehicle has fulfilled `vehicle` of the step, for `steady` seconds without a break; not longer than
    `within`. Returns the problems."""
    start = time.monotonic()
    end, since = start + step['within'], None
    with watcher.changed:
        while True:
            if watcher.error:
                return [f'cannot read the vehicle: {watcher.error!r}']
            missing = unfulfilled(step.get('vehicle', {}), watcher, home, numbering)
            now = time.monotonic()
            since = None if missing else since or now
            if since and now - since >= step.get('steady', 0):
                return []
            if now > end:
                return [f'after {step["within"]} s {text}' for text in missing or ['it was not steady']]
            watcher.changed.wait(0.1)


def altitude_shown(text, units):
    """'33.1 ft' of the head-up display in meters; nan with another unit than the user has chosen"""
    unit, meters_in_it = ALTITUDE_UNIT[units]
    match = re.fullmatch(rf'(-?[\d.]+) {unit}', text)
    return float(match[1]) * meters_in_it if match else math.nan


def disagreement(state, now, link_lost=False, units='metric'):
    """Where the app shows another state than the vehicle has. With the link cut only that it is cut."""
    if 'error' in state:
        return [f'refused: {state["error"]}']
    if state['link_lost'] != link_lost or (state['status'] == 'commLost') != link_lost:
        return [f'link_lost is {state["link_lost"]}, shown is the status {state["status"]!r}']
    if link_lost:
        return []
    problems = [f'{name} is {now[name]}, the app has {state[name]}' for name in ('armed', 'mode') if state[name] != now[name]]
    status = {'readyToFly', 'notReadyToFly'} if not now['armed'] else {'armed'} if now['landed'] else {'flying', 'landing'}
    if state['status'] not in status:
        problems.append(f'shown is the status {state["status"]!r}, not {" or ".join(sorted(status))}')
    if not abs(altitude_shown(state['altitude'], units) - now['altitude']) <= 2:      # it moves between the two answers
        problems.append(f'the altitude is {now["altitude"]:.1f} m, shown is {state["altitude"]!r}')
    if not meters((state['lat'], state['lon']), now['position']) <= 5:
        problems.append(f'the position is {now["position"]}, the app has {state["lat"]}, {state["lon"]}')
    return problems


def links_shown(state, warning=None, ways=None):
    """`warning`: what stands in the window of the links, for as long as it is so; '' for nothing. `ways`: the ways to the vehicle that the
    app hears it on, the one that it uses first"""
    problems = []
    if warning is not None:
        shown = '\n'.join(state.get('link_warnings', ['the app does not say']))
        if not re.fullmatch(warning, shown):
            problems.append(f'the warning about the link is {shown!r}, not {warning!r}')
    if ways is not None and state.get('ways') != ways:
        problems.append(f'the ways to the vehicle are {state.get("ways")}, not {ways}')
    return problems


def app_agrees(app, watcher, link_lost=False, within=APP_AGREES, status=None, units='metric', message=None, **links):
    """(the last state of the app, problems). It has some seconds, since the messages come one after the other.
    status, message: what must be shown besides; links: for links_shown()"""
    end = time.monotonic() + within
    while True:
        state = app.ask('state')
        with watcher.changed:
            problems = disagreement(state, watcher.now, link_lost, units)
        if status and state.get('status') != status:
            problems.append(f'shown is the status {state.get("status")!r}, not {status!r}')
        if message and not state.get('messages'):
            problems.append(f'the user does not read {message!r}')
        problems += links_shown(state, **links)
        if not problems or time.monotonic() > end:
            return state, [f'the app after {within} s: {p}' for p in problems]
        time.sleep(0.2)


def refusal(app, step, answer, watcher):
    """The user must read why, and the vehicle must stay as it is."""
    end = time.monotonic() + step['within']
    pattern, text = re.compile(step['reason']), ''
    while time.monotonic() < end and not pattern.search(text):
        # What comes up by itself, or what the button tells the user to open
        text = '\n'.join(app.ask('state').get('messages', []) if answer['offered'] else app.ask('status_menu').get('shown', []))
        time.sleep(0.2)
    problems = [] if pattern.search(text) else [f'the user is not told the reason {step["reason"]!r}, but: {text[:300]!r}']
    app.ask('close_messages')
    wait({'within': step['steady'], 'steady': step['steady']}, watcher, None)      # it could still obey later
    return problems + (['the vehicle was armed'] if watcher.was_armed else [])


def untold(app, step, state):
    """`told`: the user must be able to read this, in a message that comes up by itself or in the menu of the main status"""
    if 'told' not in step:
        return []
    text = '\n'.join(state.get('messages', []) + app.ask('status_menu').get('shown', []))
    return [] if re.search(step['told'], text) else [f'the user is not told {step["told"]!r}, but: {text[:300]!r}']


def too_early(step, watcher, start):
    """A mode that comes before `not_before` seconds has another cause than the one that the step is about"""
    if 'not_before' not in step:
        return []
    after = [when - start for mode, when in watcher.modes if step['vehicle']['mode'] in mode and when >= start]
    return [] if after and after[0] >= step['not_before'] else \
        [f'the mode {step["vehicle"]["mode"]} came after {after} s, not before {step["not_before"]} s']


def not_changed(step, watcher, start):
    """`changes_mode`: that the command was sent is not enough. The vehicle must have said in a HEARTBEAT that it is in this mode now"""
    if 'changes_mode' not in step:
        return []
    came = [mode for mode, when in watcher.modes if when >= start]
    return [] if any(step['changes_mode'] in mode for mode in came) else \
        [f'no heartbeat has said that the mode has become {step["changes_mode"]}, but: {came}']


def agree(app, step):
    """`agrees`: the app asks before it arms, because these parameters have changed. Exactly these, or nothing is agreed to"""
    if 'agrees' not in step:
        return []
    answer = app.ask('agree', timeout=AGREES + 10, lines=step['agrees'], within=AGREES)
    return [f'not agreed: {answer["error"]}'] if 'error' in answer else []


def places(step, watcher, mission, numbering):
    """Each waypoint was reported where it is and at the height that the step names (the one in the mission could be wrong
    too), and each item in its time after the one before (the first: after arming)"""
    problems, last = [], watcher.armed_at
    for seq, position, altitude, when in watcher.reached if 'reached_within' in step else []:
        if when - last > step['reached_every']:
            problems.append(f'item {seq + numbering} was reached {when - last:.0f} s after the one before')
        last = when
        item = mission[seq + numbering] if 0 <= seq + numbering < len(mission) else {}
        if item.get('command') == 'MAV_CMD_NAV_WAYPOINT':
            distance = meters((item['lat'], item['lon']), position)
            if distance > step['reached_within']:
                problems.append(f'item {seq + numbering} was reported as reached {distance:.1f} m from it')
            target, tolerance = step['reached_altitude']
            if not abs(altitude - target) <= tolerance:
                problems.append(f'item {seq + numbering} was reached at a height of {altitude:.1f} m, not {target} ± {tolerance}')
    return problems


def fly(app, step, watcher, vehicle, mission, link_lost, units='metric'):
    """One step of a flight: (what to print, problems)"""
    numbering = -1 if vehicle.home_is_item_0 else 0
    problems, answer = [], {}
    start, watcher.step_texts = time.monotonic(), len(watcher.texts)
    if step['do'] == 'act':
        answer = app.ask('act', **{key: step[key] for key in ('action', 'altitude', 'lat', 'lon', 'mode') if key in step})
        if 'error' in answer:
            return answer, [f'refused: {answer["error"]}']
        if answer['offered'] != step.get('offered', True):
            return answer, [f'offered is {answer["offered"]}: {answer["message"]}']
        if answer.get('altitude') != step.get('altitude'):
            return answer, [f'the altitude is {answer.get("altitude")} on the slider, not {step.get("altitude")}']
        if 'reason' in step:
            return answer, refusal(app, step, answer, watcher)
        if problems := agree(app, step):
            return answer, problems
    if step['do'] == 'set_params_in_flight':
        answer = app.ask('set_params', values=step['values'], in_flight=True)
        if not answer['ok']:
            return answer, [f'not written in flight: {answer}']
    if step['do'] == 'hang_app':
        answer = app.ask('hang', seconds=step['seconds'])
        if 'error' in answer:
            return answer, [f'refused: {answer["error"]}']
    problems += wait(step, watcher, HOME[:2], numbering)
    if step['do'] == 'hang_app' and time.monotonic() - start >= step['seconds']:
        problems.append(f'the app was there again after {step["seconds"]} s, so the step proves nothing')
    if step['do'] == 'hang_app':
        app.ask('state')        # when it goes on. From then on it has its time to show what has happened
    if problems:
        problems += [f'the vehicle says {watcher.texts[-5:]}, the app {app.ask("state")}']
    if watcher.highest > step.get('highest', math.inf):
        problems.append(f'it was {watcher.highest:.1f} m high, not more than {step["highest"]}')
    problems += places(step, watcher, mission, numbering) + too_early(step, watcher, start) + not_changed(step, watcher, start)
    state, wrong = app_agrees(app, watcher, link_lost, step.get('app_within', APP_AGREES), step.get('status'), units,
                              step.get('message'), **{key: step[key] for key in ('warning', 'ways') if key in step})
    problems += wrong
    problems += untold(app, step, state)
    # A message that the step does not name is a fault
    read, expected = state.get('messages', []), step.get('message')
    problems += [f'the user reads: {text!r}' for text in read if not (expected and re.fullmatch(expected, text))]
    if read:
        app.ask('close_messages')
    return {'seconds': round(time.monotonic() - start, 1), 'modes': [(mode, round(when - start, 1)) for mode, when in watcher.modes if when >= start],
            'highest': round(watcher.highest, 1),
            'reached at': [round(altitude, 1) for _, _, altitude, _ in watcher.reached], 'vehicle': dict(watcher.now)}, problems
