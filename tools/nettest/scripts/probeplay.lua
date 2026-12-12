-- probe-drops driver (scenarios/probe-drops.sh).
-- host: skips the intro, then every four seconds kills the guard nearest the
--   first other player, and every ten drops a live grenade above that player.
-- client: stands still (so drops land near it), takes a grenade twenty
--   seconds in, switches to it and throws every five seconds.
local HUB = 0x26
local A, Z = 0x8000, 0x2000
local GRENADE = 0x1e
local t = 0
local function is_player(x, y, z)
  for n = 0, pd.player_count() - 1 do
    local px, py, pz = pd.player_pos(n)
    if px and pd.distance(px, py, pz, x, y, z) < 40 then return true end
  end
  return false
end
pd.on("tick", function()
  t = t + 1
  if pd.stage() == HUB then
    pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = 0 })
    return
  end
  local buttons = 0
  if NETTEST.host then
    if t > 300 and (t % 300) < 3 then buttons = A end
    pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = buttons })
    if t > 60 * 25 and t % 240 == 0 then
      local px, py, pz = pd.player_pos(1)
      if not px then px, py, pz = pd.player_pos(0) end
      local best, bestd
      for _, c in ipairs(pd.all_chrs()) do
        local i = pd.chr_info(c)
        if i and i.health and i.health > 0 and not is_player(i.x, i.y, i.z) then
          local d = pd.distance(px, py, pz, i.x, i.y, i.z)
          if not bestd or d < bestd then best, bestd = c, d end
        end
      end
      if best then
        print(string.format("PROBEPLAY kill chr %d at dist %.0f", best, bestd))
        pd.chr_damage(best, 100)
      end
    end
    -- whoever the host's lua context has current gets a grenade too, so a
    -- client's throw has something to throw on the host's side
    if t == 60 * 35 or t == 60 * 36 then
      print("PROBEPLAY host give grenade", pd.give_weapon(GRENADE))
    end
    if t > 60 * 30 and t % 600 == 0 then
      local px, py, pz = pd.player_pos(1)
      if px then
        print(string.format("PROBEPLAY grenade above (%.0f,%.0f,%.0f)", px, py, pz))
        pd.grenade(px + 150, py + 200, pz)
      end
    end
    return
  end
  if t == 60 * 40 then
    print("PROBEPLAY give+switch grenade", pd.give_weapon(GRENADE), pd.switch_weapon(GRENADE))
  end
  if t > 60 * 45 and (t % 300) < 60 then buttons = Z end
  pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = buttons })
end)
