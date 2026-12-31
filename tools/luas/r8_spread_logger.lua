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
--   2. Turn ragebot/legit OFF (or just don't fire through them) - this
--      script only reads weapon/player props, it changes nothing.
--   3. Equip the R8 and, for each case below, watch the game console
--      (lines prefixed [r8log]):
--        a. stand still, press and HOLD LMB: the hammer cocks and the
--           shot fires by itself while held (SHOT line with atk=1);
--           keep holding LMB, rifle-length shots fire one by one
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

local enabled = ui.new_checkbox("LUA", "A", "R8 spread/inaccuracy logger")
ui.set(enabled, true)

local function prop(ent, name)
    local ok, value = pcall(entity.get_prop, ent, name)
    if ok then
        return value
    end
    return nil
end

local function f6(value)
    if type(value) ~= "number" then
        return "nil"
    end
    return string.format("%.6f", value)
end

local function f2(value)
    if type(value) ~= "number" then
        return "nil"
    end
    return string.format("%.2f", value)
end

local function i0(value)
    if type(value) ~= "number" then
        return "nil"
    end
    return string.format("%d", value)
end

local last_key = nil
local last_clip = nil

local function on_setup_command(cmd)
    if not enabled:get() then
        return
    end

    local me = entity.get_local_player()
    if me == nil then
        return
    end

    local weapon = prop(me, "m_hActiveWeapon")
    if weapon == nil then
        return
    end

    if prop(weapon, "m_iItemDefinitionIndex") ~= 64 then
        last_key = nil
        last_clip = nil
        return
    end

    local vx, vy, vz = entity.get_prop(me, "m_vecVelocity")
    local speed2d = -1
    if type(vx) == "number" and type(vy) == "number" then
        speed2d = math.sqrt(vx * vx + vy * vy)
    end

    local flags = prop(me, "m_fFlags") or -1
    local ducking = 0
    if type(flags) == "number" and (flags & 6) ~= 0 then
        ducking = 1
    end

    local curtime = globals.curtime()
    local postpone = prop(weapon, "m_flPostponeFireReadyTime")
    local postpone_delta = -999
    if type(postpone) == "number" then
        postpone_delta = postpone - curtime
    end

    local attack = cmd.in_attack and 1 or 0
    local attack2 = cmd.in_attack2 and 1 or 0
    local cocked = prop(weapon, "m_bCocked")

    local spread = prop(weapon, "m_flSpread")
    local penalty = prop(weapon, "m_fAccuracyPenalty")
    local recoil = prop(weapon, "m_flRecoilIndex")
    local mode = prop(weapon, "m_iWeaponMode")
    local clip = prop(weapon, "m_iClip1")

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
        tostring(prop(me, "m_iShotsFired")),
        string.format("%.1f", speed2d),
        string.format("%.3f", postpone_delta),
    }, "|")

    local fired = type(clip) == "number" and type(last_clip) == "number" and clip < last_clip
    last_clip = clip

    if key == last_key and not fired then
        return
    end
    last_key = key

    client.log(string.format(
        "[r8log]%s tick=%s spread=%s penalty=%s recoil=%s mode=%s cocked=%s " ..
        "atk=%d atk2=%d duck6=%d flags=%s duckamt=%s sf=%s speed2d=%s " ..
        "clip=%s postponeDelta=%s nextPriDelta=%s nextSecDelta=%s",
        fired and " SHOT" or "",
        i0(globals.tickcount()),
        f6(spread),
        f6(penalty),
        f6(recoil),
        i0(mode),
        tostring(cocked),
        attack,
        attack2,
        ducking,
        i0(flags),
        f2(prop(me, "m_flDuckAmount")),
        i0(prop(me, "m_iShotsFired")),
        f2(speed2d),
        i0(clip),
        f2(postpone_delta),
        f2(type(prop(weapon, "m_flNextPrimaryAttack")) == "number"
            and prop(weapon, "m_flNextPrimaryAttack") - curtime or nil),
        f2(type(prop(weapon, "m_flNextSecondaryAttack")) == "number"
            and prop(weapon, "m_flNextSecondaryAttack") - curtime or nil)))
end

client.set_event_callback("setup_command", on_setup_command)
client.log("[r8log] loaded - equip R8, hold/release LMB and RMB standing and ducking")
