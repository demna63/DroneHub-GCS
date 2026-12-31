--[[
  DroneHub energy guard for ArduCopter (4.7).

  While the vehicle flies by itself (Auto or Guided) this script works out once a second how much of the battery the way back
  takes, and orders RTL when what is left would no longer cover that way plus the reserve. It needs no link: the ground station
  only reads what it says.

  What it never does: arm, take off, go on with a mission, or act against the pilot. When the pilot takes another mode after
  the script has ordered RTL, the script says so and does nothing more until the vehicle is disarmed.

  It is not the battery failsafe. BATT_LOW_* and BATT_CRT_* of ArduPilot stay as they are and act when this script is wrong
  or not running.

  The way back is the one RTL takes (AP_Rally::calc_best_rally_or_home_location): to the nearest rally point when it is not
  farther than RALLY_LIMIT_KM (0.3 km unless it is set; 0: no limit) and nearer than home, or when RALLY_INCL_HOME is 0;
  else home. A rally point farther than the limit is not where RTL goes, however near it is compared with home.
  The height of a rally point is the one the vehicle flies there at. How far below it the ground is, the vehicle does not
  know: DHEG_RALLY_DN is how much lower than home the ground at the rally points may be, and that much descent is counted more.

  How much the way back takes:
    time    = stopping and turning round (2 * speed / WP_ACC) + climb to the height of RTL (when below it)
              + distance / speed + RTL_LOIT_TIME + descent
    current = the average of the last DHEG_AVG_S seconds in the air,
              times (1 + DHEG_WIND_K * headwind / speed) on the way back
    needed  = time * current, and DHEG_MORE percent more
  DHEG_MORE is for what is not counted: slowing down at home, the time until the landing is noticed, and the current that
  rises as the voltage falls. Measured in the simulator (ArduCopter 4.7, no wind): the way back took 8 % longer than counted
  and 4 % more current. On a real airframe it has to be measured again from a log.

  Every message fits the 50 characters of a STATUSTEXT, so the numbers come in two lines.
  The headwind comes from the wind estimate of the EKF. A copter has one only with EK3_DRAG_BCOEF_X/Y set; without them the
  headwind counts as 0, and the script says so once. Then a way out with the wind in the back is judged too well: set the
  reserve higher, or set the drag parameters.

  DHEG_WIND_K is a guess until it is measured on the airframe: 1 means that a headwind as fast as the vehicle doubles the
  current.

  Parameters (DHEG_):
    ENABLE      0: does nothing. 1: warns and orders RTL
    RESERVE     percent of the capacity that has to be left after landing (default 25)
    WARN        percent more than that at which it warns (default 10)
    SPEED       m/s over ground on the way back. 0: the speed of RTL, or of the waypoints when that is 0
    WIND_K      see above (default 1)
    AVG_S       seconds of the average of the current (default 30)
    MIN_ALT     m above home below which it does nothing: takeoff and landing (default 5)
    MORE        percent added to what the way back is counted to take (default 15)
    RALLY_DN    m that the ground at a rally point may lie below home (default 0): in the mountains, set it
--]]

local PARAM_TABLE_KEY = 91         -- one script only may use a key on a flight controller
local PARAM_TABLE_PREFIX = "DHEG_"

local MODE_AUTO, MODE_GUIDED, MODE_RTL = 3, 4, 6
local SEV_CRITICAL, SEV_WARNING, SEV_INFO = 2, 4, 6
local PERIOD_MS = 1000
local HOLDS = 3                    -- so many checks in a row before it acts: one bad reading orders nothing
local SAY_EVERY_MS = 30000

local function bind_add_param(name, index, default_value)
    assert(param:add_param(PARAM_TABLE_KEY, index, name, default_value), "DHEG: could not add " .. name)
    return Parameter(PARAM_TABLE_PREFIX .. name)
end

assert(param:add_table(PARAM_TABLE_KEY, PARAM_TABLE_PREFIX, 9), "DHEG: could not add the parameter table")
local ENABLE = bind_add_param("ENABLE", 1, 0)
local RESERVE = bind_add_param("RESERVE", 2, 25)
local WARN = bind_add_param("WARN", 3, 10)
local SPEED = bind_add_param("SPEED", 4, 0)
local WIND_K = bind_add_param("WIND_K", 5, 1)
local AVG_S = bind_add_param("AVG_S", 6, 30)
local MIN_ALT = bind_add_param("MIN_ALT", 7, 5)
local MORE = bind_add_param("MORE", 8, 15)
local RALLY_DN = bind_add_param("RALLY_DN", 9, 0)

