-- arena-play driver (scenarios/arena-play.sh). a client readies in the
-- lobby, then wanders the arena: forward, turn, strafe, a shot now and then.
-- the profile is CONTROLMODE_PC, so the right stick (rx/ry) walks and the
-- left looks. wandering finds a pickup only by luck, so the host drops each
-- seat onto one from its console, ten and twenty seconds into the match:
-- two floor pickups in Complex (row 0 of arena-lobby.ini), measured from a
-- run where a walker happened across them.
local SPOTS = { "pos -4957 365 -485", "pos -4760 147 -1012" }
local HUB = 0x26
local Z = 0x2000
local frames, readied = 0, false
pd.on("tick", function()
  frames = frames + 1
  if NETTEST.host then
    if pd.stage() ~= HUB and (frames == 60 * 10 or frames == 60 * 20) then
      for seat = 0, 1 do
        pd.console("teleport player " .. seat .. " " .. SPOTS[(seat + frames // 600) % 2 + 1])
      end
    end
    return
  end
  if pd.stage() == HUB then
    pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = 0 })
    if not readied and frames > 60 * 5 then
      readied = true
      pd.console("ready")
    end
    return
  end
  local turn, walk, strafe, buttons = 0, 0, 0, 0
  local phase = (frames // 90) % 4
  if phase == 0 then walk = 75
  elseif phase == 1 then turn = 45; walk = 40
  elseif phase == 2 then walk = 75; strafe = 30
  else walk = 75; turn = -20 end
  if (frames % 150) < 6 then buttons = buttons | Z end
  pd.pad(0, { x = turn, y = 0, rx = strafe, ry = walk, buttons = buttons })
end)
