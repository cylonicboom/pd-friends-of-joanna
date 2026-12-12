-- unlock-all driver (scenarios/unlock-all.sh), host only: list the stages,
-- then pick the last mission. Presses nothing.
local HUB = 0x26
local t = 0
pd.on("tick", function()
  if NETTEST.host and pd.stage() == HUB then
    t = t + 1
    if t == 600 then pd.console("stage list") end
    if t == 660 then pd.console("stage 20") end
    if t == 720 then pd.console("stage") end
  end
  pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = 0 })
end)
