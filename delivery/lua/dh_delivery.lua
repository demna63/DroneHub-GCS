--[[
  DroneHub delivery: at a place of the mission the vehicle descends to a height above the ground, opens a servo, shuts it and
  climbs back. ArduCopter 4.7 and newer. Switched off until DHDL_ENABLE is 1.

  In the mission, after the waypoint above the place (a NAV_WAYPOINT or a spline waypoint, and nothing between them):
    NAV_SCRIPT_TIME  command = DHDL_CMD, timeout = 0 or more than DHDL_TIME_S, arg1 = height of the release above the ground in m
                     (0: DHDL_ALT)
  The script acts only while that command runs. When it is done, or has refused, the mission goes on with the next item.

  What it does:
    down     above that waypoint, to arg1 m above the ground as the rangefinder that looks down sees it, and never more than
             DHDL_MAX_DN below where it began. It descends only while the rangefinder sees the ground
    settle   for DHDL_SETTLE_S seconds in a row: not more than DHDL_RADIUS from the place, not tilted more than DHDL_TILT, not
             faster than 0.5 m/s over ground, at the height, and the wind not above DHDL_WIND
    release  the servo with the function DHDL_SRV_FN goes to DHDL_PWM_OPEN for DHDL_OPEN_S seconds, then to DHDL_PWM_SHUT
    up       back to the height of the waypoint, or to where it began when that was higher

  It refuses, climbs back with what it carries, and says why: when it has no rangefinder that looks down, when that does not
  see the ground where the command begins or loses it on the way down, when the ground is more than DHDL_MAX_DN below, when it
  does not settle within DHDL_WAIT_S, or when all of it takes longer than DHDL_TIME_S. It refuses without descending when the
  vehicle is more than DHDL_ARRIVE from the waypoint (the command was begun anew somewhere else, after another mode), and when
  the servo has opened at this item before in this flight.
  When the command ends before the script has finished (the pilot or a failsafe takes another mode, the timeout of the
  mission item), it shuts the servo, says whether it was open, and does nothing more for that command.

  It does not know whether the load has left the vehicle: no sensor tells it. "released" means that the servo has opened.
  It does not look at the battery: that is for dh_energy_guard.lua, whose RTL ends the command like any other mode.

  Parameters (DHDL_):
    ENABLE      0: does nothing. 1: acts on its command in a mission, and puts the servo to PWM_SHUT when it is switched on
    CMD         the number in "command" of NAV_SCRIPT_TIME that is meant for this script (default 1)
    ALT         m above the ground for the release when arg1 is 0 (default 3)
    MAX_DN      m that it may descend at most, from the height that it climbs back to (default 20)
    RADIUS      m from the waypoint at most when it releases (default 2)
    TILT        degrees of roll or pitch at most (default 10)
    WIND        m/s of estimated wind at most. 0: not checked (default 0)
    SETTLE_S    seconds in a row that all of that has to hold (default 2)
    WAIT_S      seconds that it waits for that at most (default 10)
    OPEN_S      seconds that the servo stays open (default 2)
    PWM_OPEN    (default 1900)
    PWM_SHUT    (default 1100)
    SRV_FN      function of the servo, as in SERVOn_FUNCTION (default 94, Script1)
    TIME_S      seconds for all of it at most, without the climb back (default 120)
    ARRIVE      m from the waypoint at most when the command begins (default 5)
--]]

local PARAM_TABLE_KEY = 92         -- one script only may use a key on a flight controller
local PARAM_TABLE_PREFIX = "DHDL_"

local SEV_CRITICAL, SEV_WARNING, SEV_INFO = 2, 4, 6
local PERIOD_MS = 200
local DOWN = 25                    -- the orientation of a rangefinder that looks down
local RANGE_GOOD = 4               -- RangeFinder::Status::Good
local AT_HEIGHT = 0.3              -- m: so near to the height of the release counts as there
local SLOW = 0.5                   -- m/s over ground
local NO_RANGE_FOR_MS = 3000       -- a rangefinder that says nothing for so long is not there
local UP_FOR_MS = 60000            -- a climb back that takes longer is given up: the next item of the mission has its own height

