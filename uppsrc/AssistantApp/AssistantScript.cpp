#include "AssistantApp.h"

NAMESPACE_UPP

// Browser side of the Assistant page: the JSON state editor, presets, and the pretty-printed report.
const char *AssistantScript()
{
	return R"JS((function(){
'use strict';
var AS = window.AS;
AS.base = String(AS.base).replace(/\/+$/, '') + '/';
function $(id){ return document.getElementById(id); }
function esc(s){ return String(s === null || s === undefined ? '' : s).replace(/[&<>"']/g, function(c){ return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]; }); }
var presets = [];

async function api(path, body){
	var opts = { credentials: 'same-origin', headers: { 'X-WF-CSRF': AS.csrf, 'Content-Type': 'application/json' } };
	if(body !== undefined){ opts.method = 'POST'; opts.body = JSON.stringify(body); }
	var r = await fetch(AS.base + path, opts);
	var j = null;
	try { j = await r.json(); } catch(e) {}
	return { status: r.status, json: j };
}

async function analyze(){
	$('as-msg').textContent = '';
	var st;
	try { st = JSON.parse($('as-state').value); } catch(e) { $('as-msg').textContent = 'the state is not valid JSON: ' + e.message; return; }
	$('as-status').textContent = 'analyzing ...';
	$('as-analyze').disabled = true;
	try {
		var r = await api('api/analyze', st);
		if(r.json === null) throw new Error('HTTP ' + r.status);
		$('as-result').className = '';
		$('as-result').innerHTML = '<div class="as-card"><pre>' + esc(JSON.stringify(r.json, null, 2)) + '</pre></div>';
		if(r.json.ok === false){ $('as-msg').textContent = r.json.error || ('HTTP ' + r.status); $('as-status').textContent = 'refused'; }
		else $('as-status').textContent = 'done';
	} catch(e) { $('as-msg').textContent = e.message; $('as-status').textContent = 'error'; }
	$('as-analyze').disabled = false;
}

async function init(){
	$('as-analyze').onclick = analyze;
	var r = await api('api/presets');
	if(r.json && r.json.ok){
		presets = r.json.presets;
		presets.forEach(function(p, i){ var o = document.createElement('option'); o.value = String(i); o.textContent = p.title; $('as-preset').appendChild(o); });
		if(!r.json.available) $('as-msg').textContent = 'The assistant executable is not installed on this server.';
	}
	$('as-preset').onchange = function(){ var v = $('as-preset').value; if(v !== '') $('as-state').value = JSON.stringify(presets[Number(v)].state, null, 2); };
}
init();
})();
)JS";
}

END_UPP_NAMESPACE
