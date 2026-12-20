-- Deterministic replay (tools/ogx/replay.sh): plays the same run every time
-- and prints a checksum of the game's state every 25 frames, so two builds
-- can be compared frame by frame. Goes in the save folder of a host run with
-- B360_FIXED_DT and B360_FIXED_TIME set.
--
-- Each [det] line has two checksums: the game state (money, hands, the
-- seed's random state, which cards are where) and the layout (the exact
-- position, size and rotation of every card and of the run's UI boxes).
-- Numbers are written with %.17g, so a change in any arithmetic on the way,
-- however small, shows up. The state checksum must always match; the layout
-- one also catches last-bit differences in sin/cos/exp, which only move
-- things on screen.
--
-- One [detmath] line, when the run starts, lists blind sizes for antes 1-40 at
-- every scaling and number_format() of a range of scores: these go through
-- pow, log10 and %g formatting.
--
-- Lua's garbage collector runs a fixed number of steps per frame instead of
-- for a fixed time (Balatro's nuGC), so the heap, and with it the order of
-- tables keyed by objects, is the same every run.
local R = {
	seed = "OGX1",      -- the run's seed
	every = 25,         -- frames between checksums
	start_after = 300,  -- frames on the title screen before starting the run
	gc_steps = 8,       -- collectgarbage("step") calls per frame
	gc_ceiling_mb = 16, -- full collection above this heap size
}

local frame, cooldown, started, mathdone = 0, 0, false, false

-- 32-bit FNV-1a. The multiply by 16777619 (2^24 + 403) is split so it stays
-- exact in a double.
local function fnv(s)
	local h = 2166136261
	for i = 1, #s do
		h = bit.bxor(h, s:byte(i)) % 4294967296
		h = (h * 403 + (h % 256) * 16777216) % 4294967296
	end
	return h
end

local function num(v) return type(v) == "number" and string.format("%.17g", v) or tostring(v) end

local function moveable(m, out)
	if not m then return end
	local T, VT = m.T, m.VT
	if T then out[#out + 1] = num(T.x) .. "," .. num(T.y) .. "," .. num(T.w) .. "," .. num(T.h) .. "," .. num(T.r) end
	if VT then out[#out + 1] = num(VT.x) .. "," .. num(VT.y) .. "," .. num(VT.w) .. "," .. num(VT.h) .. "," .. num(VT.r) .. "," .. num(VT.scale) end
end

local function area(a, state, layout)
	if not a then return end
	moveable(a, layout)
	for _, c in ipairs(a.cards or {}) do
		state[#state + 1] = tostring(c.base and c.base.id) .. tostring(c.config and c.config.center_key)
		moveable(c, layout)
	end
end

local function checksum()
	local state, layout = {tostring(G.STATE)}, {}
	local g = G.GAME
	if g then
		state[#state + 1] = num(g.dollars) .. "/" .. num(g.chips) .. "/" .. tostring(g.round) .. "/" ..
			tostring(g.round_resets and g.round_resets.ante)
		if g.current_round then
			state[#state + 1] = num(g.current_round.hands_left) .. "/" .. num(g.current_round.discards_left)
		end
		if g.pseudorandom then
			local keys = {}
			for k in pairs(g.pseudorandom) do keys[#keys + 1] = k end
			table.sort(keys)
			for _, k in ipairs(keys) do state[#state + 1] = k .. "=" .. num(g.pseudorandom[k]) end
		end
	end
	for _, name in ipairs({"hand", "play", "jokers", "consumeables", "deck", "discard", "shop_jokers"}) do
		area(G[name], state, layout)
	end
	moveable(G.HUD, layout)
	moveable(G.HUD_blind, layout)
	return fnv(table.concat(state, ";")), fnv(table.concat(layout, ";"))
end

local function mathline()
	local out = {}
	local saved = G.GAME.modifiers.scaling
	for scaling = 1, 3 do
		G.GAME.modifiers.scaling = scaling
		for ante = 1, 40 do out[#out + 1] = num(get_blind_amount(ante)) end
	end
	G.GAME.modifiers.scaling = saved
	local v = 1
	for i = 1, 60 do
		out[#out + 1] = number_format(v) .. "|" .. tostring(v)
		v = v * 3.7
	end
	return #out .. " " .. string.format("%08x", fnv(table.concat(out, ";")))
end

local function busy()
	return G.CONTROLLER.locked or (G.E_MANAGER.queues and #G.E_MANAGER.queues.base > 1)
end

local function install_gc()
	if not nuGC or R.gc_installed then return end
	R.gc_installed = true
	nuGC = function(time_budget, memory_ceiling, disable_otherwise)
		for _ = 1, R.gc_steps do collectgarbage("step", 1) end
		if collectgarbage("count") / 1024 > R.gc_ceiling_mb then collectgarbage("collect") end
		if disable_otherwise then collectgarbage("stop") end
	end
end

-- The same simple player as the console's headless test: plays the largest
-- group of equal ranks, buys the first affordable joker, every blind needs
-- 1 chip so the run keeps going.
local function act()
	local S = G.STATES
	install_gc()
	if G.STATE == S.MENU and not started and frame > R.start_after then
		started = true
		G.SETTINGS.tutorial_complete = true
		G.SETTINGS.tutorial_progress = nil
		print("[replay] starting run (seed " .. R.seed .. ")")
		G.FUNCS.start_run(nil, {stake = 1, seed = R.seed})
		cooldown = 120
		return
	end
	if not started or not G.STATE_COMPLETE or busy() then return end
	if G.STATE == S.BLIND_SELECT and G.blind_select and G.blind_prompt_box then
		local key = G.GAME.round_resets.blind_choices[G.GAME.blind_on_deck]
		G.FUNCS.select_blind({config = {ref_table = G.P_BLINDS[key]}})
		cooldown = 60
	elseif G.STATE == S.SELECTING_HAND and G.hand and #G.hand.cards > 0 then
		if G.GAME.blind and G.GAME.blind.chips > 1 then
			G.GAME.blind.chips = 1
			G.GAME.blind.chip_text = "1"
		end
		local by = {}
		for _, c in ipairs(G.hand.cards) do
			local r = c.base.id
			by[r] = by[r] or {}
			table.insert(by[r], c)
		end
		local groups = {}
		for r, g in pairs(by) do groups[#groups + 1] = {r = r, cards = g} end
		table.sort(groups, function(a, b) return #a.cards > #b.cards or (#a.cards == #b.cards and a.r > b.r) end)
		local n = 0
		for _, g in ipairs(groups) do
			for _, c in ipairs(g.cards) do
				if n < 5 then G.hand:add_to_highlighted(c, true); n = n + 1 end
			end
		end
		G.FUNCS.play_cards_from_highlighted()
		cooldown = 90
	elseif G.STATE == S.ROUND_EVAL and G.round_eval then
		G.FUNCS.cash_out({config = {button = "cash_out"}})
		cooldown = 90
	elseif G.STATE == S.SHOP and G.shop and G.shop_jokers then
		ease_dollars(20, true)
		for _, c in ipairs(G.shop_jokers.cards) do
			if c.ability.set == "Joker" and #G.jokers.cards < G.jokers.config.card_limit and c.cost <= G.GAME.dollars then
				G.FUNCS.buy_from_shop({config = {ref_table = c}})
				cooldown = 60
				return
			end
		end
		G.FUNCS.toggle_shop()
		cooldown = 90
	end
end

local function wrap(orig)
	return function(dt)
		orig(dt)
		frame = frame + 1
		if frame % R.every == 0 and G and G.STATE then
			local s, l = checksum()
			print(string.format("[det] %d %s %08x %08x", frame, tostring(G.STATE), s, l))
		end
		if started and not mathdone and G.GAME and G.GAME.modifiers then
			mathdone = true
			print("[detmath] " .. mathline())
		end
		if cooldown > 0 then
			cooldown = cooldown - 1
		elseif G and G.STATE then
			local ok, err = pcall(act)
			if not ok then
				print("[replay] error: " .. tostring(err))
				cooldown = 120
			end
		end
	end
end
if rawget(love, "update") then
	love.update = wrap(love.update)
else
	setmetatable(love, {__newindex = function(t, k, v)
		if k == "update" and type(v) == "function" then
			v = wrap(v)
			setmetatable(t, nil)
		end
		rawset(t, k, v)
	end})
end
print("[replay] loaded")
-- 1x textures, as on the original Xbox (the checksums are the same with
-- the 2x set: textures don't change the game's state)
-- B360_STEADY_CARDS = false and B360_DESC_SCALE = 1: Balatro's own card
-- motion and description size on every build, so the layout checksums don't
-- depend on the original Xbox's defaults (which change only how things are
-- drawn, never the game state).
return {B360_RENDER_THREAD = false, B360_FORCE_1X = true, B360_STEADY_CARDS = false, B360_DESC_SCALE = 1}