local function bind_add_param(name, index, default_value)
    assert(param:add_param(PARAM_TABLE_KEY, index, name, default_value), "DHDL: could not add " .. name)
    return Parameter(PARAM_TABLE_PREFIX .. name)
end

assert(param:add_table(PARAM_TABLE_KEY, PARAM_TABLE_PREFIX, 15), "DHDL: could not add the parameter table")
local ENABLE = bind_add_param("ENABLE", 1, 0)
local CMD = bind_add_param("CMD", 2, 1)
local ALT = bind_add_param("ALT", 3, 3)
local MAX_DN = bind_add_param("MAX_DN", 4, 20)
local RADIUS = bind_add_param("RADIUS", 5, 2)
local TILT = bind_add_param("TILT", 6, 10)
local WIND = bind_add_param("WIND", 7, 0)
local SETTLE_S = bind_add_param("SETTLE_S", 8, 2)
local WAIT_S = bind_add_param("WAIT_S", 9, 10)
local OPEN_S = bind_add_param("OPEN_S", 10, 2)
local PWM_OPEN = bind_add_param("PWM_OPEN", 11, 1900)
local PWM_SHUT = bind_add_param("PWM_SHUT", 12, 1100)
local SRV_FN = bind_add_param("SRV_FN", 13, 94)
local TIME_S = bind_add_param("TIME_S", 14, 120)
local ARRIVE = bind_add_param("ARRIVE", 15, 5)

local seen_id = nil         -- of the last NAV_SCRIPT_TIME that was looked at, whoever it was for
local run = nil             -- what is being done for the command that runs, or nil
local shut_once = false     -- the servo was put to "shut" after the script was switched on
local opened_at = {}        -- items of the mission at which the servo has opened in this flight

local NAV_WAYPOINT, NAV_SPLINE_WAYPOINT = 16, 82
local FRAME_ABOVE_SEA, FRAME_ABOVE_HOME, FRAME_ABOVE_SEA_INT, FRAME_ABOVE_HOME_INT = 0, 3, 5, 6     -- MAV_FRAME_GLOBAL...

local function now_ms()
    return millis():tofloat()
end

local function say(severity, text)
    gcs:send_text(severity, "DHDL: " .. text)
end

local function shut()
    SRV_Channels:set_output_pwm(math.floor(SRV_FN:get()), math.floor(PWM_SHUT:get()))
end

--- Metres above the sea of a place
local function height_of(place)
    return place:alt() / 100
end

--- Roll or pitch, whichever is more, in degrees
local function tilt()
    local roll = ahrs.get_roll_rad and ahrs:get_roll_rad() or ahrs:get_roll()
    local pitch = ahrs.get_pitch_rad and ahrs:get_pitch_rad() or ahrs:get_pitch()
    return math.deg(math.max(math.abs(roll), math.abs(pitch)))
end

--- Sends the vehicle to `height` m above the sea, above the place. Returns whether the vehicle has taken it
local function go_to(height)
    local target = (run.above or run.place):copy()
    target:alt(math.floor(height * 100 + 0.5))
    run.target = height
    return vehicle:set_target_location(target)
end

--- Ends the command: the mission goes on
local function finish()
    vehicle:nav_script_time_done(run.id)
    run = nil
end

--- Back up to where it began. `why`: it has refused, and that is said once; nil: the servo has opened
local function climb(why)
    if why then
        run.refused = why
        say(SEV_CRITICAL, "refused: " .. why)
    end
    run.stage = "up"
    run.up_since = now_ms()
    if not go_to(run.top) then
        say(SEV_CRITICAL, "the climb back was not taken")
        finish()
    end
end

