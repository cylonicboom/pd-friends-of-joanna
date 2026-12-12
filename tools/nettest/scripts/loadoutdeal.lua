-- loadout-deal driver (scenarios/loadout-deal.sh), host only: in the hub,
-- read the table, deal the CamSpy to seat 3, read it again. Presses nothing.
local HUB = 0x26
local t = 0
pd.on("tick", function()
  if NETTEST.host and pd.stage() == HUB then
    t = t + 1
    -- the server is not up for the first seconds of the hub
    if t == 480 then pd.console("loadout") end
    if t == 600 or t == 840 then pd.console("loadout 0x2e 3") end
    if t == 660 or t == 900 then pd.console("loadout") end
  end
  pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = 0 })
end)
