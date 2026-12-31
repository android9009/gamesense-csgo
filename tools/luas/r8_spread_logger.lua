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
--      numeric handle in this API, there is no :get() method on it.
--      If pasting into an existing lua, paste the WHOLE file content
--      as its own block - do not merge into another setup_command.)
--   2. Turn ragebot/legit OFF (or just don't fire through them) - this
--      script only reads weapon/player props, it changes nothing.
--   3. Equip the R8. You should see "[r8log] R8 detected" once.
--      Then fire the cases below, watching the game console: a
--      [r8log] SHOT line is printed ONLY when a shot is fired, with
--      the values captured on the tick the shot went off. No spam.
--        a. stand still, press and HOLD LMB: the hammer cocks and the
--           shot fires by itself while held (atk=1 in the line)
--        b. tap LMB quickly and release during the cock (no shot,
--           no log line - the revolver just drops the hammer back)
--        c. stand still, press RMB (secondary/instant shot)
--        d. same as (a) and (c) while crouched (duck)
--        e. same as (a) while walking/jumping, if easy
--   4. Copy the [r8log] SHOT lines and send them back.
--      If you see neither "loaded" nor "R8 detected", the script is
--      not running at all (not reloaded / checkbox off / load error).
--
-- sawAtk2/sawCocked tell how the shot was fired: secondary (RMB) sets
-- sawAtk2=true; a held-LMB cocked shot has sawCocked=true.
-- "nil" means the prop does not exist in this build's tables - that
-- is useful information too.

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

local r8_prev = nil
local r8_saw_atk2 = false
local r8_saw_cocked = false
local r8_seen = false
local r8_last_error = nil

local function r8_tick(cmd)
    if not ui.get(r8_enabled) then
        return
    end

    local me = entity.get_local_player()
    if me == nil then
        return
    end

    -- Weapon index: get_player_weapon is the reliable API for this;
    -- fall back to the m_hActiveWeapon handle prop.
    local weapon = nil
    if entity.get_player_weapon ~= nil then
        weapon = entity.get_player_weapon(me)
    end
    if weapon == nil then
        weapon = r8_prop(me, "m_hActiveWeapon")
    end
    if weapon == nil then
        return
    end

    -- Hard gate only on a KNOWN different weapon: if the definition
    -- index prop is unavailable (nil), keep tracking instead of
    -- silently ignoring every tick.
    local defindex = r8_prop(weapon, "m_iItemDefinitionIndex")
    if type(defindex) == "number" and defindex ~= 64 then
        r8_prev = nil
        r8_seen = false
        r8_saw_atk2 = false
        r8_saw_cocked = false
        return
    end

    if not r8_seen then
        r8_seen = true
        client.log("[r8log] R8 detected - shooting will log (defindex=" ..
            tostring(defindex) .. ")")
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

    local next_pri = r8_prop(weapon, "m_flNextPrimaryAttack")
    local next_sec = r8_prop(weapon, "m_flNextSecondaryAttack")

    local cocked = r8_prop(weapon, "m_bCocked")
    if cmd.in_attack2 then
        r8_saw_atk2 = true
    end
    if cocked == true then
        r8_saw_cocked = true
    end

    -- Snapshot of this tick; printed on the NEXT tick if a shot was
    -- fired, i.e. these are the values on the tick the shot went off.
    local snap = {
        tick = globals.tickcount(),
        spread = r8_prop(weapon, "m_flSpread"),
        penalty = r8_prop(weapon, "m_fAccuracyPenalty"),
        recoil = r8_prop(weapon, "m_flRecoilIndex"),
        mode = r8_prop(weapon, "m_iWeaponMode"),
        cocked = cocked,
        atk = cmd.in_attack and 1 or 0,
        atk2 = cmd.in_attack2 and 1 or 0,
        ducking = ducking,
        flags = flags,
        duckamt = r8_prop(me, "m_flDuckAmount"),
        sf = r8_prop(me, "m_iShotsFired"),
        speed2d = speed2d,
        clip = r8_prop(weapon, "m_iClip1"),
        postpone_delta = postpone_delta,
        next_pri_delta = type(next_pri) == "number" and next_pri - curtime or nil,
        next_sec_delta = type(next_sec) == "number" and next_sec - curtime or nil,
    }

    -- Shot detection: clip went down OR shots-fired went up since the
    -- previous tick (either prop alone can be missing in some builds).
    local fired = false
    if r8_prev ~= nil then
        if type(snap.clip) == "number" and type(r8_prev.clip) == "number"
            and snap.clip < r8_prev.clip then
            fired = true
        end
        if type(snap.sf) == "number" and type(r8_prev.sf) == "number"
            and snap.sf > r8_prev.sf then
            fired = true
        end
    end

    if fired then
        local s = r8_prev
        client.log(string.format(
            "[r8log] SHOT tick=%s spread=%s penalty=%s recoil=%s mode=%s cocked=%s " ..
            "atk=%d atk2=%d sawAtk2=%s sawCocked=%s duck6=%d flags=%s duckamt=%s sf=%s " ..
            "speed2d=%s clip=%s postponeDelta=%s nextPriDelta=%s nextSecDelta=%s",
            r8_i0(s.tick),
            r8_f6(s.spread),
            r8_f6(s.penalty),
            r8_f6(s.recoil),
            r8_i0(s.mode),
            tostring(s.cocked),
            s.atk,
            s.atk2,
            tostring(r8_saw_atk2),
            tostring(r8_saw_cocked),
            s.ducking,
            r8_i0(s.flags),
            r8_f2(s.duckamt),
            r8_i0(s.sf),
            r8_f2(s.speed2d),
            r8_i0(s.clip),
            r8_f2(s.postpone_delta),
            r8_f2(s.next_pri_delta),
            r8_f2(s.next_sec_delta)))
        r8_saw_atk2 = false
        r8_saw_cocked = false
    end

    r8_prev = snap
end

local function r8_on_setup_command(cmd)
    local ok, err = pcall(r8_tick, cmd)
    if not ok then
        local text = tostring(err)
        if text ~= r8_last_error then
            r8_last_error = text
            client.log("[r8log] ERROR (once): " .. text)
        end
    end
end

client.set_event_callback("setup_command", r8_on_setup_command)
client.log("[r8log] loaded - logs ONLY on fired shots; equip R8 and fire LMB held / RMB, standing and ducking")
