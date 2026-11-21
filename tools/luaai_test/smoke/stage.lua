-- Smoke test for the stage load events: "stageready", "cutscenestart",
-- "cutsceneend", "control", and the stage's own script
-- (scripts/<setup>.lua, run after init.lua).
--
-- Run it as scripts/init.lua and load a mission (0x30 Defection is the one
-- that ticks as gameplay before its intro; 0x1d Chicago goes straight in).
-- To check the stage's own script too, copy smoke/stage_setup.lua beside it
-- as scripts/<setup>.lua - setupame.lua for 0x30, setuppete.lua for 0x1d.
-- It taps A to skip the intro, logs one "stage smoke PASS/FAIL" line per
-- check through pd.log and ends with "stage smoke done N/M".

STAGE_SMOKE_INIT = true      -- the stage's own script looks for this

local results = { pass = 0, total = 0 }
local t = 0                  -- ticks seen
local ready = { n = 0 }      -- stageready: count, tick, arg, what existed
local cut = { starts = 0, ends = 0, open = false, bad = false, lastend = -1 }
local ctl = { n = 0, firsts = 0, incut = false, early = false, tick = -1 }
local done = false
local A = 0x8000

local function report(name, ok, detail)
	results.total = results.total + 1
	if ok then
		results.pass = results.pass + 1
	end
	pd.log(string.format("stage smoke %s %s%s", ok and "PASS" or "FAIL", name,
		detail and (" (" .. tostring(detail) .. ")") or ""))
end

pd.on("stageready", function(stagenum)
	ready.n = ready.n + 1
	ready.tick = t
	ready.arg = stagenum
	ready.players = pd.player_count()
	ready.chrs = #pd.all_chrs()
	ready.own = STAGE_SMOKE_SETUP
end)

pd.on("cutscenestart", function()
	if cut.open then cut.bad = true end
	cut.open = true
	cut.starts = cut.starts + 1
end)

pd.on("cutsceneend", function()
	if not cut.open then cut.bad = true end
	cut.open = false
	cut.ends = cut.ends + 1
	cut.lastend = t
end)

pd.on("control", function(first)
	ctl.n = ctl.n + 1
	if first == 1 then ctl.firsts = ctl.firsts + 1 end
	if ctl.n == 1 and first ~= 1 then ctl.early = true end
	if cut.open then ctl.incut = true end
	if ctl.tick < 0 then ctl.tick = t end
end)

local function finish()
	done = true
	report("stageready fired once", ready.n == 1, "count " .. ready.n)
	report("stageready came before the first tick", ready.tick == 0, "at tick " .. tostring(ready.tick))
	report("stageready carries the stage number", ready.arg == pd.stage(),
		string.format("%s vs %s", tostring(ready.arg), tostring(pd.stage())))
	report("players and chrs exist at stageready", (ready.players or 0) >= 1 and (ready.chrs or 0) >= 1,
		string.format("%s players, %s chrs", tostring(ready.players), tostring(ready.chrs)))
	if ready.own then
		report("the stage's own script ran before stageready, after init.lua",
			ready.own.sawinit == true and ready.own.heard == true, ready.own.name)
	else
		pd.log("stage smoke SKIP the stage's own script (no scripts/<setup>.lua from smoke/stage_setup.lua)")
	end
	report("cutscene starts and ends pair up", not cut.bad and cut.starts - cut.ends <= 1,
		string.format("%d starts, %d ends", cut.starts, cut.ends))
	report("control fired", ctl.n >= 1, "count " .. ctl.n)
	report("the first control says first, and only it does", ctl.firsts == 1 and not ctl.early,
		string.format("%d firsts", ctl.firsts))
	report("control never fired inside a cutscene", not ctl.incut)
	report("control waited out the frames before the intro",
		cut.starts == 0 or ctl.tick > cut.lastend, string.format("control at tick %d, last cutscene end %d", ctl.tick, cut.lastend))
	pd.log(string.format("stage smoke done %d/%d", results.pass, results.total))
end

pd.on("tick", function()
	t = t + 1
	local buttons = 0
	if ctl.n == 0 and t > 60 and (t % 60) < 3 then
		buttons = A
	end
	pd.pad(0, { x = 0, y = 0, buttons = buttons })
	if not done and ((ctl.n >= 1 and t > ctl.tick + 20) or t > 6000) then
		finish()
	end
end)
