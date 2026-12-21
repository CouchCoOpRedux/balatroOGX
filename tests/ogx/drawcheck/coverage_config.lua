-- Draw-check run (tools/ogx/drawcheck.sh): plays a seeded run by itself with
-- every edition, seals, glass and stone cards, stickers, Hologram, Caino and
-- The Soul on screen. EXTRA in the last line is replaced with the settings
-- under test. (From the stage 7 editions test config.)
--
-- Settings you can change:
local OGX = {
	gc_ms = 2.0,          -- garbage collector time per frame (Balatro uses 0.3 ms)
	gc_ceiling_mb = 24,   -- full collection when the Lua heap passes this (Balatro: 300 MB)
	max_ante = 8,         -- start a new run after this ante
	seed_prefix = "OGX",  -- runs use seeds OGX1, OGX2, ...
	easy_blinds = true,   -- every blind needs 1 chip, so runs keep going (a load test, not an AI)
	measure_garbage = false,
}

local frame, cooldown, started, runs = 0, 0, false, 0
local peak_heap, full_gcs, gc_time = 0, 0, 0
local fr_n, fr_sum, fr_worst, fr_slow = 0, 0, 0, 0
local garbage_mark
local function busy()
	return G.CONTROLLER.locked or (G.E_MANAGER.queues and #G.E_MANAGER.queues.base > 1)
end
local function free_mb()
	local f = love.graphics._b360_freeMemory
	return f and f() or -1
end
local function stat(tag)
	local heap = collectgarbage("count") / 1024
	print(string.format("[probe] run %d ante %s round %s %s | heap %.1f MB, peak %.1f MB | free RAM %.1f MB | frames avg %.1f ms, worst %.0f ms, %d over 50 ms | GC %.2f ms/frame, %d full",
		runs, tostring(G.GAME and G.GAME.round_resets and G.GAME.round_resets.ante), tostring(G.GAME and G.GAME.round), tag,
		heap, peak_heap, free_mb(), fr_n > 0 and fr_sum / fr_n * 1000 or 0, fr_worst * 1000, fr_slow,
		fr_n > 0 and gc_time / fr_n * 1000 or 0, full_gcs))
	fr_n, fr_sum, fr_worst, fr_slow, gc_time = 0, 0, 0, 0, 0
	-- Where the memory is: textures (the renderer's count, font pages
	-- included), Lua's slabs, and the kernel's count of the title's pages.
	local m = love.graphics._b360_memory and love.graphics._b360_memory()
	if m then
		local t = m.title or {}
		local mb = function(v) return (v or -1048576) / 1048576 end
		print(string.format("[probe]   memory: textures %.1f MB, Lua slabs %.1f MB | kernel: virtual %.1f, pool %.1f, stacks %.1f, image %.1f, cache %.1f MB",
			mb(m.renderer_textures), mb(m.lua_slabs), mb(t.virtual), mb(t.pool), mb(t.stacks), mb(t.image), mb(t.cache)))
	end
end

local function install_gc()
	if not nuGC or OGX.gc_installed then return end
	OGX.gc_installed = true
	-- Balatro stops Lua's own collector and steps it for 0.3 ms a frame,
	-- collecting fully only past 300 MB. On a 733 MHz CPU with 64 MB that
	-- can fall behind, so: a bigger time slice and a low ceiling.
	nuGC = function(time_budget, memory_ceiling, disable_otherwise)
		local t0 = love.timer.getTime()
		if OGX.measure_garbage then
			collectgarbage("stop")
			return
		end
		local budget = OGX.gc_ms / 1000
		local steps = 0
		while love.timer.getTime() - t0 < budget and steps < 1000 do
			collectgarbage("step", 1)
			steps = steps + 1
		end
		if collectgarbage("count") / 1024 > OGX.gc_ceiling_mb then
			collectgarbage("collect")
			full_gcs = full_gcs + 1
		end
		if disable_otherwise then collectgarbage("stop") end
		gc_time = gc_time + (love.timer.getTime() - t0)
	end
	print(string.format("[probe] GC: %.1f ms per frame, full collect above %d MB", OGX.gc_ms, OGX.gc_ceiling_mb))
end

local function act()
	local S = G.STATES
	install_gc()
	if G.STATE == S.MENU and not started and frame > 300 then
		started = true
		runs = runs + 1
		G.SETTINGS.tutorial_complete = true
		G.SETTINGS.tutorial_progress = nil
		if G.SETTINGS.GRAPHICS.texture_scaling ~= 1 then
			G.SETTINGS.GRAPHICS.texture_scaling = 1
			G:set_render_settings()
		end
		print("[probe] starting run " .. runs .. " (seed " .. OGX.seed_prefix .. runs .. ")")
		G.FUNCS.start_run(nil, {stake = 1, seed = OGX.seed_prefix .. runs})
		cooldown = 120
		return
	end
	if not started then return end
	-- The win screen locks the controls, so check for it before busy():
	-- after the ante 8 boss, back to the menu for the next run.
	if G.GAME and G.GAME.won and G.OVERLAY_MENU then
		stat("run won")
		started = false
		G.FUNCS.go_to_menu()
		cooldown = 300
		return
	end
	if not G.STATE_COMPLETE or busy() then return end
	if G.STATE == S.BLIND_SELECT and G.blind_select and G.blind_prompt_box then
		local key = G.GAME.round_resets.blind_choices[G.GAME.blind_on_deck]
		G.FUNCS.select_blind({config = {ref_table = G.P_BLINDS[key]}})
		cooldown = 60
	elseif G.STATE == S.SELECTING_HAND and G.hand and #G.hand.cards > 0 then
		-- Balatro clears debuffs the blind doesn't call for: keep this one.
		if OGX.debuffed then OGX.debuffed.debuff = true end
		-- Edition test: jokers in every edition, and editions and a debuff
		-- on cards in hand.
		if not OGX.editions_added and G.jokers then
			OGX.editions_added = true
			G.jokers.config.card_limit = 8
			local eds = {{polychrome = true}, {holo = true}, {foil = true}, {negative = true}}
			for i, e in ipairs(eds) do
				local card = create_card('Joker', G.jokers, nil, nil, nil, nil, 'j_joker')
				card:set_edition(e, true, true)
				card:add_to_deck()
				G.jokers:emplace(card)
			end
			for i = 1, math.min(4, #G.hand.cards) do
				local c = G.hand.cards[i]
				if i == 4 then OGX.debuffed = c else c:set_edition(eds[i], true, true) end
			end
			-- Coverage for native drawing: seals, enhancements, stickers, a
			-- floating sprite (Hologram), The Soul, an undiscovered card.
			local seals = {"Gold", "Red", "Blue", "Purple"}
			for i = 5, math.min(8, #G.hand.cards) do G.hand.cards[i]:set_seal(seals[i - 4], true, true) end
			if G.hand.cards[2] then G.hand.cards[2]:set_ability(G.P_CENTERS.m_glass, nil, true) end
			if G.hand.cards[3] then G.hand.cards[3]:set_ability(G.P_CENTERS.m_stone, nil, true) end
			for _, key in ipairs({"j_hologram", "j_caino", "j_joker"}) do
				local card = create_card('Joker', G.jokers, nil, nil, nil, nil, key)
				card:add_to_deck()
				G.jokers:emplace(card)
			end
			local j = G.jokers.cards
			if j[1] then j[1]:set_eternal(true) end
			if j[2] then j[2]:set_perishable(true) end
			if j[3] then j[3]:set_rental(true) end
			local soul = create_card('Spectral', G.consumeables, nil, nil, nil, nil, 'c_soul')
			soul:add_to_deck()
			G.consumeables:emplace(soul)
			cooldown = 120
			return
		end
		if OGX.easy_blinds and G.GAME.blind and G.GAME.blind.chips > 1 then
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
		for _, g in pairs(by) do groups[#groups + 1] = g end
		table.sort(groups, function(a, b) return #a > #b end)
		local n = 0
		for _, g in ipairs(groups) do
			for _, c in ipairs(g) do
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
		stat("shop")
		G.FUNCS.toggle_shop()
		cooldown = 90
	elseif G.STATE == S.GAME_OVER or (G.GAME.round_resets.ante or 1) > OGX.max_ante then
		stat("run over")
		started = false
		G.FUNCS.go_to_menu()
		cooldown = 300
	end
end

local function wrap(orig)
	return function(dt)
		orig(dt)
		frame = frame + 1
		fr_n = fr_n + 1
		fr_sum = fr_sum + dt
		if dt > fr_worst then fr_worst = dt end
		if dt > 0.05 then fr_slow = fr_slow + 1 end
		local h = collectgarbage("count") / 1024
		if h > peak_heap then peak_heap = h end
		if OGX.measure_garbage and started and frame % 300 == 0 then
			if garbage_mark then
				print(string.format("[probe] garbage: %.1f KB/frame (state %s)", (collectgarbage("count") - garbage_mark) / 300, tostring(G.STATE)))
			end
			garbage_mark = collectgarbage("count")
		end
		if cooldown > 0 then
			cooldown = cooldown - 1
		elseif G and G.STATE then
			local ok, err = pcall(act)
			if not ok then
				print("[probe] error: " .. tostring(err))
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
print("[probe] OGX auto-test loaded")
return {B360_LOG_PERF = 10, B360_RENDER_THREAD = false, B360_FORCE_1X = true, EXTRA}