--- What keeps it from releasing now, or nil
local function not_settled(here, range)
    local away = here:get_distance(run.place)
    if away > RADIUS:get() then
        return string.format("%.1f m from the place", away)
    end
    local tilted = tilt()
    if tilted > TILT:get() then
        return string.format("tilted %.0f deg", tilted)
    end
    local over_ground = ahrs:groundspeed_vector()
    if over_ground and over_ground:length() > SLOW then
        return string.format("moving %.1f m/s", over_ground:length())
    end
    if not range or math.abs(range - run.release) > AT_HEIGHT + 0.2 then
        return "not at the height"
    end
    if WIND:get() > 0 then
        local wind = ahrs:wind_estimate()
        local speed = wind and math.sqrt(wind:x() ^ 2 + wind:y() ^ 2)
        if speed and speed > WIND:get() then
            return string.format("wind %.1f m/s", speed)
        end
    end
    return nil
end

--- The waypoint before the command that runs, at the height of `here`, or nil. And its own height in m above the sea, when the
--- mission gives that above home or above the sea: above the terrain it is not known here
local function waypoint_before(here, index)
    local item = index and index > 0 and mission:get_item(index - 1)
    if not item or (item:command() ~= NAV_WAYPOINT and item:command() ~= NAV_SPLINE_WAYPOINT) or (item:x() == 0 and item:y() == 0) then
        return nil
    end
    local place = here:copy()
    place:lat(item:x())
    place:lng(item:y())
    local height = nil
    local frame = item:frame()
    if frame == FRAME_ABOVE_HOME or frame == FRAME_ABOVE_HOME_INT then
        local home = ahrs:get_home()
        height = home and height_of(home) + item:z()
    elseif frame == FRAME_ABOVE_SEA or frame == FRAME_ABOVE_SEA_INT then
        height = item:z()
    end
    return place, height
end

local function begin(id, arg1)
    local here = ahrs:get_location()
    run = {id = id, began_ms = now_ms(), stage = "down", opened = false}
    -- Refused before it has gone down. Low down (the item was begun anew after another mode) it first climbs to the height of
    -- the waypoint, straight up where it is: the next item of the mission is flown from there, and not from 4 m
    local function refuse(why)
        say(SEV_CRITICAL, "refused: " .. why)
        if here and run.top and height_of(here) < run.top - 1 then
            run.refused = why
            run.above = here
            run.stage = "up"
            run.up_since = now_ms()
            if go_to(run.top) then
                return
            end
            say(SEV_CRITICAL, "the climb back was not taken")
        end
        finish()
    end
    if not here then
        return refuse("no position")
    end
    run.index = mission:get_current_nav_index()
    local waypoint_height
    run.place, waypoint_height = waypoint_before(here, run.index)
    if not run.place then
        return refuse("no waypoint before the command")
    end
    run.top = math.max(height_of(here), waypoint_height or height_of(here))
    -- After another mode ArduPilot begins the item anew when Auto is taken again, wherever the vehicle is then
    local away = here:get_distance(run.place)
    if away > ARRIVE:get() then
        return refuse(string.format("%.0f m from its waypoint", away))
    end
    if opened_at[run.index] then
        return refuse("the servo has opened here before")
    end
    run.release = (arg1 and arg1 > 0) and arg1 or ALT:get()
    run.floor = run.top - math.max(0, MAX_DN:get())
    if not rangefinder:has_orientation(DOWN) then
        return refuse("no rangefinder that looks down")
    end
    -- Never down without the ground in sight: a rangefinder that is wrong would end that on the ground
    if rangefinder:status_orient(DOWN) ~= RANGE_GOOD then
        return refuse("the ground is not seen from here")
    end
    say(SEV_INFO, string.format("down to %.1f m above the ground", run.release))
end

local function down(here, status, range)
    local now = now_ms()
    local at = height_of(here)
    if status ~= RANGE_GOOD then
        -- Lost, whatever it says: "too far" is what some say when they have no signal. It stays where it is and waits a little
        if not run.no_range_since then
            run.no_range_since = now
            if not go_to(at) then
                climb("the stop was not taken")
            end
        elseif now - run.no_range_since > NO_RANGE_FOR_MS then
            climb("the rangefinder has lost the ground")
        end
        return
    end
    run.no_range_since = nil
    if math.abs(range - run.release) <= AT_HEIGHT then
        run.stage = "settle"
        run.settle_began_ms = now
        run.settled_since = nil
        return
    end
    local wanted = math.max(run.floor, at - (range - run.release))
    if at - run.floor < AT_HEIGHT and wanted <= run.floor then
        climb(string.format("no ground %.0f m below", run.top - run.floor))
        return
    end
    if not run.target or math.abs(wanted - run.target) > AT_HEIGHT then
        if not go_to(wanted) then
            climb("the descent was not taken")
        end
    end
