#include "VideoFeedApp.h"

NAMESPACE_UPP

// Browser side of the VideoFeed page: player modes (canvas / MJPEG / HLS), channel selection, playback
// control (speed presets, pause, step) and the statistics panel fed by /api/stats.
const char *VideoFeedScript()
{
	return R"JS((function(){
'use strict';
var VF = window.VF;
VF.base = String(VF.base).replace(/\/+$/, '') + '/';
function $(id){ return document.getElementById(id); }
var st = {};
var mode = 'canvas';
try { mode = localStorage.getItem('vf.mode') || 'canvas'; } catch(e) {}
var fpsCount = 0, clientFps = 0, rtt = 0, canvasRunning = false, canvasGen = 0, hlsObj = null, lastUptime = -1, playerKey = '';
var statsText = {};
var switching = false;

function msg(t, err){ var m = $('vf-msg'); m.textContent = t || ''; m.style.color = err ? '#e55' : ''; }
function badge(t){ $('vf-status').textContent = t; }

async function api(path, body){
	var opts = { credentials: 'same-origin', headers: { 'X-WF-CSRF': VF.csrf, 'Content-Type': 'application/json' } };
	if(body !== undefined){ opts.method = 'POST'; opts.body = JSON.stringify(body); }
	var r = await fetch(VF.base + path, opts);
	var j = null;
	try { j = await r.json(); } catch(e) {}
	if(j === null) throw new Error('HTTP ' + r.status);
	if(j.ok === false) throw new Error(j.error || ('HTTP ' + r.status));
	return j;
}

function streamBase(){
	return location.protocol + '//' + location.hostname + ':' + st.http_port + '/' + st.app + '/' + st.stream;
}
function tq(){ return 't=' + encodeURIComponent(st.token || ''); }

function stopPlayer(){
	canvasRunning = false;
	if(hlsObj){ try { hlsObj.destroy(); } catch(e) {} hlsObj = null; }
	$('vf-stage').innerHTML = '';
}

function startCanvas(){
	var stage = $('vf-stage');
	var c = document.createElement('canvas');
	c.width = 640; c.height = 360;
	stage.appendChild(c);
	var ctx = c.getContext('2d');
	canvasRunning = true;
	var gen = ++canvasGen;      // a restarted player must not resurrect the loop of the previous one
	var n = 0;
	(function tick(){
		if(!canvasRunning || gen !== canvasGen) return;
		var t0 = performance.now();
		var img = new Image();
		img.crossOrigin = 'anonymous';
		img.onload = function(){
			if(!canvasRunning || gen !== canvasGen) return;
			if(c.width !== img.naturalWidth || c.height !== img.naturalHeight){ c.width = img.naturalWidth; c.height = img.naturalHeight; }
			ctx.drawImage(img, 0, 0);
			fpsCount++;
			rtt = performance.now() - t0;
			setTimeout(tick, Math.max(0, 40 - rtt));
		};
		img.onerror = function(){ if(canvasRunning && gen === canvasGen) setTimeout(tick, 500); };
		img.src = streamBase() + '.jpg?' + tq() + '&r=' + (n++);
	})();
}

function startMjpeg(){
	var img = document.createElement('img');
	img.crossOrigin = 'anonymous';
	img.alt = 'MJPEG stream';
	img.src = streamBase() + '.mjpeg?' + tq();
	$('vf-stage').appendChild(img);
}

function loadHlsJs(){
	return new Promise(function(res, rej){
		if(window.Hls){ res(); return; }
		var s = document.createElement('script');
		s.src = 'https://cdn.jsdelivr.net/npm/hls.js@1.5.8/dist/hls.min.js';
		s.onload = function(){ res(); };
		s.onerror = function(){ rej(new Error('hls.js could not be loaded')); };
		document.head.appendChild(s);
	});
}

async function startHls(){
	var v = document.createElement('video');
	v.muted = true; v.autoplay = true; v.controls = true; v.playsInline = true;
	$('vf-stage').appendChild(v);
	var url = streamBase() + '/index.m3u8?' + tq();
	if(v.canPlayType('application/vnd.apple.mpegurl')){
		v.src = url;
		return;
	}
	try {
		await loadHlsJs();
		if(!window.Hls || !window.Hls.isSupported()) throw new Error('this browser has no HLS support');
		hlsObj = new window.Hls({ lowLatencyMode: true, liveSyncDurationCount: 2 });
		hlsObj.loadSource(url);
		hlsObj.attachMedia(v);
		hlsObj.on(window.Hls.Events.MANIFEST_PARSED, function(){ v.play().catch(function(){}); });
	} catch(e) {
		msg('HLS playback unavailable here (' + e.message + '). Use the Canvas or MJPEG view.', true);
	}
}

function startPlayer(){
	stopPlayer();
	if(!st.running || !st.ready || !st.token) return;
	msg('');
	if(mode === 'mjpeg') startMjpeg();
	else if(mode === 'hls') startHls();
	else startCanvas();
	playerKey = [st.channel, st.arg, mode].join('|');
}

function setMode(m){
	mode = m;
	try { localStorage.setItem('vf.mode', m); } catch(e) {}
	var bs = document.querySelectorAll('#vf-modes button');
	for(var i = 0; i < bs.length; i++) bs[i].classList.toggle('on', bs[i].getAttribute('data-mode') === m);
	startPlayer();
}

function renderControls(){
	var speed = st.speed === undefined ? 1 : Number(st.speed);
	var sb = document.querySelectorAll('#vf-speed button[data-speed]');
	for(var i = 0; i < sb.length; i++) sb[i].classList.toggle('on', Math.abs(Number(sb[i].getAttribute('data-speed')) - speed) < 0.001);
	$('vf-pause').textContent = st.paused ? 'Resume' : 'Pause';
	$('vf-pause').classList.toggle('on', !!st.paused);
	var running = !!st.running;
	var dis = !running;
	var all = document.querySelectorAll('#vf-speed button');
	for(var j = 0; j < all.length; j++) all[j].disabled = dis;
	var admin = !!st.is_admin;
	$('vf-channel').disabled = !admin;
	$('vf-apply').disabled = !admin;
	$('vf-stop').disabled = !admin || !running;
	badge(!st.available ? 'VideoServer missing' : !running ? 'stopped' : !st.ready ? 'starting' : st.paused ? 'paused' : 'live');
}

function renderChannel(){
	var sel = $('vf-channel');
	if(!sel.options.length){
		(st.channels || []).forEach(function(c){
			var o = document.createElement('option'); o.value = c.id; o.textContent = c.title; sel.appendChild(o);
		});
		sel.onchange = renderArg;
	}
	if(!sel.getAttribute('data-touched') && st.channel) sel.value = st.channel;
	renderArg();
}

function renderArg(){
	var row = $('vf-arg-row');
	var ch = $('vf-channel').value;
	var cur = $('vf-arg') ? $('vf-arg').value : (st.arg || '');
	row.innerHTML = '';
	var el = null;
	if(ch === 'live'){
		el = document.createElement('input'); el.type = 'text'; el.size = 36; el.placeholder = 'rtmp://host/app/stream or http(s):// or rtsp://';
		el.value = st.channel === 'live' ? (st.arg || '') : cur;
	}
	else if(ch === 'camera' || ch === 'file'){
		el = document.createElement('select');
		var items = ch === 'camera' ? (st.cameras || []) : (st.files || []);
		items.forEach(function(f){ var o = document.createElement('option'); o.value = f; o.textContent = f; el.appendChild(o); });
		if(!items.length){ var o = document.createElement('option'); o.value = ''; o.textContent = ch === 'camera' ? '(no camera found)' : '(no video files)'; el.appendChild(o); }
		if(st.channel === ch && st.arg) el.value = st.arg.indexOf('/') >= 0 && ch === 'file' ? st.arg.split('/').pop() : st.arg;
	}
	if(el){ el.id = 'vf-arg'; row.appendChild(el); }
	$('vf-channel').setAttribute('data-touched', '1');
}

async function control(cmd, value){
	try {
		var j = await api('api/control', { cmd: cmd, value: value === undefined ? null : value });
		st.speed = j.speed; st.paused = j.paused;
		renderControls();
	} catch(e) { msg(e.message, true); }
}

async function applyChannel(){
	var ch = $('vf-channel').value;
	var arg = $('vf-arg') ? $('vf-arg').value : '';
	msg('Switching channel ...');
	switching = true;
	stopPlayer();
	$('vf-stage').innerHTML = '<span id="vf-wait">Starting the video server ...</span>';
	try {
		await api('api/channel', { channel: ch, arg: arg });
		st.ready = false;
		await refresh(true);
	} catch(e) { msg(e.message, true); await refresh(true); }
}

async function stopServer(){
	switching = true;
	try { await api('api/stop', {}); } catch(e) { msg(e.message, true); }
	await refresh(true);
}

async function refresh(initial){
	try {
		var j = await api('api/state' + (initial === 'noauto' ? '?autostart=0' : ''));
		var restarted = st.running && j.running && st.ready && !j.ready;
		var key = [j.channel, j.arg, mode].join('|');
		st = j;
		if(switching && (st.ready || !st.running)) switching = false;
		renderChannel();
		renderControls();
		if(st.running && st.ready && !switching && (key !== playerKey || restarted)) startPlayer();
		if(!st.running){ stopPlayer(); $('vf-stage').innerHTML = '<span id="vf-wait">' + (st.available ? 'Video server is stopped.' : 'VideoServer binary not found.') + '</span>'; if(st.error) msg(st.error, true); }
	} catch(e) { msg(e.message, true); badge('error'); }
}

function row(k, v){ return '<tr><td>' + k + '</td><td>' + v + '</td></tr>'; }
function f1(x){ return (Math.round(Number(x) * 10) / 10).toString(); }

async function pollStats(){
	if(!st.running || !st.ready || switching){ return; }
	try {
		var s = await api('api/stats');
		var r = s.ring || {}, e = s.encode_latency_ms || {}, c = s.clients || {};
		var h = '';
		h += row('Ring push rate', f1(r.push_fps) + ' fps');
		h += row('Ring fill', r.count + ' / ' + r.capacity + ' frames');
		h += row('Newest frame age', r.latest_age_ms + ' ms');
		h += row('Ring read latency', 'avg ' + f1(r.avg_read_latency_ms) + ' / max ' + r.max_read_latency_ms + ' ms');
		h += row('Dropped (evicted)', r.evicted + ' (unread ' + r.evicted_unread + ')');
		h += row('Encoder latency', 'avg ' + f1(e.avg) + ' / last ' + e.last + ' / max ' + e.max + ' ms');
		h += row('Frames fed / skipped', s.frames_fed + ' / ' + s.frames_skipped_ring);
		h += row('Viewers', 'rtmp ' + c.rtmp + ', flv ' + c.http_flv + ', mjpeg ' + c.mjpeg);
		h += row('Slow-client resyncs', s.slow_resyncs + ' (disconnects ' + s.slow_disconnects + ')');
		clientFps = fpsCount; fpsCount = 0;
		if(mode === 'canvas') h += row('Browser canvas', clientFps + ' fps, request ' + f1(rtt) + ' ms');
		var v = document.querySelector('#vf-stage video');
		if(v && v.getVideoPlaybackQuality){
			var q = v.getVideoPlaybackQuality();
			h += row('Browser video', q.totalVideoFrames + ' frames, ' + q.droppedVideoFrames + ' dropped');
		}
		h += row('Speed / state', (st.speed === undefined ? 1 : st.speed) + 'x' + (st.paused ? ', paused' : ''));
		$('vf-stats').innerHTML = h;
		if(lastUptime >= 0 && s.uptime_ms < lastUptime){ st.ready = true; startPlayer(); }
		lastUptime = s.uptime_ms;
	} catch(e) { /* the server may be restarting */ }
}

function wire(){
	var mb = document.querySelectorAll('#vf-modes button');
	for(var i = 0; i < mb.length; i++) mb[i].onclick = (function(b){ return function(){ setMode(b.getAttribute('data-mode')); }; })(mb[i]);
	var sb = document.querySelectorAll('#vf-speed button[data-speed]');
	for(var j = 0; j < sb.length; j++) sb[j].onclick = (function(b){ return function(){ control('speed', b.getAttribute('data-speed')); }; })(sb[j]);
	$('vf-pause').onclick = function(){ control(st.paused ? 'resume' : 'pause'); };
	$('vf-step').onclick = function(){ control('step', 1); };
	$('vf-apply').onclick = applyChannel;
	$('vf-stop').onclick = stopServer;
}

wire();
setMode(mode);
refresh(true);
setInterval(function(){ refresh(false); }, 2500);
setInterval(pollStats, 1000);
setInterval(async function(){ try { var j = await api('api/token'); st.token = j.token; } catch(e) {} }, 20 * 60 * 1000);
})();
)JS";
}

END_UPP_NAMESPACE
