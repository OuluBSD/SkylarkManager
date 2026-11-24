#include "GuiParserApp.h"

NAMESPACE_UPP

// Browser side of the GuiParser page: the live video of the VideoFeed live port (MJPEG, signed token), a canvas
// over it that draws the detected table windows, the window list, the detector tuning and the metrics.
// The overlay canvas is sized in source pixels, so a box is drawn with the coordinates the detector reports.
const char *GuiParserScript()
{
	return R"JS((function(){
'use strict';
var GP = window.GP;
GP.base = String(GP.base).replace(/\/+$/, '') + '/';
function $(id){ return document.getElementById(id); }
function esc(s){ return String(s === null || s === undefined ? '' : s).replace(/[&<>"']/g, function(c){ return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]; }); }
var S = { state:null, windows:[], metrics:{}, params:null, streamSrc:'', polls:0, drawn:0, ready:false };
window.GP_STATE = S;
var img = $('gp-video'), cv = $('gp-overlay'), ctx = cv.getContext('2d');

async function api(path, method, body){
	var opts = { method: method || 'GET', credentials:'same-origin', headers:{ 'X-WF-CSRF': GP.csrf } };
	if(body !== undefined){ opts.headers['Content-Type'] = 'application/json'; opts.body = JSON.stringify(body); }
	var r = await fetch(GP.base + path, opts), j = null;
	try { j = await r.json(); } catch(e) {}
	return { status:r.status, json:j };
}

function label(w){
	var cls = w.window_class ? w.window_class : (w.w + 'x' + w.h + ' ' + (w.ratio || '') + ' unclassified');
	return '[' + w.name + ': ' + cls + ' at (' + w.x + ', ' + w.y + ')]';
}

function draw(){
	var m = S.metrics || {};
	var fw = m.frame_w || img.naturalWidth || 0, fh = m.frame_h || img.naturalHeight || 0;
	if(!fw || !fh){ ctx.clearRect(0, 0, cv.width, cv.height); return; }
	if(cv.width !== fw || cv.height !== fh){ cv.width = fw; cv.height = fh; }
	ctx.clearRect(0, 0, fw, fh);
	var shown = cv.getBoundingClientRect().width || fw;
	var k = fw / shown;            // source pixels per screen pixel
	ctx.lineWidth = Math.max(2, 3 * k);
	ctx.font = 'bold ' + Math.round(13 * k) + 'px monospace';
	ctx.textBaseline = 'top';
	S.windows.forEach(function(w){
		ctx.strokeStyle = '#2ecc40';
		ctx.strokeRect(w.x, w.y, w.w, w.h);
		var t = label(w), tw = ctx.measureText(t).width + 8 * k, th = 18 * k;
		var ty = w.y - th >= 0 ? w.y - th : w.y;
		var tx = Math.max(0, Math.min(w.x, fw - tw));
		ctx.fillStyle = 'rgba(0,0,0,.75)';
		ctx.fillRect(tx, ty, tw, th);
		ctx.fillStyle = '#2ecc40';
		ctx.fillText(t, tx + 4 * k, ty + 2 * k);
	});
	S.drawn++;
}

function renderPanel(){
	var ws = S.windows;
	$('gp-count').textContent = ws.length;
	$('gp-list').innerHTML = ws.map(function(w){
		return '<li data-id="' + w.id + '"><b>' + esc(w.name) + '</b> ' + esc(w.window_class || 'unclassified') + '<br>x=' + w.x + ' y=' + w.y + ' ' + w.w + 'x' + w.h + ' ' + esc(w.ratio) + '</li>';
	}).join('') || '<li style="opacity:.6">no table windows</li>';
	var m = S.metrics || {};
	function row(a, b){ return '<tr><td>' + a + '</td><td>' + b + '</td></tr>'; }
	$('gp-metrics').innerHTML = row('FPS', (m.fps || 0).toFixed(1)) + row('Detection delay', (m.detect_ms || 0).toFixed(1) + ' ms') +
		row('Frame age', Math.round(m.age_ms || 0) + ' ms') + row('Active tables', m.tables || 0) +
		row('Source', esc(m.source || '-')) + row('Frame', m.frame_w ? m.frame_w + 'x' + m.frame_h : '-') + row('Frames', m.frames || 0) +
		(m.error ? row('Status', '<span class="gp-err">' + esc(m.error) + '</span>') : '');
}

// ---- tuning sliders ----
var timer = null;
function sliderValue(name){
	var v = parseFloat($('gp-' + name).value);
	return name === 'min_area' ? Math.round(v * 1000) : v;
}
function showValue(name){ $('gp-v-' + name).textContent = $('gp-' + name).value + (name === 'min_area' ? ' k' : ''); }
['threshold', 'min_area', 'aspect_tol'].forEach(function(n){
	$('gp-' + n).addEventListener('input', function(){
		showValue(n);
		clearTimeout(timer);
		timer = setTimeout(async function(){
			var b = {}; b[n] = sliderValue(n);
			var r = await api('api/params', 'POST', b);
			if(r.status === 200) S.params = r.json.params; else $('gp-msg').textContent = (r.json && r.json.error) || ('HTTP ' + r.status);
		}, 150);
	});
});
function applyParams(p){
	S.params = p;
	if(document.activeElement && /^gp-(threshold|min_area|aspect_tol)$/.test(document.activeElement.id)) return;
	$('gp-threshold').value = p.threshold; $('gp-min_area').value = Math.round(p.min_area / 1000); $('gp-aspect_tol').value = p.aspect_tol;
	['threshold', 'min_area', 'aspect_tol'].forEach(showValue);
}

// ---- feed ----
function renderFeed(st){
	var box = $('gp-feed');
	var h = '';
	if(st.is_admin){
		h += '<div style="margin:8px 0">Feed: <select id="gp-ch"><option value="poker">poker test pattern</option><option value="file">file</option><option value="camera">camera</option><option value="live">stream URL</option></select> ' +
		     '<span id="gp-arg-box"></span> <button id="gp-start">Start</button> <button id="gp-stop">Stop</button></div>';
	} else if(!st.feed_running){
		h += '<p>No video feed is running. An administrator can start one here or in the VideoFeed app.</p>';
	}
	if(box.getAttribute('data-admin') !== String(!!st.is_admin) + (st.is_admin ? '' : String(st.feed_running))){
		box.innerHTML = h;
		box.setAttribute('data-admin', String(!!st.is_admin) + (st.is_admin ? '' : String(st.feed_running)));
		if(st.is_admin){
			var sel = $('gp-ch');
			function argBox(){
				var v = sel.value, a = $('gp-arg-box');
				if(v === 'file') a.innerHTML = '<select id="gp-arg">' + (S.state.files || []).map(function(f){ return '<option>' + esc(f) + '</option>'; }).join('') + '</select>';
				else if(v === 'camera') a.innerHTML = '<input id="gp-arg" value="/dev/video0" size="12">';
				else if(v === 'live') a.innerHTML = '<input id="gp-arg" placeholder="rtmp://..." size="28">';
				else a.innerHTML = '';
			}
			sel.addEventListener('change', argBox); argBox();
			$('gp-start').addEventListener('click', async function(){
				var arg = $('gp-arg') ? $('gp-arg').value : '';
				var r = await api('api/feed/start', 'POST', { channel:sel.value, arg:arg });
				$('gp-msg').textContent = r.status === 202 ? '' : ((r.json && r.json.error) || ('HTTP ' + r.status));
			});
			$('gp-stop').addEventListener('click', async function(){ await api('api/feed/stop', 'POST', {}); });
		}
	}
}
function setVideo(st){
	var want = '';
	if(st.feed_running && st.token)
		want = location.protocol + '//' + location.hostname + ':' + st.http_port + '/' + st.app + '/' + st.stream + '.mjpeg?t=' + encodeURIComponent(st.token);
	var base = want.replace(/\?t=.*$/, '');
	var cur = S.streamSrc.replace(/\?t=.*$/, '');
	if(want && base !== cur){ S.streamSrc = want; img.src = want; img.style.display = 'block'; $('gp-wait').style.display = 'none'; }
	if(!want && cur){ S.streamSrc = ''; img.removeAttribute('src'); img.style.display = 'none'; $('gp-wait').style.display = 'block'; $('gp-wait').textContent = 'Waiting for a video feed ...'; }
}
img.addEventListener('error', function(){
	if(!S.streamSrc) return;
	var s = S.streamSrc; S.streamSrc = '';
	setTimeout(function(){ S.streamSrc = s; img.src = s + (s.indexOf('&r=') < 0 ? '&r=' + Date.now() : ''); }, 2000);
});

async function pollState(){
	try {
		var r = await api('api/state');
		if(r.status === 200){
			S.state = r.json; applyParams(r.json.params); renderFeed(r.json); setVideo(r.json);
			S.metrics = r.json.metrics; S.windows = r.json.windows; renderPanel();
		} else $('gp-msg').textContent = 'state: HTTP ' + r.status;
	} catch(e) {}
	S.ready = true;
}
async function pollWindows(){
	try {
		var r = await api('api/windows');
		if(r.status === 200){ S.windows = r.json.windows; S.metrics = r.json.metrics; S.polls++; renderPanel(); draw(); }
	} catch(e) {}
	setTimeout(pollWindows, 120);
}
pollState();
setInterval(pollState, 2000);
pollWindows();
window.addEventListener('resize', draw);
})();)JS";
}

END_UPP_NAMESPACE
