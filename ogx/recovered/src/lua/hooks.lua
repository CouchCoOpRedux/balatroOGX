-- Balatro360 game hooks (embedded into the executable).
--
-- Adjusts Balatro for the console without modifying its source files:
-- hooks are attached when specific game modules finish loading through
-- require(). Nothing here contains game code; it only sets documented
-- feature flags that the game already supports for its console versions.

local hooks = {}

-- b360_config.lua in the game folder may return a table of settings:
--   F_* keys override the game's feature flags (e.g. F_RUMBLE = 1.0),
--   B360_* keys are runtime options:
--     B360_FPS = "auto"       frame rate: 60, 30 or "auto" (60 while the game
--                             keeps up, otherwise a steady 30; the default)
--     B360_SHOW_FPS = true    FPS / frame time overlay in the top left corner
--     B360_LOG_PERF = true    log frame times every 10 s, split into update /
--                             draw / present, with draw call counts
--     B360_PROFILE = true     also log the hottest Lua functions every 30 s
--                             (costs a little speed while enabled)
--     B360_GPU_PROFILE = true log the GPU time of each draw of one frame
--                             every 10 s (xSDK build)
--     B360_HALF_RES_BACKGROUND = false  draw the swirling backgrounds at full
--                             resolution (xSDK build; they're blocks of two
--                             pixels anyway, so half size looks the same)
--     B360_NATIVE_PARTICLES = false  move and draw particles in the game's
--                             own Lua (slower; the same picture)
--     B360_NATIVE_COLLISION = false  test the cursor against nodes in the
--                             game's own Lua (slower; the same result)
--     B360_CRT_BLOOM = "original"  the CRT bloom setting's own 49 samples a
--                             pixel instead of 9 (far slower on the console)
--     B360_INTERPOLATE = true at 30 fps, show a frame halfway between each
--                             two (xSDK build; 60 a second, a frame late, and
--                             in-between frames go wrong when cards reorder)
--     B360_SCREENSHOTS = true hold BACK and press RB for a screenshot in
--                             shots\ (xSDK build)
--     B360_RENDER_THREAD = false  draw on the game's thread (xSDK build; also
--                             turns interpolation off)
--     B360_SAFE_AREA = 0.9    shrink the picture for TVs that crop the edges
--     B360_OGX_BG = "exact"   original Xbox: blend the background's keyframes
--                             on the CPU (builds 4-12); "cpu" colours it on
--                             the CPU too (build 3). Default: the GPU blends
--                             the two keyframes' colours.
--     B360_LAYOUT = "original"  Balatro's own card size (the original Xbox
--                             default, "4:3", has bigger cards; see below)
--     B360_CARD_SIZE = 2.6    card size in tiles (Balatro: 2.4)
--     B360_DESC_SCALE = 1     size of the description text in hover popups,
--                             shop and collection (original Xbox default 1.4;
--                             Balatro's unused mobile setting is 1.5)
--     B360_OGX_PIXEL_OFFSET = 0.5  original Xbox: shift all drawing by this
--                             many pixels (pixel-centre convention)
local user_config
local function config()
	if user_config then return user_config end
	user_config = {}
	if love.filesystem.getInfo("b360_config.lua") then
		local ok, cfg = pcall(function() return love.filesystem.load("b360_config.lua")() end)
		if ok and type(cfg) == "table" then
			user_config = cfg
		elseif not ok then
			print("b360_config.lua: " .. tostring(cfg))
		end
	end
	return user_config
end

-- Platform feature flags, applied right after Game:set_globals() runs.
local function apply_console_flags(G)
	G.F_VIDEO_SETTINGS = false   -- window modes are meaningless on a TV
	G.F_EXTERNAL_LINKS = false   -- no web browser
	G.F_CRASH_REPORTS = false
	G.F_DISCORD = false
	G.F_ENGLISH_ONLY = false
	G.F_QUIT_BUTTON = true       -- "Quit" returns to the dashboard
	G.F_RUMBLE = 0.5
	G.F_SAVE_TIMER = 30
	G.F_HIDE_BG = true           -- console versions hide the board when paused
	G.F_SOUND_THREAD = true
	G.F_NO_ERROR_HAND = false    -- show the error screen instead of exiting
	G.F_VERBOSE = false          -- like Balatro's own console versions
	local name = love.system.getUsername and love.system.getUsername()
	if type(name) == "string" and name ~= "" and love._os == "Xbox 360" then
		G.F_DISP_USERNAME = name
	end

	for k, v in pairs(config()) do
		if type(k) == "string" and k:sub(1, 2) == "F_" then G[k] = v end
	end
end

-- Frame rate (see FramePacer in src/runtime/pacing.cpp).
local function apply_frame_rate(cfg)
	if cfg.B360_INTERPOLATE ~= nil and love.graphics._b360_setInterpolation then
		love.graphics._b360_setInterpolation(cfg.B360_INTERPOLATE and true or false)
	end
	if cfg.B360_SCREENSHOTS and love.graphics._b360_allowScreenshots then
		love.graphics._b360_allowScreenshots(true)
	end
	local setter = love.graphics._b360_setFrameRate
	if not setter then return end
	local fps = cfg.B360_FPS
	if fps == nil then
		if love._os ~= "Xbox 360" then return end   -- host test runs stay unpaced
		fps = "auto"
	end
	local ok, err = pcall(setter, fps)
	if not ok then print("b360_config.lua: B360_FPS: " .. tostring(err)) end
end

-- Garbage collector time, filled in by the nuGC replacement below.
local perf_gc = {time = 0, full = 0, full_time = 0}

-- Optional performance overlay / logging, for testing on hardware.
local function install_perf_tools(cfg)
	local log_perf = cfg.B360_LOG_PERF or cfg.B360_PROFILE
	if cfg.B360_PROFILE and love.graphics._b360_startProfiler then
		love.graphics._b360_startProfiler(1, type(cfg.B360_PROFILE) == "number" and cfg.B360_PROFILE or 30)
	end
	if cfg.B360_GPU_PROFILE and love.graphics._b360_gpuProfile then
		love.graphics._b360_gpuProfile(type(cfg.B360_GPU_PROFILE) == "number" and cfg.B360_GPU_PROFILE or 10)
	end
	local window = type(cfg.B360_LOG_PERF) == "number" and cfg.B360_LOG_PERF or 10
	if not (cfg.B360_SHOW_FPS or log_perf) then return end
	local graphics = love.graphics
	local timer = love.timer
	local present = graphics.present
	local frame_info = graphics._b360_getFrameInfo
	local last = timer.getTime()
	local shown_ms, acc, worst, frames, window_start = 0, 0, 0, 0, last
	local upd, drw, pres, calls, verts = 0, 0, 0, 0, 0
	local font
	-- C++ time inside the game's calls (calltimer.cpp) and in the renderer
	local cstats = graphics._b360_cpuStats
	if log_perf and cfg.B360_CALL_TIMERS ~= false and graphics._b360_timeCalls then
		if not graphics._b360_timeCalls() then cstats = nil end
	else
		cstats = nil
	end
	local upd_c, drw_c = 0, 0
	local part_mark = {}
	if cstats then part_mark = {select(2, cstats())} end

	-- love.run looks these up every frame, so wrapping them measures the
	-- game's update and draw (Lua plus the C++ work they cause).
	local update, draw = love.update, love.draw
	if log_perf and update and draw then
		love.update = function(...)
			local c = cstats and cstats() or 0
			local t = timer.getTime()
			update(...)
			upd = upd + timer.getTime() - t
			if cstats then upd_c = upd_c + cstats() - c end
		end
		love.draw = function(...)
			local c = cstats and cstats() or 0
			local t = timer.getTime()
			draw(...)
			drw = drw + timer.getTime() - t
			if cstats then drw_c = drw_c + cstats() - c end
		end
	end

	graphics.present = function(...)
		local now = timer.getTime()
		local ms = (now - last) * 1000
		last = now
		acc = acc + ms
		frames = frames + 1
		if ms > worst then worst = ms end
		shown_ms = shown_ms * 0.9 + ms * 0.1
		if log_perf then
			local st = graphics.getStats()
			calls = calls + st.drawcalls
			verts = verts + (st.b360_vertices or 0)
		end
		if now - window_start >= window then
			if log_perf then
				local vb, _, lerp = 1, 0, false
				if frame_info then vb, _, lerp = frame_info() end
				local mb = graphics._b360_freeMemory and graphics._b360_freeMemory()
				print(string.format("[perf] %d frames, avg %.1f ms (%.1f fps, target %d%s), worst %.1f ms, Lua heap %.1f MB%s",
					frames, acc / frames, 1000 * frames / acc, vb == 2 and 30 or 60, lerp and ", shown at 60 interpolated" or "",
					worst, collectgarbage("count") / 1024, mb and string.format(", %.0f MB free", mb) or ""))
				print(string.format("[perf]   per frame: update %.1f ms, draw %.1f ms, present %.1f ms, %d draw calls, %d vertices",
					upd * 1000 / frames, drw * 1000 / frames, pres * 1000 / frames, calls / frames, verts / frames))
				local k = 1000 / frames
				if cstats then
					local parts = {select(2, cstats())}
					local d = {}
					for i = 1, #parts do d[i] = (parts[i] - (part_mark[i] or 0)) * k end
					part_mark = parts
					print(string.format("[perf]   update: game Lua %.1f ms (garbage collector %.1f ms, %d full), C++ calls %.1f ms",
						(upd - upd_c - perf_gc.time) * k, perf_gc.time * k, perf_gc.full, upd_c * k))
					print(string.format("[perf]   draw: game Lua %.1f ms, C++ calls %.1f ms (renderer %.1f ms: editions %.1f, flames %.1f, background %.1f (swirl grid %.1f of which maths %.1f, keyframes %.1f), GPU wait %.1f)",
						(drw - drw_c) * k, drw_c * k, d[1], d[2], d[3], d[4], d[7] or 0, d[9] or 0, d[8] or 0, d[5]))
					print(string.format("[perf]   sound mixer %.1f ms per frame", d[6]))
					print("[perf]   top C++ calls, ms (calls) per frame: " .. graphics._b360_topCalls(8, frames))
				else
					print(string.format("[perf]   garbage collector %.1f ms per frame, %d full collections", perf_gc.time * k, perf_gc.full))
				end
			end
			acc, worst, frames, window_start = 0, 0, 0, now
			upd, drw, pres, calls, verts = 0, 0, 0, 0, 0
			upd_c, drw_c = 0, 0
			perf_gc.time, perf_gc.full, perf_gc.full_time = 0, 0, 0
		end
		if cfg.B360_SHOW_FPS then
			font = font or graphics.newFont("resources/fonts/m6x11plus.ttf", 24)
			graphics.push("all")
			graphics.setCanvas()
			graphics.setShader()
			graphics.origin()
			local text
			if frame_info then
				local vb, cpu, lerp = frame_info()
				if lerp then
					-- Each game frame and one halfway to it are shown.
					text = string.format("%d FPS (game %d)  %.1f ms  CPU %.1f ms  [30>60]", 2 * timer.getFPS(),
						timer.getFPS(), shown_ms, cpu)
				else
					text = string.format("%d FPS  %.1f ms  CPU %.1f ms  [%s]", timer.getFPS(), shown_ms, cpu,
						vb == 2 and "30" or "60")
				end
			else
				text = string.format("%d FPS  %.1f ms", timer.getFPS(), shown_ms)
			end
			graphics.setColor(0, 0, 0, 0.6)
			graphics.rectangle("fill", 8, 8, font:getWidth(text) + 16, font:getHeight() + 8)
			graphics.setColor(1, 1, 1, 1)
			graphics.print(text, font, 16, 12)
			graphics.pop()
		end
		local t = timer.getTime()
		local r = present(...)
		pres = pres + timer.getTime() - t
		return r
	end
end

-- Original Xbox (64 MB): always the 1x textures. The 2x Jokers atlas alone
-- is 17 MB of pixels, and decoding it needs that much again for a moment.
local function force_1x()
	local sys = love.system
	local os_name = sys and sys.getOS and sys.getOS()
	return os_name == "Xbox (nxdk)" or config().B360_FORCE_1X == true
end

-- FNV-1a of a string, as an unsigned 32-bit number (checks that a game file
-- is the one a native replacement was written from).
local function fnv1a(s)
	local bxor = bit.bxor
	local h = 2166136261
	for i = 1, #s do
		h = bxor(h, s:byte(i))
		if h < 0 then h = h + 4294967296 end
		-- h * 16777619 mod 2^32, exact in doubles: 16777619 = 2^24 + 403.
		h = (h * 403 + (h % 256) * 16777216) % 4294967296
	end
	return h
end

-- prep_draw (the transform for drawing each card, text and UI element) in
-- C++ (l_move.cpp), for the misc_functions.lua it was written from.
-- b360_config.lua: B360_NATIVE_MOVE = false keeps the game's.
local PREP_DRAW_FNV = 527899493
local function install_native_prep_draw()
	local native = love._b360_nativePrepDraw
	if not native or config().B360_NATIVE_MOVE == false or type(prep_draw) ~= "function" or type(bit) ~= "table" then
		return
	end
	local misc = love.filesystem.read("functions/misc_functions.lua") or ""
	local a = misc:find("function prep_draw(", 1, true)
	local z = misc:find("function get_chosen_triangle_from_rect(", 1, true)
	if not a or not z or fnv1a(misc:sub(a, z - 1)) ~= PREP_DRAW_FNV then
		print("[b360] prep_draw: the game's own (functions/misc_functions.lua isn't the one this runtime knows)")
		return
	end
	prep_draw = native()
	print("[b360] prep_draw: native")
end

-- Original Xbox: Balatro stops Lua's own collector and steps it for 0.3 ms a
-- frame, collecting fully only past 300 MB. With 64 MB and a 733 MHz CPU
-- that falls behind, so a bigger slice and a low ceiling (measured over
-- long autoplay runs: ~1 ms a frame keeps the heap under 12 MB).
-- b360_config.lua: B360_GC_MS, B360_GC_CEILING_MB.
hooks["functions/misc_functions"] = function()
	install_native_prep_draw()
	if type(nuGC) ~= "function" then return end
	local cfg = config()
	local sys = love.system
	local on_xbox = sys and sys.getOS and sys.getOS() == "Xbox (nxdk)"
	if not on_xbox and not cfg.B360_GC_MS then return end
	local budget = (tonumber(cfg.B360_GC_MS) or 1.0) / 1000
	local ceiling = tonumber(cfg.B360_GC_CEILING_MB) or 16
	local getTime = love.timer.getTime
	nuGC = function(time_budget, memory_ceiling, disable_otherwise)
		local t0 = getTime()
		local steps = 0
		while getTime() - t0 < budget and steps < 1000 do
			collectgarbage("step", 1)
			steps = steps + 1
		end
		if collectgarbage("count") / 1024 > ceiling then
			collectgarbage("collect")
			perf_gc.full = perf_gc.full + 1
		end
		if disable_otherwise then collectgarbage("stop") end
		perf_gc.time = perf_gc.time + getTime() - t0
	end
end

-- Description text (what jokers, vouchers, tags... do) is drawn at
-- 0.32 * the font's DESCSCALE (G.LANG.font, game.lua); Balatro multiplies it
-- by 1.5 for its mobile layout (G.F_MOBILE_UI, unused on PC). Popups size
-- themselves to their text, so only that text grows; names, cards and the
-- rest of the screen keep their size. Fonts are shared between languages,
-- so scale each one's own value once.
local function apply_desc_scale(G)
	local font = G.LANG and G.LANG.font
	if type(font) ~= "table" or type(font.DESCSCALE) ~= "number" then return end
	local cfg = config()
	local scale = tonumber(cfg.B360_DESC_SCALE)
	if not scale then
		local sys = love.system
		scale = (sys and sys.getOS and sys.getOS() == "Xbox (nxdk)") and 1.4 or 1
	end
	scale = math.max(0.5, math.min(2, scale))
	font.b360_desc_base = font.b360_desc_base or font.DESCSCALE
	font.DESCSCALE = font.b360_desc_base * scale
end

hooks["game"] = function()
	if type(Game) ~= "table" or type(Game.init) ~= "function" then return end
	if type(Game.set_render_settings) == "function" and force_1x() then
		local orig = Game.set_render_settings
		Game.set_render_settings = function(self, ...)
			if self.SETTINGS and self.SETTINGS.GRAPHICS then self.SETTINGS.GRAPHICS.texture_scaling = 1 end
			return orig(self, ...)
		end
	end
	local orig_init = Game.init
	Game.init = function(self, ...)
		local r = orig_init(self, ...)
		apply_console_flags(self)
		return r
	end
	-- Pixel Art Smoothing loads every texture again (the 2x set is ~170 MB
	-- with mipmaps), and the old set goes only when the garbage collector
	-- gets to its images, which Balatro allows 0.3 ms a frame: turning it
	-- off and on kept three sets at once and ran the console out of memory
	-- (issue #3). Collect right away; the render thread frees the textures
	-- once the frames using them are drawn.
	--
	-- Even so, the new set loaded while the old one was still there, and the
	-- console ran out of memory turning it on again in a run. So the old
	-- set's memory goes first: set_render_settings loads every atlas it
	-- loaded before again, and points every sprite at the new one before
	-- anything is drawn.
	if type(Game.set_render_settings) == "function" then
		local orig_render_settings = Game.set_render_settings
		local graphics = love.graphics
		local unload, free_mb = graphics._b360_unloadImages, graphics._b360_freeMemory
		local function old_images(self, list, lists, atlases)
			for _, defs in ipairs(lists) do
				for _, def in ipairs(defs) do
					local atlas = def.name and atlases[def.name]
					if type(atlas) == "table" and atlas.image then list[#list + 1] = atlas.image end
				end
			end
		end
		Game.set_render_settings = function(self, ...)
			local unloaded = 0
			if unload and type(self.ASSET_ATLAS) == "table" and type(self.ANIMATION_ATLAS) == "table" then
				local list = {}
				old_images(self, list, {self.asset_atli or {}, self.asset_images or {}}, self.ASSET_ATLAS)
				old_images(self, list, {self.animation_atli or {}}, self.ANIMATION_ATLAS)
				if #list > 0 then unloaded = unload(list) end
			end
			local r = orig_render_settings(self, ...)
			collectgarbage("collect")
			if unloaded > 0 then
				local st = graphics.getStats()
				local mb = free_mb and free_mb()
				print(string.format("[b360] textures reloaded: %d images, %.0f MB%s", st.images,
					st.texturememory / 1048576, mb and string.format(", %.0f MB free", mb) or ""))
			end
			return r
		end
	end
	-- Fonts load on first use (Balatro creates one per language, 60+ MB in
	-- total). Load the current language's font while the game is still
	-- starting up, instead of when the main menu first shows text. The
	-- main menu's profile button checks the gamertag's glyphs in the
	-- "all1" font (GoNotoCurrent, 14.5 MB, 0.76 s from USB), so load that
	-- one now too when the gamertag is shown.
	if type(Game.set_language) == "function" then
		local orig_set_language = Game.set_language
		Game.set_language = function(self, ...)
			local r = orig_set_language(self, ...)
			apply_desc_scale(self)
			local font = self.LANG and self.LANG.font and self.LANG.font.FONT
			if font then pcall(font.getWidth, font, "0") end
			local all1 = self.F_DISP_USERNAME and self.LANGUAGES and self.LANGUAGES.all1
			font = all1 and all1.font and all1.font.FONT
			if font then pcall(font.getWidth, font, "0") end
			return r
		end
	end
end

-- UIElement:set_values() runs Moveable.init again on an element that already
-- has a transform (whenever it isn't called with recalculate), and
-- Moveable.init appends the element to G.MOVEABLES and
-- G.STAGE_OBJECTS[G.STAGE] once more. Moveable/Node:remove() delete only the
-- first copy, so every removed element leaves a stale entry behind that holds
-- its whole UI tree (blind select, shop: about 15 a round), and Game:update
-- calls update() on every G.MOVEABLES entry each frame, duplicates included.
-- On the 32-bit host build, by ante 8 that is 20 MB more Lua heap and twice
-- the update time of ante 1 (the same happens on PC with LOVE 11.5). Drop
-- the second entry right after it is added.
local function fix_duplicate_registration()
	if type(UIElement) ~= "table" or type(UIElement.set_values) ~= "function" then return end
	local set_values = UIElement.set_values
	local function drop_duplicate(list, self)
		local n = list and #list or 0
		if n < 2 or list[n] ~= self then return end
		for i = 1, n - 1 do
			if list[i] == self then
				list[n] = nil
				return
			end
		end
	end
	UIElement.set_values = function(self, T, recalculate, ...)
		local again = not recalculate and self.T ~= nil
		local r = set_values(self, T, recalculate, ...)
		if again and G then
			drop_duplicate(G.MOVEABLES, self)
			drop_duplicate(G.STAGE_OBJECTS and G.STAGE_OBJECTS[G.STAGE], self)
		end
		return r
	end
end

-- Two things Balatro keeps for the rest of a run, drawing and updating
-- them every frame although nothing shows: a PC never notices, but on the
-- console a run got slower ante by ante (by ante 8, twice the draw calls
-- and a third more Lua work in every screen than at ante 1).
--
-- Each round's "Cash Out" button is a UIBox of its own whose major is the
-- round summary (functions/common_events.lua); removing the summary leaves
-- it in G.I.UIBOX, off screen. A UIBox removed here takes the UIBoxes
-- still aligned to it along. That's role.major, which the game re-points:
-- config.major keeps the first major, and the tags on the HUD are each
-- aligned to the one before, so a used-up Double Tag took the tags it had
-- just added with it (1.0.1).
hooks["engine/ui"] = function()
	fix_duplicate_registration()
	if type(UIBox) ~= "table" or type(UIBox.remove) ~= "function" then return end
	local remove = UIBox.remove
	UIBox.remove = function(self, ...)
		local r = remove(self, ...)
		local list = G and G.I and G.I.UIBOX
		if list then
			local minors
			for _, box in ipairs(list) do
				if box ~= self and box.role and box.role.major == self then
					minors = minors or {}
					minors[#minors + 1] = box
				end
			end
			if minors then
				for _, box in ipairs(minors) do
					if not box.REMOVED then box:remove() end
				end
			end
		end
		return r
	end
end

-- Each defeated blind leaves its dissolve particles (blind.lua,
-- Blind:defeat) among the run-long Blind's children and in G.I.MOVEABLE,
-- emptied after a second. Remove the last defeat's before the next.
hooks["blind"] = function()
	if type(Blind) ~= "table" or type(Blind.defeat) ~= "function" then return end
	local defeat = Blind.defeat
	Blind.defeat = function(self, ...)
		local old = self.children and self.children.particles
		if type(old) == "table" and type(old.remove) == "function" and not old.REMOVED then
			old:remove()
			self.children.particles = nil
		end
		return defeat(self, ...)
	end
end

-- Particle systems (engine/particles.lua) move and draw every particle in
-- Lua each frame: a Planet pack's sky keeps ~200 alive, ~15% of that screen's
-- work. Spawning stays the game's (it draws on math.random); moving and
-- drawing go to love.graphics._b360_particles*, which do the same arithmetic
-- in C++ (l_graphics.cpp). Only for the particles.lua it was written
-- against (Balatro 1.0.1o); any other keeps the game's own.
local PARTICLES_FNV = 2516319127
hooks["engine/particles"] = function()
	local graphics = love.graphics
	if type(Particles) ~= "table" or not graphics._b360_particlesMove or type(bit) ~= "table" then return end
	if config().B360_NATIVE_PARTICLES == false then return end
	local source = love.filesystem.read("engine/particles.lua")
	if not source or fnv1a(source) ~= PARTICLES_FNV then
		print("[b360] particles: the game's own (engine/particles.lua isn't the one this runtime knows)")
		return
	end
	local new_list, adopt = graphics._b360_newParticleList, graphics._b360_particlesAdopt
	local move_all, draw_all = graphics._b360_particlesMove, graphics._b360_particlesDraw
	local update = Particles.update
	local function native(self)
		local list = rawget(self, "_b360_list")
		if not list then
			list = new_list()
			self._b360_list = list
			self._b360_palette = {}
		end
		adopt(list, self.particles, self._b360_palette)
		return list
	end
	Particles.update = function(self, dt)
		update(self, dt)
		native(self)
	end
	Particles.move = function(self, dt)
		if G.SETTINGS.paused and not self.created_on_pause then return end
		Moveable.move(self, dt)
		if self.timer_type ~= "REAL" then dt = dt * G.SPEEDFACTOR end
		move_all(native(self), self.particles, dt, self.scale, self.lifespan)
	end
	Particles.draw = function(self, alpha)
		alpha = alpha or 1
		prep_draw(self, 1)
		graphics.translate(self.T.w / 2, self.T.h / 2)
		draw_all(native(self), self._b360_palette, alpha, 1 - self.fade_alpha)
		graphics.pop()
		add_to_drawhash(self)
		self:draw_boundingrect()
	end
end

-- Every frame the controller tests the cursor against every node drawn
-- (Controller:get_cursor_collision), ~9-11% of each screen's Lua work:
-- Node:collides_with_point and the point helpers it calls go to
-- love._b360_collidesWithPoint (l_accel.cpp), the same arithmetic in C++.
-- UIElement's own calls Node.collides_with_point; flatten_classes copies it
-- into the subclasses. Only for the files it was written against.
local NODE_FNV, POINT_HELPERS_FNV = 2392915978, 2754489206
hooks["engine/node"] = function()
	local collides = love._b360_collidesWithPoint
	if type(Node) ~= "table" or not collides or type(bit) ~= "table" then return end
	if config().B360_NATIVE_COLLISION == false then return end
	local node = love.filesystem.read("engine/node.lua")
	local misc = love.filesystem.read("functions/misc_functions.lua") or ""
	local a = misc:find("function point_translate(", 1, true)
	local z = misc:find("function lighten(", 1, true)
	if not node or fnv1a(node) ~= NODE_FNV or not a or not z or fnv1a(misc:sub(a, z - 1)) ~= POINT_HELPERS_FNV then
		print("[b360] cursor collision: the game's own (engine/node.lua isn't the one this runtime knows)")
		return
	end
	Node.collides_with_point = collides
end

-- Performance: Balatro's classes (engine/object.lua, the SNKRX/classic
-- pattern) resolve methods through a chain of __index tables, e.g.
-- Card -> Moveable -> Node -> Object. Plain Lua 5.1 pays for every hop on
-- every method call (LuaJIT mostly optimises it away). Once all game code is
-- loaded, copy inherited methods into each subclass so lookups resolve in
-- one hop. Metatables are untouched, so Object:is() and explicit
-- Parent.method(self) calls keep working, and subclass overrides win.
local function flatten_classes()
	if type(Object) ~= "table" then return 0 end
	local classes = {}
	local function is_class(t)
		return type(t) == "table" and rawget(t, "__index") == t and rawget(t, "super") ~= nil
	end
	for _, v in pairs(_G) do
		if is_class(v) then classes[#classes + 1] = v end
	end
	local copied = 0
	for _, cls in ipairs(classes) do
		local parent = rawget(cls, "super")
		local depth = 0
		while type(parent) == "table" and depth < 32 do
			for k, v in pairs(parent) do
				if type(v) == "function" and type(k) == "string" and k:sub(1, 2) ~= "__"
					and rawget(cls, k) == nil then
					rawset(cls, k, v)
					copied = copied + 1
				end
			end
			parent = rawget(parent, "super")
			depth = depth + 1
		end
	end
	return copied, #classes
end

-- The swirling backgrounds (background.fs in a run, splash.fs on the title
-- screen) cover the screen in blocks of about two pixels, and are each
-- frame's most costly draw after the CRT pass: draw them at half size.
local HALF_RES_SHADERS = { ["background.fs"] = true, ["splash.fs"] = true }

-- The CRT effect's bloom (Settings > Graphics) sums a 7x7 grid of samples
-- for every pixel of the screen: 49 texture reads in a loop, about 75 ms a
-- frame on the console. These 9 reads, every other one of the grid's inner
-- 5x5, weighted to give the same total, look nearly the same for a soft
-- glow. B360_CRT_BLOOM = "original" keeps the game's loop.
-- Each tap is the game's: the darkest channel past 0.6, stretched to 0..1
-- (max(2.5*c - 1.5, 0) per channel, then the minimum, is the same thing).
-- Its weight is the game's 2 - |i+j|/6 for the tap's place in the grid,
-- times 79.33/15.33 (the 7x7's weights over these 9's), over 9.
local BLOOM_TAPS = {
	{ -2, -2, "0.766506" }, { 0, -2, "0.958132" }, { 2, -2, "1.149758" },
	{ -2, 0, "0.958132" }, { 0, 0, "1.149758" }, { 2, 0, "0.958132" },
	{ -2, 2, "1.149758" }, { 0, 2, "0.958132" }, { 2, 2, "0.766506" },
}
local function bloom_code()
	local lines = {
		"        MY_HIGHP_OR_MEDIUMP vec4 samp;",
		"        MY_HIGHP_OR_MEDIUMP float glow = 0.0;",
	}
	for _, t in ipairs(BLOOM_TAPS) do
		lines[#lines + 1] = string.format("        samp = Texel(tex, tc + vec2(%.4f, %.4f));", 0.0015 * t[1], 0.0015 * t[2])
		lines[#lines + 1] = "        glow += max(2.5*min(min(samp.r, samp.g), samp.b) - 1.5, 0.)*" .. t[3] .. ";"
	end
	lines[#lines + 1] = "        col = vec4(glow);"
	return table.concat(lines, "\n") .. "\n"
end

local function fast_bloom(source)
	local first = source:find("MY_HIGHP_OR_MEDIUMP float bloom_dist", 1, true)
	local last_s, last_e = source:find("col /= float(BLOOM_AMT*BLOOM_AMT);", 1, true)
	if not first or not last_s or last_s < first then return nil end
	-- Back to the start of the line, so the replacement keeps its indent.
	while first > 1 and source:sub(first - 1, first - 1) ~= "\n" do first = first - 1 end
	return source:sub(1, first - 1) .. bloom_code() .. source:sub(last_e + 1)
end

local function install_shader_hooks(cfg)
	local graphics = love.graphics
	local half_res = cfg.B360_HALF_RES_BACKGROUND ~= false and graphics._b360_setHalfResolution
	local bloom = cfg.B360_CRT_BLOOM ~= "original"
	local sys = love.system
	-- the original Xbox draws none of the CRT shader (and needs its name)
	if sys and sys.getOS and sys.getOS() == "Xbox (nxdk)" then bloom = false end
	local new_shader = graphics.newShader
	graphics.newShader = function(code, ...)
		local file = type(code) == "string" and not code:find("\n") and code:match("([^/]+)$")
		if file == "CRT.fs" and bloom then
			local source = love.filesystem.read(code)
			local patched = source and fast_bloom(source)
			if patched then
				code = patched
			else
				print("[b360] CRT.fs: the bloom loop wasn't found; drawing the game's own")
			end
		end
		local shader = new_shader(code, ...)
		if half_res and file and HALF_RES_SHADERS[file] then
			graphics._b360_setHalfResolution(shader, true)
		end
		return shader
	end
end

-- Native movement (hooks["engine/moveable"]): the native move calls the
-- other native methods directly, which is only right while no class has its
-- own version of them (the game has none; a mod might). Otherwise every
-- class gets the game's Lua back.
local native_move
local function check_native_move()
	if not native_move then return end
	local fns, orig = native_move.fns, native_move.orig
	local clash
	for _, v in pairs(_G) do
		if type(v) == "table" and rawget(v, "__index") == v and rawget(v, "super") ~= nil then
			for name, f in pairs(fns) do
				local own = rawget(v, name)
				if name ~= "move" and own ~= nil and own ~= f then clash = name end
			end
		end
	end
	if not clash then return end
	print("[b360] movement: the game's own (a class has its own " .. clash .. ")")
	for _, v in pairs(_G) do
		if type(v) == "table" and rawget(v, "__index") == v then
			for name, f in pairs(fns) do
				if rawget(v, name) == f then rawset(v, name, orig[name]) end
			end
		end
	end
	native_move = nil
end

-- Called by boot.lua after main.lua (and every module it requires) loaded.
function love._b360_postmain()
	local copied, n = flatten_classes()
	print(string.format("[b360] flattened %d methods into %d classes", copied or 0, n or 0))
	check_native_move()
	local cfg = config()
	if type(cfg.B360_SAFE_AREA) == "number" and love.graphics._b360_setSafeArea then
		love.graphics._b360_setSafeArea(cfg.B360_SAFE_AREA)
	end
	if love.graphics._b360_deviceOption then
		-- original Xbox renderer settings
		if type(cfg.B360_OGX_PIXEL_OFFSET) == "number" then
			love.graphics._b360_deviceOption("pixel_offset", cfg.B360_OGX_PIXEL_OFFSET)
		end
		if type(cfg.B360_OGX_BG) == "string" then
			love.graphics._b360_deviceOption("bg", cfg.B360_OGX_BG)
		end
	end
	apply_frame_rate(cfg)
	install_perf_tools(cfg)
	install_shader_hooks(cfg)
end

-- Screen layout, in Balatro's tiles. The picture is scaled so the room plus
-- its padding fills the screen's width or height, whichever runs out first;
-- a 4:3 screen runs out of width, so everything is drawn smaller than on a
-- 16:9 one. TILESIZE and TILESCALE don't change that (resizing works the
-- scale out again) and TILESIZE also sets the font's raster size. Bigger
-- cards do help, with their rows kept at the original width (below).
--   B360_LAYOUT = "original" | "4:3"   (default "4:3" on the original Xbox)
--   B360_CARD_SIZE, B360_TILE_W, B360_TILE_H, B360_ROOM_PAD_W,
--   B360_ROOM_PAD_H, B360_COLLISION_BUFFER override single values.
local layouts = {
	original = {},
	["4:3"] = {CARD_SIZE = 2.6, COLLISION_BUFFER = 0.03},
}
local function layout()
	local cfg = config()
	local sys = love.system
	local on_ogx = sys and sys.getOS and sys.getOS() == "Xbox (nxdk)"
	local name = cfg.B360_LAYOUT or (on_ogx and "4:3" or "original")
	local l = {}
	for k, v in pairs(layouts[name] or {}) do l[k] = v end
	for _, k in ipairs({"CARD_SIZE", "TILE_W", "TILE_H", "ROOM_PAD_W", "ROOM_PAD_H", "COLLISION_BUFFER"}) do
		local v = tonumber(cfg["B360_" .. k])
		if v then l[k] = v end
	end
	return l
end

hooks["globals"] = function()
	if type(Game) ~= "table" or type(Game.set_globals) ~= "function" then return end
	local l = layout()
	if next(l) == nil then return end
	-- globals.lua runs G = Game() as it loads, so G already has the values.
	local function apply(self)
		if l.TILE_W then self.TILE_W = l.TILE_W end
		if l.TILE_H then self.TILE_H = l.TILE_H end
		if l.CARD_SIZE then
			self.CARD_W = l.CARD_SIZE * 35 / 41
			self.CARD_H = l.CARD_SIZE * 47 / 41
			self.HIGHLIGHT_H = 0.2 * self.CARD_H
		end
		if l.COLLISION_BUFFER then self.COLLISION_BUFFER = l.COLLISION_BUFFER end
	end
	if type(G) == "table" and G.CARD_W then apply(G) end
	local orig_globals = Game.set_globals
	Game.set_globals = function(self, ...)
		local r = orig_globals(self, ...)
		apply(self)
		return r
	end
	if type(Game.init_window) ~= "function" or not (l.ROOM_PAD_W or l.ROOM_PAD_H) then return end
	-- Game:init_window sets the padding and uses it straight away.
	local orig_window = Game.init_window
	Game.init_window = function(self, ...)
		local r = orig_window(self, ...)
		self.ROOM_PADDING_W = l.ROOM_PAD_W or self.ROOM_PADDING_W
		self.ROOM_PADDING_H = l.ROOM_PAD_H or self.ROOM_PADDING_H
		self.WINDOWTRANS.w = self.TILE_W + 2 * self.ROOM_PADDING_W
		self.WINDOWTRANS.h = self.TILE_H + 2 * self.ROOM_PADDING_H
		local s = self.TILESIZE * self.TILESCALE
		self.window_prev = {orig_scale = self.TILESCALE, w = self.WINDOWTRANS.w * s, h = self.WINDOWTRANS.h * s,
			orig_ratio = self.WINDOWTRANS.w / self.WINDOWTRANS.h}
		love.resize(love.graphics.getWidth(), love.graphics.getHeight())
		return r
	end
end

-- Bigger cards in rows of the original width: the rows' widths are counted in
-- cards, so they'd grow too and run into the side panel. The cards overlap a
-- little more instead, as they do with a full hand.
local keep_width = {joker = true, consumeable = true, hand = true, play = true}
hooks["cardarea"] = function()
	if type(CardArea) ~= "table" or type(CardArea.init) ~= "function" then return end
	local size = layout().CARD_SIZE
	if not size or size <= 2.4 then return end
	local k = 2.4 / size
	local orig = CardArea.init
	CardArea.init = function(self, X, Y, W, H, config, ...)
		if type(W) == "number" and type(config) == "table" and keep_width[config.type] then W = W * k end
		return orig(self, X, Y, W, H, config, ...)
	end
end

-- Steadier cards at low frame rates. Moveable:move_xy pulls each card toward
-- its target by (1 - e^(-50 dt)) * 35 * dt of the gap per frame, plus some
-- of last frame's step. At 60 fps that is a third of the gap; below ~25 fps
-- it passes 1, so the card overshoots and swings back each frame (at 15 fps,
-- 70% too far, for half a second), and the tilt that follows its speed flips
-- with it: the wiggle. Capping the pull at 0.8 changes nothing at 30 fps and
-- up, and at 15 fps cards settle as fast without the swing. Only where cards
-- are drawn moves (VT); where they are (T), and so the game, is untouched.
--   B360_STEADY_CARDS = false   Balatro's own motion (default on the original Xbox)
--   B360_STEADY_CARDS = 0.6     a stronger cap (any number from 0.3 to 1)
-- Moveable:move and the methods it calls (move_xy, move_r, get_major...)
-- run for every card, text and UI element every frame, about a third of a
-- busy screen's Lua work: love._b360_nativeMove (l_move.cpp) has the same
-- code in C++, giving the same numbers, for the moveable.lua it was written
-- from. b360_config.lua: B360_NATIVE_MOVE = false keeps the game's Lua.
local MOVEABLE_FNV = 95889503
local function install_native_move(cfg, kmax)
	local native = love._b360_nativeMove
	if not native or cfg.B360_NATIVE_MOVE == false or type(bit) ~= "table" then return end
	local source = love.filesystem.read("engine/moveable.lua")
	if not source or fnv1a(source) ~= MOVEABLE_FNV then
		print("[b360] movement: the game's own (engine/moveable.lua isn't the one this runtime knows)")
		return
	end
	local fns = native(Moveable.align_to_major, kmax or 0)
	local orig = {}
	for name, f in pairs(fns) do
		orig[name] = Moveable[name]
		Moveable[name] = f
	end
	native_move = {fns = fns, orig = orig}
	print("[b360] movement: native")
end

hooks["engine/moveable"] = function()
	if type(Moveable) ~= "table" or type(Moveable.move_xy) ~= "function" then return end
	local cfg = config()
	local sys = love.system
	local on_ogx = sys and sys.getOS and sys.getOS() == "Xbox (nxdk)"
	local setting = cfg.B360_STEADY_CARDS
	if setting == nil then setting = on_ogx end
	if not setting then
		install_native_move(cfg, 0)
		return
	end
	local kmax = tonumber(setting) or 0.8
	kmax = math.max(0.3, math.min(1, kmax))
	local sqrt, abs = math.sqrt, math.abs
	Moveable.move_xy = function(self, dt)
		local T, VT, vel = self.T, self.VT, self.velocity
		if (T.x ~= VT.x or abs(vel.x) > 0.01) or (T.y ~= VT.y or abs(vel.y) > 0.01) then
			local e = G.exp_times.xy
			local k = (1 - e) * 35 * dt
			if k > kmax then k = kmax end
			vel.x = e * vel.x + k * (T.x - VT.x)
			vel.y = e * vel.y + k * (T.y - VT.y)
			local mv = G.exp_times.max_vel
			if vel.x * vel.x + vel.y * vel.y > mv * mv then
				local actual = sqrt(vel.x * vel.x + vel.y * vel.y)
				vel.x = mv * vel.x / actual
				vel.y = mv * vel.y / actual
			end
			self.STATIONARY = false
			VT.x = VT.x + vel.x
			VT.y = VT.y + vel.y
			if abs(VT.x - T.x) < 0.01 and abs(vel.x) < 0.01 then VT.x = T.x; vel.x = 0 end
			if abs(VT.y - T.y) < 0.01 and abs(vel.y) < 0.01 then VT.y = T.y; vel.y = 0 end
		end
	end
	install_native_move(cfg, kmax)
end

-- Wrap require so hooks run once their module has loaded.
local orig_require = require
function require(name)
	local first = package.loaded[name] == nil
	local result = orig_require(name)
	if first and hooks[name] then
		local h = hooks[name]
		hooks[name] = nil
		h()
	end
	return result
end