--- A parameter of the vehicle in metres or m/s, whatever this firmware calls it: newer ArduCopter has the names in metres
--- (WP_SPD), older has them in centimetres (WPNAV_SPEED). Returns a function that gives the value, or nil when it has neither
local function metric(in_metres, in_centimetres)
    local parameter = Parameter()
    if parameter:init(in_metres) then
        return function() return parameter:get() end
    end
    if parameter:init(in_centimetres) then
        return function()
            local value = parameter:get()
            return value and value / 100
        end
    end
    return function() return nil end
end

local wp_speed = metric("WP_SPD", "WPNAV_SPEED")
local wp_speed_up = metric("WP_SPD_UP", "WPNAV_SPEED_UP")
local wp_speed_down = metric("WP_SPD_DN", "WPNAV_SPEED_DN")
local rtl_speed = metric("RTL_SPEED_MS", "RTL_SPEED")       -- 0: the speed of the waypoints
local rtl_height = metric("RTL_ALT_M", "RTL_ALT")
local land_speed = metric("LAND_SPD_MS", "LAND_SPEED")
local land_slow_below = metric("LAND_ALT_LOW_M", "LAND_ALT_LOW")
local wp_accel = metric("WP_ACC", "WPNAV_ACCEL")

--- Seconds that RTL waits above home before it descends. In milliseconds on the vehicle
local function rtl_waits()
    local parameter = Parameter()
    if parameter:init("RTL_LOIT_TIME") then
        return (parameter:get() or 0) / 1000
    end
    return 0
end

local average_amps = nil    -- of the time in the air
local short = 0             -- checks in a row in which the battery did not cover the way back
local near = 0              -- checks in a row near the edge of the circle of a rally point, with the way home not covered
local ordered = false       -- RTL was ordered by this script, in this flight
local stood_down = false    -- the pilot has taken over after that
local last_said_ms = {}     -- of say_sometimes(), for each kind. None: not yet, so the first one is said at once
local said_no_capacity = false
local not_a_number = 0      -- readings of the current in a row
local said_no_wind = false
local said_no_speeds = false

local function now_ms()
    return millis():tofloat()
end

local function say(severity, text)
    gcs:send_text(severity, "DHEG: " .. text)
end

--- Not more often than every SAY_EVERY_MS
--- `kind`: a refused RTL is not kept silent because a warning was said just before
local function say_sometimes(kind, severity, text, more)
    local now = now_ms()
    if not last_said_ms[kind] or now - last_said_ms[kind] >= SAY_EVERY_MS then
        last_said_ms[kind] = now
        say(severity, text)
        say(severity, more)
    end
end

local function number_of(name, default)
    local parameter = Parameter()
    if parameter:init(name) then
        return parameter:get() or default
    end
    return default
end

local ABOVE_HOME = 1    -- Location::AltFrame

--- Where RTL goes, as AP_Rally::calc_best_rally_or_home_location decides it. Returns the place, the distance, and for a rally
--- point its height above home (nil for home) and how many metres the vehicle may still go away from it before RTL goes
--- home instead (nil without a limit). `home_only`: as if there were no rally points
local function way_back(here, home_only)
    local home = ahrs:get_home()
    local to_home = here:get_distance(home)
    if home_only then
        return home, to_home, nil, nil
    end
    local nearest, to_nearest = nil, nil
    local index = 0
    while true do
        local point = rally:get_rally_location(index)
        if not point then
            break
        end
        local to_point = here:get_distance(point)
        if not to_nearest or to_point < to_nearest then
            nearest, to_nearest = point, to_point
        end
        index = index + 1
    end
    if not nearest then
        return home, to_home, nil, nil
    end
    local limit = number_of("RALLY_LIMIT_KM", 0.3)
    if limit > 0 and to_nearest > limit * 1000 then
        return home, to_home, nil, nil  -- all of them are too far: RTL goes home, also when home is farther
    end
    local with_home = number_of("RALLY_INCL_HOME", 1) >= 1
    if with_home and to_nearest >= to_home then
        return home, to_home, nil, nil
    end
    local above_home = 0
    local copy = nearest:copy()
    if copy:change_alt_frame(ABOVE_HOME) then
        above_home = copy:alt() / 100
    end
    -- Beyond the limit RTL goes home whatever RALLY_INCL_HOME says (AP_Rally::find_nearest_rally_point)
    return nearest, to_nearest, above_home, limit > 0 and (limit * 1000 - to_nearest) or nil
