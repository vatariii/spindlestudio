-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- The stock OBS Studio half of the Stage 4 comparison, loaded through OBS
-- Studio's own Scripts tool from the collection obs_bench.py writes. It does
-- inside OBS what QaBench4.cpp does inside Spindle Studio, at the same rates:
--
--   * 1.5 s after the window has loaded: start the recording and the stream;
--   * when both run: every 100 ms (W2/W3) one Liquid Glass message straight to
--     the page through obs-browser's javascript_event ("spindle-lgm", gen 1,
--     seq counting up, no badges or emotes, so the page loads no picture), and
--     the alert's video and sound restarted every alert_every seconds;
--   * every 10 s one JSON line of libobs's counters to the samples file (the
--     same keys as Spindle Studio's s4-bench-w<n>-samples.jsonl);
--   * after the given minutes: a last sample, stop both outputs, wait for them,
--     then write the done file. The driver closes OBS after that.
--
-- No network: the stream goes to the local listener the driver started, and
-- obs-websocket is not used. Frames skipped by encoding lag are not exposed to
-- scripts; the driver reads them, like the other end counters, from the log.
--
-- Not equal between the two halves, and stated in the comparison output: OBS
-- runs script timers on libobs's graphics thread, so this driver's own work
-- (the javascript_event calls, the media restarts, the counter reads) is done
-- on the thread that renders the frames, where QaBench4.cpp works on Spindle
-- Studio's UI thread. To keep that cost small, a sample is only formatted and
-- kept in memory; the samples file is written in one go after both outputs
-- have stopped (the file itself is created when the outputs start, so the
-- driver can see that the run began). The done file carries "liveAtUnix", the
-- wall clock (whole seconds) at which the measured window began, so the
-- driver can place process samples in the same window as Spindle Studio's.

obs = obslua

local S = {}
local st = {
	started = false, live = false, done = false, n = 0, messages = 0, alerts = 0, seq = 0,
	clock0 = 0, wall0 = nil, lag0 = 0, total0 = 0, lastBytes = 0, lastT = 0, problems = {},
	file = nil, lines = {},
}
local COLORS = { "#9B7BFF", "#5FD3A2", "#FF8A65", "#64B5F6", "#F06292", "#FFD54F" }

local function now_s()
	return obs.os_gettime_ns() / 1e9
end

local function problem(what)
	for _, p in ipairs(st.problems) do
		if p == what then return end
	end
	table.insert(st.problems, what)
end

local function jstr(s)
	s = tostring(s or "")
	s = s:gsub('\\', '\\\\'):gsub('"', '\\"'):gsub('\n', '\\n'):gsub('\r', '\\r'):gsub('\t', '\\t')
	return '"' .. s .. '"'
end

local function jnum(v)
	if v == nil or v ~= v then return "null" end
	if math.floor(v) == v and math.abs(v) < 1e15 then return string.format("%d", v) end
	return string.format("%.3f", v)
end

local function with_source(name, fn)
	if not name or name == "" then return false end
	local src = obs.obs_get_source_by_name(name)
	if not src then return false end
	fn(src)
	obs.obs_source_release(src)
	return true
end

local function sample()
	local t = now_s() - st.clock0
	local stream = obs.obs_frontend_get_streaming_output()
	local rec = obs.obs_frontend_get_recording_output()
	local sDropped, sTotal, bytes, rTotal = 0, 0, 0, 0
	if stream then
		sDropped = obs.obs_output_get_frames_dropped(stream)
		sTotal = obs.obs_output_get_total_frames(stream)
		bytes = obs.obs_output_get_total_bytes(stream)
		obs.obs_output_release(stream)
	end
	if rec then
		rTotal = obs.obs_output_get_total_frames(rec)
		obs.obs_output_release(rec)
	end
	local kbps = 0
	if t > st.lastT then kbps = (bytes - st.lastBytes) * 8 / 1000 / (t - st.lastT) end
	st.lastBytes, st.lastT = bytes, t
	local s = {
		{ "t", math.floor(t * 10 + 0.5) / 10 },
		{ "fps", obs.obs_get_active_fps() },
		{ "renderMs", obs.obs_get_average_frame_time_ns() / 1e6 },
		{ "renderLagged", obs.obs_get_lagged_frames() - st.lag0 },
		{ "renderTotal", obs.obs_get_total_frames() - st.total0 },
		{ "streamDropped", sDropped },
		{ "streamTotal", sTotal },
		{ "streamKbps", kbps },
		{ "recordTotal", rTotal },
		{ "messages", st.messages },
		{ "alerts", st.alerts },
	}
	local parts = {}
	for _, kv in ipairs(s) do table.insert(parts, jstr(kv[1]) .. ":" .. jnum(kv[2])) end
	local line = "{" .. table.concat(parts, ",") .. "}"
	-- Kept in memory; written by write_samples() once the outputs have stopped.
	table.insert(st.lines, line)
	return line
end

local function write_samples()
	if not st.file then return end
	for _, line in ipairs(st.lines) do st.file:write(line, "\n") end
	st.lines = {}
	st.file:close()
	st.file = nil
end

