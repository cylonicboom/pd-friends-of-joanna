-- arena lobby driver (scenarios/arena-lobby.sh). init.lua reloads with every
-- stage, so the match count lives in a session-only persist key.
--
-- host (--dedicated): in the first lobby it appoints cl1 captain from its
--   console, every two seconds until a match starts; twelve seconds into the
--   first match it ends it.
-- cl1 (the captain): in the first lobby picks row 1 and four hard sims with
--   the lines the lobby windows send, then readies. cl2 tries a pick of its
--   own (refused), then readies. Back in the lobby, both ready again.
local HUB = 0x26
local frames, counted, ended = 0, false, false
local done = {}
local function matches() return tonumber(pd.persist_get("~nt_matches") or "0") end
local function once(key, at, line)
  if not done[key] and frames > at then
    done[key] = true
    pd.console(line)
  end
end
pd.on("tick", function()
  local st = pd.stage()
  if not counted then
    counted = true
    if st ~= HUB then pd.persist_set("~nt_matches", tostring(matches() + 1)) end
  end
  frames = frames + 1
  pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = 0 })
  if NETTEST.host then
    if st == HUB and matches() == 0 and frames % 120 == 0 then
      pd.console("captain cl1")
    end
    if st ~= HUB and matches() == 1 and not ended and frames > 60 * 12 then
      ended = true
      pd.console("endmission")
    end
    return
  end
  if st ~= HUB then return end
  if matches() == 0 then
    if NETTEST.name == "cl1" then
      once("match", 60 * 6, "match 1")
      once("sims", 60 * 7, "sims 4 hard")
    else
      once("match", 60 * 6, "match 1")
    end
    once("ready", 60 * 10, "ready")
  else
    once("ready", 60 * 4, "ready")
  end
end)
