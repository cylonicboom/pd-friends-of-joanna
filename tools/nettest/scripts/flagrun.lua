-- flag run driver: the host finishes the mission without anyone playing it.
-- every objective the stage asks at this difficulty is completed by setting
-- the stage flags its setup lists (flagrun.data.lua, generated from
-- src/setups by objinventory.py), one objective a second and a half; when
-- they all read complete the host ends the mission from its console. what
-- the run proves is what the wire does with it: every machine sees each
-- objective turn, the endscreen, and the way back to the lobby.
--
-- a flag is set with the stage's own command (set_stage_flag, 0x00A1) from
-- inside one of its background lists, so it takes the path a script's would.
-- an objective that also needs an object collected or holographed cannot be
-- finished this way; the driver says so and ends the mission anyway.
local HUB, A = 0x26, 0x8000
local stage = pd.stage()
local objectives = OBJECTIVES[stage] or {}
local frames, ours, pending, nextat, endat, ended = 0, false, {}, 0, nil, false

local function setflag(ctx, flag)
  ctx:run(0x00A1, (flag >> 24) & 0xff, (flag >> 16) & 0xff, (flag >> 8) & 0xff, flag & 0xff)
end

if NETTEST.host and stage ~= HUB then
  for id = 0x1000, 0x101f do
    pcall(pd.register_ailist, id, function(ctx)
      while #pending > 0 do
        local flag = table.remove(pending, 1)
        setflag(ctx, flag)
        pd.log(string.format("flagrun: set stage flag 0x%08x from list 0x%04x", flag, id))
      end
      while true do
        local r = ctx:exec(ctx:cur())
        if r ~= 0 then return r end
      end
    end)
  end
end

pd.on("control", function() ours = true end)

pd.on("tick", function()
  frames = frames + 1
  local buttons = 0
  -- the host skips the intro; clients follow SVC_CUTSCENE. never once the
  -- stage is ours: a press on the endscreen accepts the next mission (seen:
  -- the first flag run went Defection -> Investigation instead of the hub)
  if stage ~= HUB and NETTEST.host and not ours and frames > 300 and frames < 60 * 30 and (frames % 300) < 3 then
    buttons = A
  end
  pd.pad(0, { x = 0, y = 0, rx = 0, ry = 0, buttons = buttons })
  if stage == HUB then return end
  -- a blind host is never handed "control"; half a minute in is gameplay
  if not ours and frames > 60 * 30 then ours = true end
  if not ours then return end
  if frames % 120 == 0 then pd.invincible(true) end
  if not NETTEST.host or ended then return end

  if endat then
    if frames >= endat then
      ended = true
      pd.log("flagrun: ending the mission")
      pd.console("endmission")
    end
    return
  end
  if frames < nextat then return end
  local left, stuck = 0, 0
  for n, obj in ipairs(objectives) do
    local status = pd.objective_status(n - 1)
    if status == 0 then
      if obj.other > 0 or #obj.flags == 0 then
        stuck = stuck + 1
      elseif left == 0 and not obj.sent then
        obj.sent = true
        for _, flag in ipairs(obj.flags) do pending[#pending + 1] = flag end
        pd.log(string.format("flagrun: objective %d, %d flag(s) queued", n - 1, #obj.flags))
        left = left + 1
      else
        left = left + 1
      end
    end
  end
  nextat = frames + 90
  if left == 0 then
    pd.log(string.format("flagrun: nothing left to flag (%d objective(s) need more than a flag)", stuck))
    endat = frames + 180
  end
end)