end

--- m/s against the vehicle on the way to `target`. 0 when the EKF has no wind estimate
local function headwind(here, target)
    local wind = ahrs:wind_estimate()
    if not wind or (wind:x() == 0 and wind:y() == 0) then
        if not said_no_wind then
            said_no_wind = true
            say(SEV_WARNING, "no wind estimate, the headwind counts as 0")
        end
        return 0
    end
    local bearing = here:get_bearing(target)
    -- The wind is where the air goes to, north and east. Along the way it helps, against it it is a headwind
    local along = wind:x() * math.cos(bearing) + wind:y() * math.sin(bearing)
    return math.max(0, -along)
end

--- Seconds of the way back, and mAh that it takes. nil when something that is needed is not known
local function needed(here, height, home_only)
    local speed = SPEED:get()
    if speed <= 0 then
        speed = rtl_speed() or 0
    end
    if speed <= 0 then
        speed = wp_speed() or 0
    end
    local up, down, land = wp_speed_up() or 0, wp_speed_down() or 0, land_speed() or 0
    if speed <= 0 or up <= 0 or down <= 0 or land <= 0 or not average_amps then
        if not said_no_speeds then
            said_no_speeds = true
            say(SEV_CRITICAL, "speed of the way back unknown: not watching")
        end
        return nil
    end
    local target, distance, rally_height, to_edge = way_back(here, home_only)
    -- RTL flies at the highest of where it is, RTL_ALT and the height of the rally point (mode_rtl.cpp)
    local return_height = math.max(height, rtl_height() or 0, rally_height or 0)
    -- Down to the ground, which at a rally point may be lower than home
    local to_ground = return_height + (rally_height and math.max(0, RALLY_DN:get()) or 0)
    local slow_below = math.min(to_ground, land_slow_below() or 10)
    local accel = wp_accel() or 0
    local seconds = (accel > 0 and 2 * speed / accel or 0) + (return_height - height) / up + distance / speed
                  + rtl_waits() + (to_ground - slow_below) / down + slow_below / land
    local against = headwind(here, target)
    local amps = average_amps * (1 + WIND_K:get() * against / speed)
    -- Not counted with more current: climbing and descending are short, and the reserve is for what is not counted
    return seconds, amps * seconds / 3.6 * (1 + math.max(0, MORE:get()) / 100), distance, against, to_edge
end

