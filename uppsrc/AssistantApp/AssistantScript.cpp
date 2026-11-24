#include "AssistantApp.h"

NAMESPACE_UPP

// Browser side of the Assistant page: the game-state form (players, stacks, bets, board, hero cards, seat),
// presets, and the rendering of the PokerAssistant report (heads-up reduction, per-assistant options, consensus).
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

// ---------------------------------------------------------------- form
function addRow(p){
	p = p || { seat: nextSeat(), name: '', stack: 100, bet: 0, folded: false };
	var tr = document.createElement('tr');
	tr.innerHTML = '<td><input type="number" class="pl-seat" min="1" max="9" style="width:3.5em"></td>' +
		'<td><input type="text" class="pl-name" maxlength="24"></td>' +
		'<td><input type="number" class="pl-stack" step="any" min="0"></td>' +
		'<td><input type="number" class="pl-bet" step="any" min="0"></td>' +
		'<td><input type="checkbox" class="pl-fold"></td>' +
		'<td><button class="pl-del" title="remove">x</button></td>';
	tr.querySelector('.pl-seat').value = p.seat;
	tr.querySelector('.pl-name').value = p.name || '';
	tr.querySelector('.pl-stack').value = p.stack;
	tr.querySelector('.pl-bet').value = p.bet || 0;
	tr.querySelector('.pl-fold').checked = !!p.folded;
	tr.querySelector('.pl-del').onclick = function(){ tr.remove(); };
	$('as-players').appendChild(tr);
}
function nextSeat(){
	var used = {};
	document.querySelectorAll('#as-players .pl-seat').forEach(function(i){ used[Number(i.value)] = true; });
	for(var s = 1; s <= 9; s++) if(!used[s]) return s;
	return 9;
}
function setPlayers(list){ $('as-players').innerHTML = ''; list.forEach(addRow); }

function num(id){ var v = $(id).value.trim(); return v === '' ? null : Number(v); }

function readState(){
	var s = { game_type: $('as-game').value, big_blind: num('as-bb') === null ? 1 : num('as-bb') };
	s.small_blind = s.big_blind / 2;
	var d = num('as-dealer'); if(d) s.dealer_seat = d;
	s.hero_seat = num('as-hero');
	s.pot = num('as-pot');
	s.hero_hole = $('as-hole').value.trim().replace(/,/g, ' ').split(/\s+/).filter(Boolean);
	if(s.hero_hole.length === 1 && s.hero_hole[0].length === 4) s.hero_hole = [s.hero_hole[0].slice(0, 2), s.hero_hole[0].slice(2)];
	s.board = [];
	document.querySelectorAll('#as-board input').forEach(function(i){ if(i.value.trim()) s.board.push(i.value.trim()); });
	s.players = [];
	document.querySelectorAll('#as-players tr').forEach(function(tr){
		s.players.push({ seat: Number(tr.querySelector('.pl-seat').value), name: tr.querySelector('.pl-name').value,
			stack: Number(tr.querySelector('.pl-stack').value), bet: Number(tr.querySelector('.pl-bet').value || 0), folded: tr.querySelector('.pl-fold').checked });
	});
	var h = $('as-hulhe').value.trim();
	if(h){ try { s.hulhe = JSON.parse(h); } catch(e) { throw new Error('the HULHE observation is not valid JSON'); } }
	return s;
}

function writeState(s){
	$('as-game').value = s.game_type || 'nlth';
	$('as-bb').value = s.big_blind === undefined ? 1 : s.big_blind;
	$('as-pot').value = s.pot === undefined ? '' : s.pot;
	$('as-dealer').value = s.dealer_seat || '';
	$('as-hero').value = s.hero_seat || 1;
	$('as-hole').value = (s.hero_hole || []).join(' ');
	document.querySelectorAll('#as-board input').forEach(function(i, k){ i.value = (s.board || [])[k] || ''; });
	setPlayers(s.players || []);
	$('as-hulhe').value = s.hulhe ? JSON.stringify(s.hulhe) : '';
}

// ---------------------------------------------------------------- report
function money(x){ var v = Math.round(Number(x) * 100) / 100; return String(v); }
function pct(x){ return Math.round(Number(x) * 1000) / 10 + '%'; }

function renderOptions(a){
	if(!a.options || !a.options.length) return '';
	var h = '<table class="as-opts">';
	a.options.forEach(function(o){
		var amt = o.action === 'fold' || o.action === 'check' ? '' : (o.action === 'call' ? 'to ' + money(o.amount) : (o.action === 'allin' ? 'all-in ' + money(o.amount) : 'to ' + money(o.amount) + (o.size_pot ? ' (' + money(o.size_pot) + 'x pot)' : '')));
		h += '<tr><td><b>' + esc(o.action) + '</b></td><td>' + esc(amt) + '</td>' +
			'<td style="width:45%"><div class="as-bar"><span class="as-' + esc(o.action) + '" style="width:' + Math.max(1, Math.round(o.frequency * 100)) + '%"></span></div></td>' +
			'<td>' + pct(o.frequency) + '</td></tr>';
	});
	return h + '</table>';
}

