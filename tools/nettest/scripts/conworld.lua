-- conworld driver: skip the intro, then run the console's teleport and place
-- verbs and log where everybody is after each line. It judges nothing the
-- engine did not: a body inside another is two positions closer than the
-- sum of their radii, and MINGAP is under any two radii in the game.
local t = 0
local A = 0x8000
local MINGAP = 30
local step = 0
local npcA, npcB
local home = {}

local function players()
  local out = {}
  for i = 0, 3 do
    local x, y, z = pd.player_pos(i)
    if x then out[#out + 1] = { n = i, x = x, y = y, z = z } end
  end
  return out
end

local function flat(a, b)
  local dx, dz = a.x - b.x, a.z - b.z
  return math.sqrt(dx * dx + dz * dz)
end

local function chrat(c)
  local x, y, z = pd.chr_pos(c)
  if not x then return nil end
  return { n = c, x = x, y = y, z = z }
end

-- log every player, the two chrs, and the closest pair among them
local function report(name)
  local ps = players()
  local bodies = {}
  local line = {}
  for _, p in ipairs(ps) do
    bodies[#bodies + 1] = p
    line[#line + 1] = string.format("p%d=%.0f,%.0f,%.0f", p.n, p.x, p.y, p.z)
  end
  for _, c in ipairs({ npcA, npcB }) do
    local b = chrat(c)
    if b then
      bodies[#bodies + 1] = b
      line[#line + 1] = string.format("c%d=%.0f,%.0f,%.0f", c, b.x, b.y, b.z)
    end
  end
  local gap = 1e9
  for i = 1, #bodies do
    for j = i + 1, #bodies do
      gap = math.min(gap, flat(bodies[i], bodies[j]))
    end
  end
  pd.log(string.format("CONWORLD %s %s gap=%.1f %s", name, gap >= MINGAP and "apart" or "STACKED", gap, table.concat(line, " ")))
end

local function moved(name, want)
  local n = 0
  for _, p in ipairs(players()) do
    local h = home[p.n]
    if h and (h.x ~= p.x or h.y ~= p.y or h.z ~= p.z) then n = n + 1 end
  end
  pd.log(string.format("CONWORLD %s %s moved=%d want=%s", name, (want == nil or n == want) and "ok" or "WRONG", n, tostring(want)))
end

local function sethome()
  home = {}
  for _, p in ipairs(players()) do home[p.n] = p end
end

local steps = {
  function()
    local ps = players()
    -- the two chrs nearest the operative that are not a player
    local cands = {}
    for _, c in ipairs(pd.all_chrs()) do
      local b = chrat(c)
      local h = pd.chr_health(c)
      if b and h and h > 0 then
        local near = 1e9
        for _, p in ipairs(ps) do near = math.min(near, flat(b, p)) end
        if near > 100 then cands[#cands + 1] = { c = c, d = flat(b, ps[1]) } end
      end
    end
    table.sort(cands, function(a, b) return a.d < b.d end)
    npcA, npcB = cands[1] and cands[1].c, cands[2] and cands[2].c
    pd.log(string.format("CONWORLD start players=%d chrs=%d npcA=%s npcB=%s", #ps, #cands, tostring(npcA), tostring(npcB)))
    report("as-found")
  end,
  function() sethome(); pd.console(string.format("teleport players chr %d", npcA)); report("players-to-chr"); moved("players-to-chr") end,
  function()
    local p = players()[1]
    sethome()
    pd.console(string.format("teleport players pos %.0f %.0f %.0f", p.x, p.y - 150, p.z))
    report("players-to-operative"); moved("players-to-operative")
  end,
  function() pd.console(string.format("teleport players chr %d", npcA)); report("players-to-chr-again") end,
  function() pd.console(string.format("place %d chr %d", npcB, npcA)); report("place-beside-chr") end,
  function()
    local p = players()[1]
    pd.console(string.format("place %d pos %.0f %.0f %.0f", npcB, p.x, p.y - 150, p.z))
    report("place-on-operative")
  end,
  function() sethome(); pd.console("teleport pos nan 0 0"); report("pos-nan"); moved("pos-nan", 0) end,
  function() sethome(); pd.console("teleport players pos 99999 0 99999"); report("void"); moved("void", 0) end,
  function() sethome(); pd.console("teleport player 9 chr " .. npcA); moved("no-seat", 0) end,
  function() pd.console("teleport player 1 chr " .. npcB); report("one-player-to-chr") end,
  function()
    local p = players()[1]
    for _ = 1, 3 do pd.console(string.format("teleport players pos %.0f %.0f %.0f", p.x, p.y - 150, p.z)) end
    report("three-times-over")
  end,
  function() pd.log("CONWORLD done") end,
}

pd.on("tick", function()
  t = t + 1
  local buttons = 0
  if t > 300 and (t % 300) < 3 and step == 0 then
    buttons = A
  end
  pd.pad(0, { x = 0, y = 0, buttons = buttons })
  if t > 520 and (t % 20) == 0 and step < #steps then
    step = step + 1
    local ok, err = pcall(steps[step])
    if not ok then pd.log("CONWORLD ERROR step " .. step .. ": " .. tostring(err)) end
  end
end)
