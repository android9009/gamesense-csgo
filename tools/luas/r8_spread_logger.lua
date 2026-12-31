-- R8 (revolver) spread/inaccuracy logger for fix111 tuning.
--
-- Purpose: measure the raw weapon values the cheat's R8 hitchance math
-- is built on, in game, for both fire modes, so the rage constants
-- (field_160 = 0.00252 duck / 0.00592 stand, minus GetSpread) and the
-- legit constants (spread 0.00052, inaccuracy 0.003 duck / 0.0077
-- stand) can be checked against reality and aligned.
--
-- Usage:
--   1. Load in the LUA tab, enable "R8 spread/inaccuracy logger".
--      (Safe to paste into another lua: all locals are r8_-prefixed,
--      and the checkbox is read with ui.get - new_checkbox returns a
--      numeric handle in this API, there is no :get() method on it.)
--   2. Turn ragebot/legit OFF (or just don't fire through them) - this
--      script only reads weapon/player props, it changes nothing.
--   3. Equip the R8 and, for each case below, watch the game console
--      (lines prefixed [r8log]):
--        a. stand still, press and HOLD LMB: the hammer cocks and the
--           shot fires by itself while held (SHOT line with atk=1);
--           keep holding LMB, shots fire one by one
--        b. stand still, tap LMB quickly and release during the cock
--           (revolver just drops the hammer back, no shot - the log
--           line shows the cocked on/off transition without SHOT)
--        c. stand still, press RMB (secondary/instant shot)
--        d. same as (a) and (c) while crouched (duck)
--        e. same as (a) while walking/jumping, if easy
--   4. Copy the [r8log] lines and send them back.
--
-- Lines are printed on any value change (and on every fired shot), so
-- the console stays readable. "nil" means the prop does not exist in
-- this build's tables - that is useful information too.

local r8_enabled = ui.new_checkbox("LUA", "A", "R8 spread/inaccuracy logger")
ui.set(r8_enabled, true)

local function r8_prop(ent, name)
    local ok, value = pcall(entity.get_prop, ent, name)
    if ok then
        return value
    end
    return nil
end

local function r8_f6(value)
    if type(value) ~= "number" then
        return "nil"
    end
    return string.format("%.6f", value)
end

local function r8_f2(value)
    if type(value) ~= "number" then
        return "nil"
    end
    return string.format("%.2f", value)
end

local function r8_i0(value)
    if type(value) ~= "number" then
        return "nil"
    end
    return string.format("%d", value)
end

local r8_last_key = nil
local r8_last_clip = nil

local function r8_on_setup_command(cmd)
    if not ui.get(r8_enabled) then
        return
    end

    local me = entity.get_local_player()
    if me == nil then
        return
    end

    local weapon = r8_prop(me, "m_hActiveWeapon")
    if weapon == nil then
        return
    end

    if r8_prop(weapon, "m_iItemDefinitionIndex") ~= 64 then
        r8_last_key = nil
        r8_last_clip = nil
        return
    end

    local vx, vy, vz = entity.get_prop(me, "m_vecVelocity")
    local speed2d = -1
    if type(vx) == "number" and type(vy) == "number" then
        speed2d = math.sqrt(vx * vx + vy * vy)
    end

    local flags = r8_prop(me, "m_fFlags") or -1
    local ducking = 0
    if type(flags) == "number" and (flags & 6) ~= 0 then
        ducking = 1
    end

    local curtime = globals.curtime()
    local postpone = r8_prop(weapon, "m_flPostponeFireReadyTime")
    local postpone_delta = -999
    if type(postpone) == "number" then
        postpone_delta = postpone - curtime
    end

    local attack = cmd.in_attack and 1 or 0
    local attack2 = cmd.in_attack2 and 1 or 0
    local cocked = r8_prop(weapon, "m_bCocked")

    local spread = r8_prop(weapon, "m_flSpread")
    local penalty = r8_prop(weapon, "m_fAccuracyPenalty")
    local recoil = r8_prop(weapon, "m_flRecoilIndex")
    local mode = r8_prop(weapon, "m_iWeaponMode")
    local clip = r8_prop(weapon, "m_iClip1")

    -- Change key: rounded floats so tiny jitter does not spam the log,
    -- plus every discrete state that matters for the constants.
    local key = table.concat({
        string.format("%.0f", (type(spread) == "number" and spread * 1000000 or -1)),
        string.format("%.0f", (type(penalty) == "number" and penalty * 1000000 or -1)),
        string.format("%.2f", (type(recoil) == "number" and recoil or -1)),
        tostring(mode),
        tostring(cocked),
        tostring(attack2),
        tostring(ducking),
        tostring(r8_prop(me, "m_iShotsFired")),
        string.format("%.1f", speed2d),
        string.format("%.3f", postpone_delta),
    }, "|")

    local fired = type(clip) == "number" and type(r8_last_clip) == "number" and clip < r8_last_clip
    r8_last_clip = clip

    if key == r8_last_key and not fired then
        return
    end
    r8_last_key = key

    client.log(string.format(
        "[r8log]%s tick=%s spread=%s penalty=%s recoil=%s mode=%s cocked=%s " ..
        "atk=%d atk2=%d duck6=%d flags=%s duckamt=%s sf=%s speed2d=%s " ..
        "clip=%s postponeDelta=%s nextPriDelta=%s nextSecDelta=%s",
        fired and " SHOT" or "",
        r8_i0(globals.tickcount()),
        r8_f6(spread),
        r8_f6(penalty),
        r8_f6(recoil),
        r8_i0(mode),
        tostring(cocked),
        attack,
        attack2,
        ducking,
        r8_i0(flags),
        r8_f2(r8_prop(me, "m_flDuckAmount")),
        r8_i0(r8_prop(me, "m_iShotsFired")),
        r8_f2(speed2d),
        r8_i0(clip),
        r8_f2(postpone_delta),
        r8_f2(type(r8_prop(weapon, "m_flNextPrimaryAttack")) == "number"
            and r8_prop(weapon, "m_flNextPrimaryAttack") - curtime or nil),
        r8_f2(type(r8_prop(weapon, "m_flNextSecondaryAttack")) == "number"
            and r8_prop(weapon, "m_flNextSecondaryAttack") - curtime or nil)))
end

client.set_event_callback("setup_command", r8_on_setup_command)
client.log("[r8log] loaded - equip R8, hold/release LMB and RMB standing and ducking")