end

local function settle(here, status, range)
    local now = now_ms()
    local why = not_settled(here, status == RANGE_GOOD and range or nil)
    if why then
        run.settled_since = nil
        if now - run.settle_began_ms > WAIT_S:get() * 1000 then
            climb(why)
        end
        return
    end
    run.settled_since = run.settled_since or now
    if now - run.settled_since >= SETTLE_S:get() * 1000 then
        SRV_Channels:set_output_pwm(math.floor(SRV_FN:get()), math.floor(PWM_OPEN:get()))
        run.opened = true
        opened_at[run.index] = true
        run.open_since = now
        run.stage = "open"
        say(SEV_INFO, string.format("released %.1f m above the ground", range))
    end
end

local function update()
    if ENABLE:get() < 1 then
        if run then
            shut()
            say(SEV_CRITICAL, run.opened and "switched off after the servo had opened" or "switched off, the servo has not opened")
            finish()
        end
        shut_once = false
        return update, PERIOD_MS
    end
    if not arming:is_armed() then
        opened_at = {}                          -- the next flight is another one
    end
    if not shut_once then
        shut()
        shut_once = true
    end

    local id, cmd, arg1 = vehicle:nav_script_time()
    if run and id ~= run.id then
        -- The command is over, and not by this script: another mode, or the timeout of the mission item
        shut()
        say(SEV_CRITICAL, run.opened and "interrupted after the servo had opened" or "interrupted, the servo has not opened")
        run = nil
    end
    if not id then
        seen_id = nil
        return update, PERIOD_MS
    end
    if not run then
        if id == seen_id then
            return update, PERIOD_MS            -- finished, refused, or meant for another script
        end
        seen_id = id
        if cmd ~= math.floor(CMD:get()) then
            return update, PERIOD_MS
        end
        begin(id, arg1)
        if not run then
            return update, PERIOD_MS
        end
    end

    local now = now_ms()
    local here = ahrs:get_location()
    local busy = run.stage == "up" or run.stage == "open"       -- nothing is refused any more
    if not here then
        if not busy then
            climb("no position")
        end
        return update, PERIOD_MS
    end
    if not busy and now - run.began_ms > TIME_S:get() * 1000 then
        climb(string.format("more than %.0f s", TIME_S:get()))
        return update, PERIOD_MS
    end

    local status = rangefinder:status_orient(DOWN)
    local range = rangefinder:distance_orient(DOWN)
    if run.stage == "down" then
        down(here, status, range)
    elseif run.stage == "settle" then
        settle(here, status, range)
    elseif run.stage == "open" then
        if now - run.open_since >= OPEN_S:get() * 1000 then
            shut()
            climb(nil)
        end
    elseif run.stage == "up" then
        if math.abs(height_of(here) - run.top) < 1 then
            if run.refused and not opened_at[run.index] then
                say(SEV_WARNING, "back up, the load is still on board")
            else
                say(SEV_INFO, "back up, the mission goes on")
            end
            finish()
        elseif now - run.up_since > UP_FOR_MS then
            say(SEV_CRITICAL, string.format("not back up after %.0f s", UP_FOR_MS / 1000))
            finish()
        end
    end
    return update, PERIOD_MS
end

--- An error in update() must not end the script silently: it is said, the servo is shut, and the script goes on
local function protected()
    local ok, again, period = pcall(update)
    if not ok then
        say(SEV_CRITICAL, "error: " .. tostring(again))
        pcall(shut)
        return protected, 5000
    end
    return protected, period or PERIOD_MS
end

say(SEV_INFO, "loaded")
return protected, PERIOD_MS
