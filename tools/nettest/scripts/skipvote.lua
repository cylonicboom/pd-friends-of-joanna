-- skip-vote driver (scenarios/skip-vote.sh). the host presses nothing, ever.
-- cl1 taps A three seconds into the mission's stage, cl2 at seven; after
-- that both stand still.
local HUB = 0x26
local A = 0x8000
local t = 0
pd.on("tick", function()
  local buttons = 0
  if pd.stage() ~= HUB then
    t = t + 1
    local at = (NETTEST.name == "cl1") and 60 * 3 or 60 * 7
    if not NETTEST.host and t >= at and t < at + 6 then buttons = A end
  end
  pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = buttons })
end)
