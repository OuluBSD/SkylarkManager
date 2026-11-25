#include "ReviewApp.h"

NAMESPACE_UPP

// Browser side of the review grid (crop tiles model): crop tiles with action-class buttons, an exact
// text field, filters, a progress counter and keyboard shortcuts. Decisions are saved at once through
// POST api/items/decide with the revision the tile was loaded with.
//   class button   -> accept (when it is the proposed label) or correct, text = canonical text of the class
//   gain/chance/other -> the exact text is required: the field is focused and the decision saved on Enter/change
//   skip           -> reject (not training material)
//   u              -> uncertain
const char *ReviewScript()
{
	return R"JS((function(){
'use strict';
var RV = window.RV;
RV.base = String(RV.base).replace(/\/+$/, '') + '/';
function $(id){ return document.getElementById(id); }
function esc(s){ return String(s === null || s === undefined ? '' : s).replace(/[&<>"']/g, function(c){ return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]; }); }
var KEYS = { x:'skip', u:'uncertain' };      // the label shortcuts are added from the labels (key field)
var S = { labels:[], items:[], byId:{}, current:null, pending:{}, ready:false, chain:{}, errors:{} };
window.RV_STATE = S;
function msg(t){ $('rv-msg').textContent = t || ''; }

async function api(path, method, form){
	var opts = { method: method || 'GET', credentials:'same-origin', headers:{ 'X-WF-CSRF': RV.csrf } };
	if(form){ opts.headers['Content-Type'] = 'application/x-www-form-urlencoded'; opts.body = new URLSearchParams(form).toString(); }
	var r = await fetch(RV.base + path, opts), j = null;
	try { j = await r.json(); } catch(e) {}
	return { status:r.status, json:j };
}

async function load(){
	var lr = await api('api/labels');
	if(lr.status !== 200){ msg('cannot load labels: ' + lr.status); return; }
	S.labels = lr.json.labels.slice().sort(function(a, b){
		return (a.position || 0) - (b.position || 0) || (a.id < b.id ? -1 : 1);
	});
	KEYS = { x:'skip', u:'uncertain' };
	S.labels.forEach(function(l){ if(l.key && !KEYS[l.key.toLowerCase()]) KEYS[l.key.toLowerCase()] = l.id; });
	var help = S.labels.filter(function(l){ return l.key; }).map(function(l){ return l.key + ' ' + l.id; }).concat(['x skip', 'u uncertain']).join(', ');
	if($('rv-keys')) $('rv-keys').textContent = 'keys: ' + help + '; j/k or arrows move, Enter edits the exact text, Esc leaves the field';
	S.items = [];
	for(var off = 0;; off += 100){
		var r = await api('api/items?limit=100&offset=' + off);
		if(r.status !== 200){ msg('cannot load items: ' + r.status); return; }
		S.items = S.items.concat(r.json.items);
		if(off + 100 >= r.json.total) break;
	}
	S.byId = {};
	S.items.forEach(function(it, i){ it.n = i + 1; S.byId[it.id] = it; });
	var regions = {};
	S.items.forEach(function(it){ if(it.region) regions[it.region] = 1; });
	$('rv-region').innerHTML = '<option value="">all</option>' + Object.keys(regions).sort().map(function(x){ return '<option>' + esc(x) + '</option>'; }).join('');
	render();
	S.ready = true;
}

function labelOf(id){ return S.labels.filter(function(l){ return l.id === id; })[0]; }
function clsOf(it){
	if(S.pending[it.id]) return S.pending[it.id];
	if(it.status === 'reject') return 'skip';
	if(it.status === 'uncertain') return 'uncertain';
	return it.label || '';
}
function isLabeled(it){ return it.status !== 'open'; }
function visible(it){
	var region = $('rv-region').value;
	if(region && it.region !== region) return false;
	if($('rv-onlynew').checked && isLabeled(it)) return false;
	if($('rv-onlynoexact').checked && (it.status === 'reject' || (it.text || '').trim())) return false;
	return true;
}
function progress(){
	var done = S.items.filter(isLabeled).length, total = S.items.length;
	var shown = document.querySelectorAll('#rv-grid .tile').length;
	$('rv-progress').textContent = ' [' + done + ' / ' + total + ' labeled (' + (total ? Math.round(done * 100 / total) : 0) + '%)] showing ' + shown;
}

function tileHtml(it){
	var cls = clsOf(it), h = '';
	h += '<div class="meta"><b>#' + it.n + '</b> ' + esc(it.id) + (it.count ? ' x' + it.count : '') + ' <span class="small">' + esc(it.region) + ' ' + esc(it.window) + '</span></div>';
	h += '<div class="imgbox"><img loading="lazy" alt="' + esc(it.id) + '" src="' + RV.base + 'blobs/' + encodeURIComponent(it.image_blob) + '"></div>';
	var prop = labelOf(it.proposed_label);
	h += '<div class="meta small">raw=<span class="ocr-raw">' + esc(JSON.stringify(it.ocr_raw || '')) + '</span> proposed=<a href="#" class="use-proposed">' + esc(prop ? prop.name : '') + '</a></div>';
	h += '<div class="btnrow">';
	S.labels.forEach(function(l){ h += '<button class="' + esc(l.id) + (cls === l.id ? ' active' : '') + '"' + (l.color ? ' style="border-color:' + esc(l.color) + '"' : '') + ' data-cls="' + esc(l.id) + '">' + esc(l.id) + '</button>'; });
	h += '<button class="skip' + (cls === 'skip' ? ' active' : '') + '" data-cls="skip">skip</button>';
	h += '<button class="uncertain' + (cls === 'uncertain' ? ' active' : '') + '" data-cls="uncertain">?</button>';
	h += '</div>';
	h += '<div class="meta"><input type="text" class="exact" style="width:280px" placeholder="exact text" value="' + esc(it.text || '') + '"></div>';
	h += '<div class="err">' + esc(S.errors[it.id] || '') + '</div>';
	return h;
}
function tileClass(it){
	return 'tile' + (it.status === 'accept' || it.status === 'correct' ? ' labeled' : it.status === 'reject' ? ' rejected' : it.status === 'uncertain' ? ' uncertain' : '') + (S.current === it.id ? ' current' : '');
}
function fillTile(div, it){
	div.className = tileClass(it);
	div.innerHTML = tileHtml(it);
	var img = div.querySelector('img');
	img.addEventListener('load', function(){ img.style.width = Math.min(320, Math.max(1, img.naturalWidth * 4)) + 'px'; });
	Array.prototype.forEach.call(div.querySelectorAll('.btnrow button'), function(b){
		b.addEventListener('click', function(){ setCurrent(it.id); pick(it.id, b.getAttribute('data-cls')); });
	});
	var inp = div.querySelector('input.exact');
	inp.addEventListener('change', function(){ setExact(it.id, inp.value); });
	inp.addEventListener('keydown', function(e){
		if(e.key === 'Enter'){ e.preventDefault(); setExact(it.id, inp.value); }
		else if(e.key === 'Escape'){ inp.blur(); }
		e.stopPropagation();
	});
	inp.addEventListener('focus', function(){ setCurrent(it.id); });
	div.querySelector('.use-proposed').addEventListener('click', function(e){
		e.preventDefault();
		var p = labelOf(it.proposed_label);
		if(p){ inp.value = (it.ocr_raw && p.requires_text) ? it.ocr_raw : p.name; inp.focus(); }
	});
	div.addEventListener('mousedown', function(){ setCurrent(it.id); });
}
function render(){
	var grid = $('rv-grid');
	grid.innerHTML = '';
	S.items.forEach(function(it){
		if(!visible(it)) return;
		var div = document.createElement('div');
		div.id = 'c' + it.n;
		div.setAttribute('data-id', it.id);
		fillTile(div, it);
		grid.appendChild(div);
	});
	progress();
}
function redraw(it){
	var div = document.querySelector('#rv-grid .tile[data-id="' + it.id.replace(/"/g, '') + '"]');
	if(div){ var had = div.querySelector('input.exact') === document.activeElement; fillTile(div, it); if(had) div.querySelector('input.exact').focus(); }
	progress();
}
function setCurrent(id){
	if(S.current === id) return;
	var old = S.current; S.current = id;
	[old, id].forEach(function(x){
		if(!x) return;
		var d = document.querySelector('#rv-grid .tile[data-id="' + x.replace(/"/g, '') + '"]');
		if(d) d.classList.toggle('current', x === S.current);
	});
}

// Saves are serialized per item so each uses the revision the previous one returned.
function enqueue(id, fn){
	var prev = S.chain[id] || Promise.resolve();
	var next = prev.then(fn, fn);
	S.chain[id] = next.catch(function(){});
	return next;
}
function decide(id, decision, label, text){
	return enqueue(id, async function(){
		var it = S.byId[id];
		var r = await api('api/items/decide', 'POST', { id:id, decision:decision, label:label || '', text:text || '', revision:it.revision });
		if(r.status === 200 && r.json && r.json.ok){
			Object.assign(it, r.json, { n:it.n });
			delete S.errors[id]; delete S.pending[id];
			msg('');
		} else {
			S.errors[id] = (r.json && r.json.error) || ('HTTP ' + r.status);
			msg(id + ': ' + S.errors[id]);
			if(r.status === 409){
				var g = await api('api/items/' + encodeURIComponent(id));
				if(g.status === 200) Object.assign(it, g.json, { n:it.n });
			}
		}
		redraw(it);
		return r.status;
	});
}
function pick(id, cls){
	var it = S.byId[id];
	if(!it) return;
	var exactEl = document.querySelector('#rv-grid .tile[data-id="' + id.replace(/"/g, '') + '"] input.exact');
	var typed = exactEl ? exactEl.value : (it.text || '');
	var p;
	if(cls === 'skip') p = decide(id, 'reject', '', '');
	else if(cls === 'uncertain') p = decide(id, 'uncertain', '', typed);
	else {
		var l = labelOf(cls);
		if(!l){ msg('unknown class ' + cls); return; }
		if(l.requires_text){
			if(!typed.trim()){
				S.pending[id] = cls; delete S.errors[id];
				redraw(it);
				var inp = document.querySelector('#rv-grid .tile[data-id="' + id.replace(/"/g, '') + '"] input.exact');
				if(inp) inp.focus();
				msg('type the exact text for ' + cls + ' and press Enter');
				return;
			}
			p = decide(id, it.proposed_label === cls ? 'accept' : 'correct', cls, typed.trim());
		} else p = decide(id, it.proposed_label === cls ? 'accept' : 'correct', cls, l.name);
	}
	if($('rv-advance').checked) p.then(function(code){ if(code === 200) move(1); });
	return p;
}
function setExact(id, v){
	var it = S.byId[id];
	v = v.trim();
	if(S.pending[id]) return pick(id, S.pending[id]) && undefined;
	if(it.status === 'accept' || it.status === 'correct') return decide(id, it.proposed_label === it.label ? 'accept' : 'correct', it.label, v);
	if(it.status === 'reject') return decide(id, 'reject', '', v);
	if(it.status === 'uncertain') return decide(id, 'uncertain', '', v);
	if(!v) return;
	return decide(id, 'correct', 'other', v);   // text without a class files the crop under "other"
}

function tiles(){ return Array.prototype.slice.call(document.querySelectorAll('#rv-grid .tile')); }
function move(d){
	var t = tiles(); if(!t.length) return;
	var i = t.findIndex(function(x){ return x.getAttribute('data-id') === S.current; });
	i = Math.max(0, Math.min(t.length - 1, i < 0 ? (d > 0 ? 0 : t.length - 1) : i + d));
	setCurrent(t[i].getAttribute('data-id'));
	t[i].scrollIntoView({ block:'center' });
}
function jumpTo(n){
	var el = document.getElementById('c' + n);
	if(el){ setCurrent(el.getAttribute('data-id')); el.scrollIntoView({ block:'center' }); msg(''); }
	else msg('item ' + n + ' is not shown (filter?) or does not exist');
}

document.addEventListener('keydown', function(e){
	if(/INPUT|SELECT|TEXTAREA/.test(e.target.tagName || '')) return;
	if(e.ctrlKey || e.metaKey || e.altKey) return;
	var k = e.key.length === 1 ? e.key.toLowerCase() : e.key;
	if(KEYS[k] && S.current){ pick(S.current, KEYS[k]); e.preventDefault(); }
	else if(k === 'j' || k === 'ArrowRight' || k === 'ArrowDown'){ move(1); e.preventDefault(); }
	else if(k === 'k' || k === 'ArrowLeft' || k === 'ArrowUp'){ move(-1); e.preventDefault(); }
	else if(k === 'Enter' && S.current){
		var inp = document.querySelector('#rv-grid .tile[data-id="' + S.current.replace(/"/g, '') + '"] input.exact');
		if(inp){ inp.focus(); e.preventDefault(); }
	}
});
['rv-region', 'rv-onlynew', 'rv-onlynoexact'].forEach(function(id){ $(id).addEventListener('change', render); });
$('rv-jump').addEventListener('change', function(){ jumpTo(this.value); });
load().catch(function(e){ msg(String(e)); });
})();)JS";
}

END_UPP_NAMESPACE
