-- The stage's own script, for smoke/stage.lua. Copy it beside that one as
-- scripts/<setup>.lua (setupame.lua for Defection, setuppete.lua for
-- Chicago). It only records that it ran, when, and what it could see.
STAGE_SMOKE_SETUP = {
	name = "ran as the stage's own script",
	sawinit = STAGE_SMOKE_INIT == true, -- init.lua ran first, in this state
	heard = false,
}

-- registered after init.lua's handler, so it runs after it: the smoke test
-- reads this on the first tick, not inside its own stageready
pd.on("stageready", function()
	STAGE_SMOKE_SETUP.heard = true
end)
