--[[
  DroneHub energy guard for ArduCopter (4.7).

  While the vehicle flies by itself (Auto or Guided) this script works out once a second how much of the battery the way back
  takes, and orders RTL when what is left would no longer cover that way plus the reserve. It needs no link: the ground station
  only reads what it says.

  What it never does: arm, take off, go on with a mission, or act against the pilot. When the pilot takes another mode after
  the script has ordered RTL, the script says so and does nothing more until the vehicle is disarmed.

  It is not the battery failsafe. BATT_LOW_* and BATT_CRT_* of ArduPilot stay as they are and act when this script is wrong
  or not running.

  The way back is the one RTL takes: to the nearest of home and the rally points.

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

assert(param:add_table(PARAM_TABLE_KEY, PARAM_TABLE_PREFIX, 8), "DHEG: could not add the parameter table")
local ENABLE = bind_add_param("ENABLE", 1, 0)
local RESERVE = bind_add_param("RESERVE", 2, 25)
local WARN = bind_add_param("WARN", 3, 10)
local SPEED = bind_add_param("SPEED", 4, 0)
local WIND_K = bind_add_param("WIND_K", 5, 1)
local AVG_S = bind_add_param("AVG_S", 6, 30)
local MIN_ALT = bind_add_param("MIN_ALT", 7, 5)
local MORE = bind_add_param("MORE", 8, 15)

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
local ordered = false       -- RTL was ordered by this script, in this flight
local stood_down = false    -- the pilot has taken over after that
local last_said_ms = nil     -- of say_sometimes(). nil: not yet, so the first one is said at once
local said_no_capacity = false
local said_no_wind = false
local said_no_speeds = false

local function now_ms()
    return millis():tofloat()
end

local function say(severity, text)
    gcs:send_text(severity, "DHEG: " .. text)
end

--- Not more often than every SAY_EVERY_MS
local function say_sometimes(severity, text, more)
    local now = now_ms()
    if not last_said_ms or now - last_said_ms >= SAY_EVERY_MS then
        last_said_ms = now
        say(severity, text)
        say(severity, more)
    end
end

--- Where RTL goes: the nearest of home and the rally points
local function way_back(here)
    local target = ahrs:get_home()
    local distance = here:get_distance(target)
    local index = 0
    while true do
        local point = rally:get_rally_location(index)
        if not point then
            break
        end
        local to_point = here:get_distance(point)
        if to_point < distance then
            target, distance = point, to_point
        end
        index = index + 1
    end
    return target, distance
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
local function needed(here, height)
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
    local target, distance = way_back(here)
    local return_height = math.max(height, rtl_height() or 0)
    local slow_below = math.min(return_height, land_slow_below() or 10)
    local accel = wp_accel() or 0
    local seconds = (accel > 0 and 2 * speed / accel or 0) + (return_height - height) / up + distance / speed
                  + rtl_waits() + (return_height - slow_below) / down + slow_below / land
    local against = headwind(here, target)
    local amps = average_amps * (1 + WIND_K:get() * against / speed)
    -- Not counted with more current: climbing and descending are short, and the reserve is for what is not counted
    return seconds, amps * seconds / 3.6 * (1 + math.max(0, MORE:get()) / 100), distance, against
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
            say(SEV_WARNING, "pilot took over after its RTL: stands down")
        end
        return update, PERIOD_MS
    end
    if mode ~= MODE_AUTO and mode ~= MODE_GUIDED then
        short = 0
        return update, PERIOD_MS
    end

    local here = ahrs:get_location()
    if not here or not ahrs:home_is_set() then
        return update, PERIOD_MS
    end
    local height = -ahrs:get_relative_position_D_home()
    if height < MIN_ALT:get() then
        short = 0
        return update, PERIOD_MS
    end

    local seconds, back_mah, distance, against = needed(here, height)
    if not seconds then
        return update, PERIOD_MS
    end
    local left = capacity - consumed
    local reserve = capacity * RESERVE:get() / 100
    local warn = capacity * WARN:get() / 100
    local back = string.format("back %.0f m, %.0f s, %.0f mAh", distance, seconds, back_mah)
    local has = string.format("left %.0f, reserve %.0f mAh, headwind %.1f", left, reserve, against)

    -- It acts only after HOLDS checks, and flies on meanwhile: that way out and back is taken off before it is too late.
    -- Without it 22.8 % were left of 25 in the simulator, though the way back took what was counted
    local meanwhile = 2 * HOLDS * (PERIOD_MS / 1000) * back_mah / seconds
    if left - back_mah - meanwhile < reserve then
        short = short + 1
        if short >= HOLDS then
            if vehicle:set_mode(MODE_RTL) then
                ordered = true
                say(SEV_CRITICAL, "RTL: " .. back)
                say(SEV_CRITICAL, has)
            else
                say_sometimes(SEV_CRITICAL, "RTL refused: " .. back, has)
            end
        end
    else
        short = 0
        if left - back_mah < reserve + warn then
            say_sometimes(SEV_WARNING, "soon back: " .. back, has)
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