local function update()
    if ENABLE:get() < 1 then
        return update, PERIOD_MS
    end

    if not arming:is_armed() then
        average_amps, short, ordered, stood_down = nil, 0, false, false
        return update, PERIOD_MS
    end

    local capacity = battery:pack_capacity_mah(0)
    local consumed = battery:consumed_mah(0)
    local amps = battery:current_amps(0)
    if amps and amps ~= amps then
        -- Not a number: one such reading would stay in the average until the vehicle is disarmed. When it goes on, it is said
        not_a_number = not_a_number + 1
        if not_a_number >= 5 and not said_no_capacity then
            said_no_capacity = true
            say(SEV_CRITICAL, "no battery capacity or current: not watching")
        end
        return update, PERIOD_MS
    end
    not_a_number = 0
    if not capacity or capacity <= 0 or not consumed or not amps then
        if not said_no_capacity then
            said_no_capacity = true
            say(SEV_CRITICAL, "no battery capacity or current: not watching")
        end
        return update, PERIOD_MS
    end

    if not vehicle:get_likely_flying() then
        return update, PERIOD_MS
    end

    -- An average that forgets: after AVG_S seconds an old value counts for about a third
    local seconds_of_average = math.max(1, AVG_S:get())
    local weight = math.min(1, (PERIOD_MS / 1000) / seconds_of_average)
    average_amps = average_amps and (average_amps + weight * (amps - average_amps)) or amps

    local mode = vehicle:get_mode()
    if ordered then
        if not stood_down and mode ~= MODE_RTL then
            stood_down = true
            say(SEV_WARNING, "mode changed after its RTL: it stands down")
        end
        return update, PERIOD_MS
    end
    if mode ~= MODE_AUTO and mode ~= MODE_GUIDED then
        short = 0
        near = 0
        return update, PERIOD_MS
    end

    local here = ahrs:get_location()
    if not here or not ahrs:home_is_set() then
        return update, PERIOD_MS
    end
    local height = -ahrs:get_relative_position_D_home()
    if height < MIN_ALT:get() then
        short = 0
        near = 0
        return update, PERIOD_MS
    end

    local seconds, back_mah, distance, against, to_edge = needed(here, height)
    if not seconds then
        return update, PERIOD_MS
    end
    local left = capacity - consumed
    local reserve = capacity * RESERVE:get() / 100
    local warn = capacity * WARN:get() / 100
    -- A rally point counts for RTL only within RALLY_LIMIT_KM of it. One step beyond that RTL goes home, and the way back is
    -- suddenly the whole way home: in the simulator that was 1900 mAh instead of 400 from one second to the next, and 21.9 %
    -- were left of 25. So before the vehicle leaves that circle, the way home has to be covered, or it turns back to the point
    -- How far it gets until this script has acted: at the speed it flies with now, which may be more than that of the way back
    -- (with RTL at 5 m/s and the flight at 10 m/s the edge was passed before the third check, and 0.4 % were left)
    local flies = math.max(wp_speed() or 0, rtl_speed() or 0, SPEED:get())
    local over_ground = ahrs:groundspeed_vector()
    if over_ground then
        flies = math.max(flies, over_ground:length())
    end
    local ahead = flies * (HOLDS + 2) * (PERIOD_MS / 1000)
    local last_chance = false
    local leaves = to_edge and to_edge < ahead
    -- Near the edge with the way home not covered: counted whatever the direction, so that a turn out of the circle is
    -- answered at the first check after it. Counted only from the turn on, RTL was ordered 10 to 20 m beyond the edge
    -- (review of #296), and went home
    local home_short = false
    if leaves then
        local home_seconds, home_mah = needed(here, height, true)
        home_short = home_seconds and left - home_mah - 2 * HOLDS * (PERIOD_MS / 1000) * home_mah / home_seconds < reserve
    end
    near = home_short and near + 1 or 0
    -- Where it will be then, in the direction that it flies in: when RTL still goes to a rally point from there, this one or the
    -- next one whose circle begins before this one ends, nothing is left behind. Standing still it has no direction, and
    -- then the edge alone counts
    if leaves and over_ground and over_ground:length() > 0.5 then
        local there = here:copy()
        local stretch = ahead / over_ground:length()
        there:offset(over_ground:x() * stretch, over_ground:y() * stretch)
        local _, _, rally_there = way_back(there)
        leaves = rally_there == nil
    end
    if leaves and home_short then
        last_chance = true
    end
    local back = string.format("back %.0f m, %.0f s, %.0f mAh", distance, seconds, back_mah)
    local has = string.format("left %.0f, reserve %.0f mAh, headwind %.1f", left, reserve, against)

    -- It acts only after HOLDS checks, and flies on meanwhile: that way out and back is taken off before it is too late.
    -- Without it 22.8 % were left of 25 in the simulator, though the way back took what was counted
    local meanwhile = 2 * HOLDS * (PERIOD_MS / 1000) * back_mah / seconds
    if last_chance or left - back_mah - meanwhile < reserve then
        short = short + 1
        if short >= HOLDS or (last_chance and near >= HOLDS) then
            if vehicle:set_mode(MODE_RTL) then
                ordered = true
                say(SEV_CRITICAL, "RTL: " .. back)
                say(SEV_CRITICAL, has)
                if last_chance then
                    say(SEV_CRITICAL, "beyond this rally point home is too far")
                end
            else
                say_sometimes("refused", SEV_CRITICAL, "RTL refused: " .. back, has)
            end
        end
    else
        short = 0
        if left - back_mah < reserve + warn then
            say_sometimes("soon", SEV_WARNING, "soon back: " .. back, has)
        end
    end
    return update, PERIOD_MS
end

--- An error in update() must not end the script silently: it is said, and the script goes on
local function protected()
    local ok, again, period = pcall(update)
    if not ok then
        say(SEV_CRITICAL, "error: " .. tostring(again))
        return protected, 5000
    end
    return protected, period or PERIOD_MS
end

say(SEV_INFO, "loaded")
return protected, PERIOD_MS
