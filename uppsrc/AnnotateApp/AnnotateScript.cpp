#include "AnnotateApp.h"

NAMESPACE_UPP

// Browser side of the frame page: a canvas over the frame's raw pixels with the regions drawn on top.
// Tools follow ConvNetp AnnotateView: Select (move, resize by the corner handles, move polygon vertices),
// BBox (drag), Polygon (click points, Enter or double click closes, Esc cancels) and Delete.
// Layers can be shown or hidden here; a seat number in a label or slot group picks the seat colour.
const char *AnnotateScript()
{
	return R"JS((function(){
'use strict';
var AN = window.AN;
AN.base = String(AN.base).replace(/\/+$/, '') + '/';
function $(id){ return document.getElementById(id); }
function esc(s){ return String(s === null || s === undefined ? '' : s).replace(/[&<>"']/g, function(c){ return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]; }); }
var SEAT = ['#487ae8','#42b0c9','#3cb67d','#78b44e','#bc983c','#d0763e','#c65a76','#9660c8'];
var LAYER = { board:'#e8c040', players:'#487ae8', pots:'#3cb67d', buttons:'#c65a76' };
var HANDLE = 6, MIN_SIZE = 3;

var S = { tool:'select', frame:null, wc:null, image:null, layers:[], regions:[], sel:null, deleted:[],
          W:0, H:0, scale:1, bitmap:null, draw:null, drag:null, poly:null, active:'', counter:0 };
window.AN_STATE = S;
S.ready = false;
var cv = $('an-canvas'), ctx = cv.getContext('2d');

function status(t){ $('an-status').textContent = t; }
function msg(t){ $('an-msg').textContent = t || ''; }

async function api(path, method, body, query){
	var opts = { method: method || 'GET', credentials: 'same-origin', headers: { 'X-WF-CSRF': AN.csrf } };
	if(body !== undefined){ opts.headers['Content-Type'] = 'application/json'; opts.body = JSON.stringify(body); }
	var r = await fetch(AN.base + path + (query ? '?' + query : ''), opts);
	var j = null;
	try { j = await r.json(); } catch(e) {}
	return { status: r.status, json: j };
}

// ---------------------------------------------------------------- colours
function seatOf(rg){
	var m = /(?:^|[^a-z])(?:seat|s|p|player)[_\- ]?(\d)(?!\d)/i.exec((rg.slot_group || '') + ' ' + (rg.label || ''));
	return m ? parseInt(m[1], 10) : 0;
}
function colorOf(rg){
	var seat = seatOf(rg);
	if(seat > 0) return SEAT[(seat - 1) % SEAT.length];
	var l = S.layers.filter(function(x){ return x.id === rg.layer; })[0];
	var key = (l ? l.id + ' ' + l.name : rg.layer).toLowerCase();
	for(var k in LAYER) if(key.indexOf(k) >= 0) return LAYER[k];
	return '#909090';
}
function rgba(hex, a){
	var n = parseInt(hex.slice(1), 16);
	return 'rgba(' + (n >> 16) + ',' + ((n >> 8) & 255) + ',' + (n & 255) + ',' + a + ')';
}

S.colorOf = function(g){ return colorOf(g); };

// ---------------------------------------------------------------- image
function decodeRaw(bytes, w, h, type){
	var bpp = type === 'application/x-raw-rgb8' ? 3 : type === 'application/x-raw-gray8' ? 1 : 0;
	if(!bpp || bytes.length !== w * h * bpp) return null;
	var c = document.createElement('canvas');
	c.width = w; c.height = h;
	var cx = c.getContext('2d'), img = cx.createImageData(w, h), d = img.data;
	for(var i = 0, n = w * h; i < n; i++){
		if(bpp === 1){ d[i*4] = d[i*4+1] = d[i*4+2] = bytes[i]; }
		else { d[i*4] = bytes[i*3]; d[i*4+1] = bytes[i*3+1]; d[i*4+2] = bytes[i*3+2]; }
		d[i*4+3] = 255;
	}
	cx.putImageData(img, 0, 0);
	return c;
}

async function load(){
	var r = await api('api/frames/detail/' + encodeURIComponent(AN.frame));
	if(r.status !== 200 || !r.json || !r.json.ok){ msg('cannot load frame: ' + (r.json && r.json.error || r.status)); status('error'); return; }
	var j = r.json;
	S.frame = j.frame; S.wc = j.window_class; S.image = j.image;
	S.layers = j.frame.layers.map(function(l){ return { id:l.id, name:l.name, visible:true, savedVisible:l.visible }; });
	S.active = S.layers.length ? S.layers[0].id : '';
	S.regions = j.regions.map(function(g){ return normRegion(g, false); });
	S.W = j.image.width; S.H = j.image.height;
	S.bitmap = null;
	S.imageStatus = 'none';
	if(j.image.blob){
		var br = await fetch(AN.base + 'blobs/' + encodeURIComponent(j.image.blob), { credentials:'same-origin' });
		if(br.ok){
			var bytes = new Uint8Array(await br.arrayBuffer());
			S.bitmap = decodeRaw(bytes, S.W, S.H, j.image.content_type);
			S.imageStatus = S.bitmap ? 'loaded' : 'size mismatch';
		} else S.imageStatus = 'blob ' + br.status;
	}
	buildLayerUi();
	fit();
	render(); renderList(); renderEdit();
	S.ready = true;
	status(S.imageStatus === 'loaded' ? 'image ' + S.W + 'x' + S.H + ' - ' + S.regions.length + ' regions' : 'no image (' + S.imageStatus + ') - ' + S.regions.length + ' regions');
}

function normRegion(g, isNew){
	return { id:g.id, layer:g.layer, rect:{ x:g.rect.x, y:g.rect.y, w:g.rect.w, h:g.rect.h },
	         polygon:(g.polygon || []).map(function(p){ return { x:p.x, y:p.y }; }),
	         label:g.label || '', slot_group:g.slot_group || '', text_hint:g.text_hint || '',
	         revision:g.revision || '', isNew:isNew, dirty:isNew };
}

// ---------------------------------------------------------------- view
function fit(){
	var z = $('an-zoom').value;
	var stage = cv.parentNode;
	var s = z === 'fit' ? Math.min(1, (stage.clientWidth - 2) / Math.max(1, S.W)) : parseFloat(z);
	S.scale = s > 0 ? s : 1;
	cv.width = Math.max(1, Math.round(S.W * S.scale));
	cv.height = Math.max(1, Math.round(S.H * S.scale));
}
function layerVisible(id){ var l = S.layers.filter(function(x){ return x.id === id; })[0]; return !l || l.visible; }
function pt(e){
	var b = cv.getBoundingClientRect();
	var x = (e.clientX - b.left) * (cv.width / b.width) / S.scale;
	var y = (e.clientY - b.top) * (cv.height / b.height) / S.scale;
	return { x: Math.max(0, Math.min(S.W, Math.round(x))), y: Math.max(0, Math.min(S.H, Math.round(y))) };
}
function rectNorm(a, b){
	var x = Math.min(a.x, b.x), y = Math.min(a.y, b.y);
	return { x:x, y:y, w:Math.abs(a.x - b.x), h:Math.abs(a.y - b.y) };
}
function bboxOf(poly){
	var x0 = 1e9, y0 = 1e9, x1 = -1, y1 = -1;
	poly.forEach(function(p){ x0 = Math.min(x0, p.x); y0 = Math.min(y0, p.y); x1 = Math.max(x1, p.x); y1 = Math.max(y1, p.y); });
	return { x:x0, y:y0, w:x1 - x0, h:y1 - y0 };
}
function inPoly(p, poly){
	var c = false;
	for(var i = 0, j = poly.length - 1; i < poly.length; j = i++){
		if(((poly[i].y > p.y) !== (poly[j].y > p.y)) && (p.x < (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)) c = !c;
	}
	return c;
}
function hit(p, rg){
	if(rg.polygon.length >= 3) return inPoly(p, rg.polygon);
	var r = rg.rect;
	return p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h;
}
function topAt(p){
	for(var i = S.regions.length - 1; i >= 0; i--){
		var g = S.regions[i];
		if(layerVisible(g.layer) && hit(p, g)) return g;
	}
	return null;
}
function handles(rg){
	var r = rg.rect;
	return [ { n:'nw', x:r.x, y:r.y }, { n:'ne', x:r.x + r.w, y:r.y }, { n:'sw', x:r.x, y:r.y + r.h }, { n:'se', x:r.x + r.w, y:r.y + r.h } ];
}
function handleAt(p, rg){
	if(rg.polygon.length >= 3){
		for(var i = 0; i < rg.polygon.length; i++)
			if(Math.abs(rg.polygon[i].x - p.x) <= HANDLE / S.scale && Math.abs(rg.polygon[i].y - p.y) <= HANDLE / S.scale) return { v:i };
		return null;
	}
	var hs = handles(rg);
	for(var k = 0; k < hs.length; k++)
		if(Math.abs(hs[k].x - p.x) <= HANDLE / S.scale && Math.abs(hs[k].y - p.y) <= HANDLE / S.scale) return { n:hs[k].n };
	return null;
}

function render(){
	ctx.setTransform(1, 0, 0, 1, 0, 0);
	ctx.clearRect(0, 0, cv.width, cv.height);
	ctx.fillStyle = '#333'; ctx.fillRect(0, 0, cv.width, cv.height);
	ctx.setTransform(S.scale, 0, 0, S.scale, 0, 0);
	if(S.bitmap) ctx.drawImage(S.bitmap, 0, 0);
	var lw = 2 / S.scale;
	S.regions.forEach(function(g){
		if(!layerVisible(g.layer)) return;
		var c = colorOf(g), isSel = g === S.sel;
		ctx.lineWidth = isSel ? lw * 1.8 : lw;
		ctx.strokeStyle = isSel ? '#ffffff' : c;
		ctx.fillStyle = rgba(c, isSel ? 0.35 : 0.22);
		if(g.polygon.length >= 3){
			ctx.beginPath();
			g.polygon.forEach(function(p, i){ if(i) ctx.lineTo(p.x, p.y); else ctx.moveTo(p.x, p.y); });
			ctx.closePath(); ctx.fill(); ctx.stroke();
		} else {
			ctx.fillRect(g.rect.x, g.rect.y, g.rect.w, g.rect.h);
			ctx.strokeRect(g.rect.x, g.rect.y, g.rect.w, g.rect.h);
		}
		var fs = Math.max(10, 11 / S.scale);
		ctx.font = fs + 'px sans-serif';
		var text = g.label + (g.slot_group ? ' [' + g.slot_group + ']' : '');
		var tw = ctx.measureText(text).width;
		ctx.fillStyle = rgba(c, 0.85);
		ctx.fillRect(g.rect.x, g.rect.y - fs - 2 / S.scale, tw + 4 / S.scale, fs + 2 / S.scale);
		ctx.fillStyle = '#000';
		ctx.fillText(text, g.rect.x + 2 / S.scale, g.rect.y - 3 / S.scale);
		if(isSel){
			ctx.fillStyle = '#fff'; ctx.strokeStyle = '#000'; ctx.lineWidth = lw / 2;
			var pts = g.polygon.length >= 3 ? g.polygon : handles(g);
			pts.forEach(function(p){ var hs = HANDLE / S.scale; ctx.fillRect(p.x - hs/2, p.y - hs/2, hs, hs); ctx.strokeRect(p.x - hs/2, p.y - hs/2, hs, hs); });
		}
	});
	if(S.draw){
		var r = rectNorm(S.draw.a, S.draw.b);
		ctx.strokeStyle = '#ffff00'; ctx.lineWidth = lw; ctx.setLineDash([6 / S.scale, 4 / S.scale]);
		ctx.strokeRect(r.x, r.y, r.w, r.h); ctx.setLineDash([]);
	}
	if(S.poly){
		ctx.strokeStyle = '#ffff00'; ctx.lineWidth = lw; ctx.beginPath();
		S.poly.pts.forEach(function(p, i){ if(i) ctx.lineTo(p.x, p.y); else ctx.moveTo(p.x, p.y); });
		if(S.poly.cur) ctx.lineTo(S.poly.cur.x, S.poly.cur.y);
		ctx.stroke();
		S.poly.pts.forEach(function(p){ ctx.fillStyle = '#ffff00'; ctx.fillRect(p.x - 2 / S.scale, p.y - 2 / S.scale, 4 / S.scale, 4 / S.scale); });
	}
}

// ---------------------------------------------------------------- model edits
function newId(){
	S.counter++;
	return 'r' + Date.now().toString(36) + S.counter;
}
function addRegion(rect, polygon){
	var layer = $('an-active').value || S.active;
	var g = normRegion({ id:newId(), layer:layer, rect:rect, polygon:polygon || [], label:'region' + (S.regions.length + 1), slot_group:'', text_hint:'' }, true);
	S.regions.push(g);
	S.sel = g;
	renderList(); renderEdit(); render();
	return g;
}
function removeRegion(g){
	var i = S.regions.indexOf(g);
	if(i < 0) return;
	S.regions.splice(i, 1);
	if(!g.isNew) S.deleted.push({ id:g.id, revision:g.revision });
	if(S.sel === g) S.sel = null;
	renderList(); renderEdit(); render();
}
function clampRect(r){
	r.x = Math.max(0, Math.min(S.W - r.w, r.x));
	r.y = Math.max(0, Math.min(S.H - r.h, r.y));
}

// ---------------------------------------------------------------- mouse
function setTool(t){
	S.tool = t; S.draw = null; S.poly = null; S.drag = null;
	Array.prototype.forEach.call(document.querySelectorAll('#an-bar button[data-tool]'), function(b){ b.classList.toggle('on', b.getAttribute('data-tool') === t); });
	cv.style.cursor = t === 'select' ? 'default' : 'crosshair';
	if(t === 'delete' && S.sel){ removeRegion(S.sel); }
	render();
}
function finishPoly(){
	var P = S.poly;
	S.poly = null;
	if(!P || P.pts.length < 3){ render(); return; }
	var pts = P.pts.slice();
	var b = bboxOf(pts);
	if(b.w < 1 || b.h < 1){ render(); return; }
	addRegion(b, pts);
}

cv.addEventListener('mousedown', function(e){
	if(e.button !== 0) return;
	cv.focus();
	var p = pt(e);
	if(S.tool === 'bbox'){ S.draw = { a:p, b:p }; }
	else if(S.tool === 'polygon'){
		if(!S.poly) S.poly = { pts:[], cur:null };
		var last = S.poly.pts[S.poly.pts.length - 1];
		if(!last || last.x !== p.x || last.y !== p.y) S.poly.pts.push(p);
	}
	else if(S.tool === 'delete'){
		var g = topAt(p);
		if(g) removeRegion(g);
	}
	else {
		var h = S.sel && handleAt(p, S.sel);
		if(h){ S.drag = { g:S.sel, mode:'handle', h:h, start:p, orig:JSON.parse(JSON.stringify({ rect:S.sel.rect, polygon:S.sel.polygon })) }; }
		else {
			var t = topAt(p);
			S.sel = t;
			if(t) S.drag = { g:t, mode:'move', start:p, orig:JSON.parse(JSON.stringify({ rect:t.rect, polygon:t.polygon })) };
			renderList(); renderEdit();
		}
	}
	render();
});
cv.addEventListener('mousemove', function(e){
	var p = pt(e);
	if(S.draw){ S.draw.b = p; }
	else if(S.poly){ S.poly.cur = p; }
	else if(S.drag){
		var d = S.drag, g = d.g, dx = p.x - d.start.x, dy = p.y - d.start.y;
		if(d.mode === 'move'){
			var r = { x:d.orig.rect.x, y:d.orig.rect.y, w:d.orig.rect.w, h:d.orig.rect.h };
			r.x += dx; r.y += dy; clampRect(r);
			var ax = r.x - d.orig.rect.x, ay = r.y - d.orig.rect.y;
			g.rect = r;
			if(g.polygon.length) g.polygon = d.orig.polygon.map(function(q){ return { x:q.x + ax, y:q.y + ay }; });
		} else if(d.h.v !== undefined){
			g.polygon = d.orig.polygon.map(function(q){ return { x:q.x, y:q.y }; });
			g.polygon[d.h.v] = { x:p.x, y:p.y };
			g.rect = bboxOf(g.polygon);
		} else {
			var o = d.orig.rect, n = d.h.n;
			var x0 = o.x, y0 = o.y, x1 = o.x + o.w, y1 = o.y + o.h;
			if(n.indexOf('w') >= 0) x0 = Math.min(p.x, x1 - MIN_SIZE);
			if(n.indexOf('e') >= 0) x1 = Math.max(p.x, x0 + MIN_SIZE);
			if(n.indexOf('n') >= 0) y0 = Math.min(p.y, y1 - MIN_SIZE);
			if(n.indexOf('s') >= 0) y1 = Math.max(p.y, y0 + MIN_SIZE);
			g.rect = { x:x0, y:y0, w:x1 - x0, h:y1 - y0 };
		}
		g.dirty = true;
		renderEdit();
	} else return;
	render();
});
window.addEventListener('mouseup', function(){
	if(S.draw){
		var r = rectNorm(S.draw.a, S.draw.b);
		S.draw = null;
		if(r.w >= MIN_SIZE && r.h >= MIN_SIZE) addRegion(r);
		else render();
	}
	if(S.drag){ S.drag = null; renderList(); render(); }
});
cv.addEventListener('dblclick', function(){ if(S.tool === 'polygon' && S.poly){ S.poly.pts.pop(); finishPoly(); } });
cv.addEventListener('keydown', onKey);
document.addEventListener('keydown', function(e){
	if(/INPUT|SELECT|TEXTAREA/.test((e.target.tagName || ''))) return;
	onKey(e);
});
function onKey(e){
	var k = e.key;
	if(k === 'v' || k === 'V') setTool('select');
	else if(k === 'b' || k === 'B') setTool('bbox');
	else if(k === 'p' || k === 'P') setTool('polygon');
	else if(k === 'd' || k === 'D' || k === 'Delete' || k === 'Backspace'){ if(S.sel) removeRegion(S.sel); else if(k === 'd' || k === 'D') setTool('delete'); e.preventDefault(); }
	else if(k === 'Enter'){ if(S.poly) finishPoly(); }
	else if(k === 'Escape'){ S.poly = null; S.draw = null; S.drag = null; render(); }
}

// ---------------------------------------------------------------- side panel
function buildLayerUi(){
	var h = '';
	S.layers.forEach(function(l){
		h += '<label><input type="checkbox" class="an-lv" data-id="' + esc(l.id) + '" checked> ' + esc(l.name) + ' <span class="an-muted">(' + esc(l.id) + ')</span></label>';
	});
	$('an-layers').innerHTML = h || '<span class="an-muted">no layers</span>';
	Array.prototype.forEach.call(document.querySelectorAll('.an-lv'), function(cb){
		cb.addEventListener('change', function(){
			S.layers.forEach(function(l){ if(l.id === cb.getAttribute('data-id')) l.visible = cb.checked; });
			if(S.sel && !layerVisible(S.sel.layer)) S.sel = null;
			render(); renderList(); renderEdit();
		});
	});
	$('an-active').innerHTML = S.layers.map(function(l){ return '<option value="' + esc(l.id) + '">' + esc(l.name) + '</option>'; }).join('');
}
function renderList(){
	var ul = $('an-list'), h = '';
	S.regions.forEach(function(g, i){
		if(!layerVisible(g.layer)) return;
		h += '<li data-i="' + i + '" class="' + (g === S.sel ? 'sel' : '') + '"><span style="color:' + colorOf(g) + '">&#9632;</span> ' + esc(g.label) + (g.dirty ? ' *' : '') + '</li>';
	});
	ul.innerHTML = h || '<li class="an-muted">none</li>';
	Array.prototype.forEach.call(ul.querySelectorAll('li[data-i]'), function(li){
		li.addEventListener('click', function(){ S.sel = S.regions[parseInt(li.getAttribute('data-i'), 10)]; renderList(); renderEdit(); render(); });
	});
}
function renderEdit(){
	var g = S.sel, el = $('an-edit');
	if(!g){ el.innerHTML = 'Select a region to edit it.'; el.className = 'an-muted'; return; }
	el.className = '';
	if(el.getAttribute('data-id') === g.id && el.querySelector('#an-f-label')){
		$('an-f-geo').textContent = g.rect.x + ',' + g.rect.y + ' ' + g.rect.w + 'x' + g.rect.h;
		return;
	}
	el.setAttribute('data-id', g.id);
	var lay = S.layers.map(function(l){ return '<option value="' + esc(l.id) + '"' + (l.id === g.layer ? ' selected' : '') + '>' + esc(l.name) + '</option>'; }).join('');
	el.innerHTML = '<label>Label <input type="text" id="an-f-label" maxlength="200"></label>' +
		'<label>Slot group <input type="text" id="an-f-group"></label>' +
		'<label>Text hint <input type="text" id="an-f-hint"></label>' +
		'<label>Layer <select id="an-f-layer">' + lay + '</select></label>' +
		'<div>Geometry: <span id="an-f-geo"></span>' + (g.polygon.length ? ' (polygon, ' + g.polygon.length + ' pts)' : '') + '</div>' +
		'<button id="an-f-del">Delete region</button>';
	$('an-f-label').value = g.label; $('an-f-group').value = g.slot_group; $('an-f-hint').value = g.text_hint;
	$('an-f-geo').textContent = g.rect.x + ',' + g.rect.y + ' ' + g.rect.w + 'x' + g.rect.h;
	function bind(id, field){ $(id).addEventListener('input', function(){ g[field] = $(id).value; g.dirty = true; renderList(); render(); }); }
	bind('an-f-label', 'label'); bind('an-f-group', 'slot_group'); bind('an-f-hint', 'text_hint');
	$('an-f-layer').addEventListener('change', function(){ g.layer = $('an-f-layer').value; g.dirty = true; renderList(); render(); });
	$('an-f-del').addEventListener('click', function(){ removeRegion(g); });
}

// ---------------------------------------------------------------- save / export
async function save(){
	msg('');
	var errors = [], saved = 0;
	for(var i = 0; i < S.deleted.length; i++){
		var d = S.deleted[i];
		var r = await api('api/regions/delete', 'POST', { id:d.id }, 'revision=' + encodeURIComponent(d.revision));
		if(r.status === 200) { saved++; S.deleted.splice(i, 1); i--; }
		else errors.push('delete ' + d.id + ': ' + (r.json && r.json.error || r.status));
	}
	for(var k = 0; k < S.regions.length; k++){
		var g = S.regions[k];
		if(!g.dirty) continue;
		var body = { id:g.id, frame:AN.frame, layer:g.layer, rect:g.rect, polygon:g.polygon, label:g.label, slot_group:g.slot_group, text_hint:g.text_hint };
		var res = await api('api/regions', 'POST', body, g.revision ? 'revision=' + encodeURIComponent(g.revision) : '');
		if(res.status === 201 && res.json && res.json.ok){ g.revision = res.json.revision; g.isNew = false; g.dirty = false; saved++; }
		else errors.push(g.label + ': ' + (res.json && res.json.error || res.status));
	}
	renderList(); render();
	status(errors.length ? 'saved ' + saved + ', ' + errors.length + ' failed' : 'saved ' + saved + ' change(s)');
	msg(errors.join('\n'));
	S.lastSave = { saved:saved, errors:errors };
}
async function exportCrops(){
	msg('');
	var r = await api('api/frames/export/' + encodeURIComponent(AN.frame), 'POST', {});
	var pre = $('an-manifest');
	if(r.status === 200 && r.json){
		pre.textContent = JSON.stringify(r.json, null, 1); pre.style.display = 'block';
		status('exported ' + (r.json.crops || []).length + ' crops');
	} else { msg('export: ' + (r.json && r.json.error || r.status)); }
}

Array.prototype.forEach.call(document.querySelectorAll('#an-bar button[data-tool]'), function(b){
	b.addEventListener('click', function(){ setTool(b.getAttribute('data-tool')); });
});
$('an-save').addEventListener('click', save);
$('an-export').addEventListener('click', exportCrops);
$('an-zoom').addEventListener('change', function(){ fit(); render(); });
window.addEventListener('resize', function(){ if($('an-zoom').value === 'fit'){ fit(); render(); } });
load().catch(function(e){ msg(String(e)); status('error'); });
})();)JS";
}

END_UPP_NAMESPACE