local function send_message()
	st.seq = st.seq + 1
	local n = st.seq
	local payload = '{"type":"message","id":' .. jstr("obsbench-" .. n)
		.. ',"user":' .. jstr(string.format("Test_Viewer_%d", 100 + (n * 37) % 900))
		.. ',"text":"Hello from a test chat message.","role":"regular","action":false'
		.. ',"at":' .. jnum(os.time() * 1000)
		.. ',"badges":[],"emotes":[],"color":' .. jstr(COLORS[(n % #COLORS) + 1])
		.. ',"gen":1,"seq":' .. jnum(n) .. '}'
	local sent = with_source(S.overlay, function(src)
		local ph = obs.obs_source_get_proc_handler(src)
		local cd = obs.calldata_create()
		obs.calldata_set_string(cd, "eventName", "spindle-lgm")
		obs.calldata_set_string(cd, "jsonString", payload)
		if not obs.proc_handler_call(ph, "javascript_event", cd) then problem("javascript_event failed") end
		obs.calldata_destroy(cd)
	end)
	if sent then st.messages = st.messages + 1 else problem("the overlay source is missing") end
end

local function restart_alert()
	local a = with_source(S.alert_video, function(src) obs.obs_source_media_restart(src) end)
	local b = with_source(S.alert_sound, function(src) obs.obs_source_media_restart(src) end)
	if a and b then st.alerts = st.alerts + 1 else problem("an alert source is missing") end
end

local function write_done(last)
	local f = io.open(S.done, "w")
	if not f then return end
	local probs = {}
	for _, p in ipairs(st.problems) do table.insert(probs, jstr(p)) end
	f:write("{", '"ok":', (#st.problems == 0) and "true" or "false",
		',"workload":', jnum(S.workload), ',"minutes":', jnum(S.minutes),
		',"messages":', jnum(st.messages), ',"alerts":', jnum(st.alerts), ',"ticks":', jnum(st.n),
		',"liveAtUnix":', jnum(st.wall0),
		',"problems":[', table.concat(probs, ","), '],"last":', last or "null", "}\n")
	f:close()
end

local tick, wait_stopped

wait_stopped = function()
	local stopped = not obs.obs_frontend_streaming_active() and not obs.obs_frontend_recording_active()
	if stopped or now_s() - st.stopAt > 90 then
		obs.remove_current_callback()
		if not stopped then problem("the outputs did not stop") end
		write_samples()
		write_done(st.last)
	end
end

local function finish(why)
	if st.done then return end
	st.done = true
	if why then problem(why) end
	obs.timer_remove(tick)
	if st.live then
		st.last = sample()
		if not obs.obs_frontend_streaming_active() then problem("the stream was not live to the end") end
		if not obs.obs_frontend_recording_active() then problem("the recording was not active to the end") end
	end
	obs.obs_frontend_streaming_stop()
	obs.obs_frontend_recording_stop()
	st.stopAt = now_s()
	obs.timer_add(wait_stopped, 250)
end

tick = function()
	if st.done then return end
	local i = st.n
	st.n = st.n + 1
	if S.workload >= 2 then
		send_message()
		if i % (S.alert_every * 10) == S.alert_every * 5 then restart_alert() end
	end
	if i % 100 == 0 then sample() end
	if now_s() - st.clock0 >= S.minutes * 60 then finish(nil) end
end

local function begin()
	st.live = true
	st.clock0 = now_s()
	st.wall0 = os.time()
	st.lastT = 0
	st.lag0 = obs.obs_get_lagged_frames()
	st.total0 = obs.obs_get_total_frames()
	st.file = io.open(S.samples, "w")
	if not st.file then problem("the sample file could not be written") end
	obs.script_log(obs.LOG_INFO, string.format("[qa] bench W%d started for %.1f min", S.workload, S.minutes))
	obs.timer_add(tick, 100)
end

local function wait_live()
	if obs.obs_frontend_streaming_active() and obs.obs_frontend_recording_active() then
		obs.remove_current_callback()
		begin()
	elseif now_s() - st.startAt > 30 then
		obs.remove_current_callback()
		finish("outputs not running")
	end
end

local function start_outputs()
	obs.remove_current_callback()
	if st.started then return end
	st.started = true
	st.startAt = now_s()
	obs.obs_frontend_recording_start()
	obs.obs_frontend_streaming_start()
	obs.timer_add(wait_live, 100)
end

local function on_event(event)
	if event == obs.OBS_FRONTEND_EVENT_FINISHED_LOADING and not st.started then
		obs.timer_add(start_outputs, 1500)
	end
end

-- In case the script loads after the window has finished loading (the event
-- then never comes): start anyway 15 s after the script loaded.
local function start_late()
	obs.remove_current_callback()
	if st.started then return end
	obs.script_log(obs.LOG_INFO, "[qa] no finished-loading event; starting the outputs now")
	obs.timer_add(start_outputs, 10)
end

function script_description()
	return "Spindle Studio QA: the stock OBS Studio half of the Stage 4 comparison (no network)."
end

function script_load(settings)
	S.workload = obs.obs_data_get_int(settings, "workload")
	S.minutes = obs.obs_data_get_double(settings, "minutes")
	S.alert_every = math.max(8, obs.obs_data_get_int(settings, "alert_every"))
	S.overlay = obs.obs_data_get_string(settings, "overlay")
	S.alert_video = obs.obs_data_get_string(settings, "alert_video")
	S.alert_sound = obs.obs_data_get_string(settings, "alert_sound")
	S.samples = obs.obs_data_get_string(settings, "samples")
	S.done = obs.obs_data_get_string(settings, "done")
	if S.minutes <= 0 or S.samples == "" or S.done == "" then
		obs.script_log(obs.LOG_WARNING, "[qa] bench settings missing; not running")
		return
	end
	obs.obs_frontend_add_event_callback(on_event)
	obs.timer_add(start_late, 15000)
end

function script_unload()
	write_samples()
end