function renderAssistant(a){
	var h = '<div class="as-card"><h3 style="margin-top:0">' + esc(a.assistant) +
		' <span class="as-badge">' + (a.available ? 'available' : 'unavailable') + '</span></h3>';
	if(!a.available){
		h += '<div class="as-muted">' + esc(a.reason) + '</div>';
		if(a.detail && a.detail.matchstate) h += '<div class="as-muted">ACPC request: <code>' + esc(a.detail.matchstate) + '</code> (legal: ' + esc(a.detail.legal_mask) + ')</div>';
		return h + '</div>';
	}
	h += '<div class="as-muted">source: ' + esc(a.source) + '<br>quality: ' + esc(a.quality) + '</div>';
	h += renderOptions(a);
	(a.notes || []).forEach(function(n){ h += '<div class="as-muted">' + esc(n) + '</div>'; });
	(a.warnings || []).forEach(function(w){ h += '<div class="as-warn">&#9888; ' + esc(w) + '</div>'; });
	var d = a.detail || {};
	if(d.equity_used !== undefined)
		h += '<div class="as-muted">equity ' + pct(d.equity_used) + ' (vs random ' + pct(d.equity_vs_random) + ', range ' + pct(d.range_fraction) +
			' of hands), pot odds ' + pct(d.pot_odds) + ', hand: ' + esc(d.hand) + ', SPR ' + money(d.spr) + '</div>';
	return h + '</div>';
}

function renderReport(rep){
	if(!rep.ok){ $('as-result').innerHTML = '<div class="as-card as-err">' + esc(rep.error) + '</div>'; return; }
	var hu = rep.heads_up, c = rep.consensus;
	var h = '<div class="as-card"><h3 style="margin-top:0">Suggestion</h3>';
	if(c.action){
		var amt = (c.action === 'fold' || c.action === 'check') ? '' : ' ' + (c.action === 'allin' ? 'all-in ' : 'to ') + money(c.amount);
		h += '<div style="font-size:1.8em"><b>' + esc(c.action.toUpperCase()) + '</b>' + esc(amt) + '</div>';
	}
	(c.notes || []).forEach(function(n){ h += '<div class="as-muted">' + esc(n) + '</div>'; });
	h += '<div class="as-muted">' + esc(rep.mode) + '</div></div>';
	h += '<div class="as-card"><h3 style="margin-top:0">Heads-up view ' + (hu.multiway ? '<span class="as-badge">multiway, ' + hu.active_opponents + ' opponents</span>' : '<span class="as-badge">heads-up</span>') + '</h3>' +
		'<table class="as-opts"><tr><td>Active opponent</td><td><b>seat ' + hu.villain_seat + '</b>' + (hu.villain_name ? ' (' + esc(hu.villain_name) + ')' : '') + '</td></tr>' +
		'<tr><td>Rule</td><td class="as-muted">' + esc(hu.selection_rule) + '</td></tr>' +
		(hu.dropped_seats.length ? '<tr><td>Dropped seats</td><td>' + esc(hu.dropped_seats.join(', ')) + ' (dead money in bets ' + money(hu.dead_money_bets) + ')</td></tr>' : '') +
		'<tr><td>Pot / to call</td><td>' + money(hu.pot_total) + ' / ' + money(hu.to_call) + '</td></tr>' +
		'<tr><td>Stacks (hero / villain / effective)</td><td>' + money(hu.hero_stack) + ' / ' + money(hu.villain_stack) + ' / ' + money(hu.effective_stack) + '</td></tr>' +
		'<tr><td>Min raise to / SPR</td><td>' + money(hu.min_raise_to) + ' / ' + money(hu.spr) + '</td></tr></table></div>';
	rep.suggestions.forEach(function(a){ h += renderAssistant(a); });
	$('as-result').className = '';
	$('as-result').innerHTML = h;
}

async function analyze(){
	$('as-msg').textContent = '';
	var st;
	try { st = readState(); } catch(e) { $('as-msg').textContent = e.message; return; }
	$('as-json').textContent = JSON.stringify(st, null, 1);
	$('as-status').textContent = 'analyzing ...';
	$('as-analyze').disabled = true;
	try {
		var r = await api('api/analyze', st);
		if(r.json === null) throw new Error('HTTP ' + r.status);
		if(r.json.ok === false && r.json.suggestions === undefined){
			$('as-msg').textContent = r.json.error || ('HTTP ' + r.status);
			$('as-result').innerHTML = '';
			$('as-status').textContent = 'refused';
		}
		else { renderReport(r.json); $('as-status').textContent = 'done'; }
	} catch(e) { $('as-msg').textContent = e.message; $('as-status').textContent = 'error'; }
	$('as-analyze').disabled = false;
}

function quickPlayers(n){
	var l = [];
	for(var i = 1; i <= n; i++) l.push({ seat: i, name: i === 1 ? 'Hero' : 'Seat ' + i, stack: 100, bet: 0, folded: false });
	setPlayers(l);
	$('as-hero').value = 1;
	$('as-dealer').value = n;
	$('as-preset').value = '';
}

async function init(){
	$('as-add').onclick = function(){ addRow(); };
	$('as-hu').onclick = function(){ quickPlayers(2); };
	$('as-3way').onclick = function(){ quickPlayers(3); };
	$('as-6max').onclick = function(){ quickPlayers(6); };
	$('as-analyze').onclick = analyze;
	$('as-json-toggle').onclick = function(){
		var el = $('as-json');
		if(el.style.display === 'none'){ try { el.textContent = JSON.stringify(readState(), null, 1); } catch(e) { el.textContent = e.message; } el.style.display = 'block'; $('as-json-toggle').textContent = 'Hide JSON'; }
		else { el.style.display = 'none'; $('as-json-toggle').textContent = 'Show JSON'; }
	};
	var r = await api('api/presets');
	if(r.json && r.json.ok){
		presets = r.json.presets;
		presets.forEach(function(p, i){ var o = document.createElement('option'); o.value = String(i); o.textContent = p.title; $('as-preset').appendChild(o); });
		if(!r.json.available) $('as-msg').textContent = 'The PokerAssistant executable is not installed on this server.';
	}
	$('as-preset').onchange = function(){ var v = $('as-preset').value; if(v !== '') writeState(presets[Number(v)].state); };
	quickPlayers(2);
}
init();
})();
)JS";
}

END_UPP_NAMESPACE
