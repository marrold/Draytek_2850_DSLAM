// SPDX-License-Identifier: GPL-2.0
'use strict';
'require view';
'require fs';
'require uci';
'require ui';

/*
 * One-shot presets for what the VDSL side (switch port 5) connects to.
 * All logic is in /usr/sbin/vdsl-quicksetup: 'status' reads the current
 * native config, '--print MODE' lists the uci operations.  This page applies
 * that list through LuCI's own uci layer, then Save & Apply with rollback.
 * Nothing reapplies it later: afterwards it is ordinary native config.
 */

var QS = '/usr/sbin/vdsl-quicksetup';

var MODES = [
	[ 'bridge',      _('Bridged with the LAN'),
	  _('Port 5 joins VLAN 1: the far end is on your LAN at layer 2.  No loops: never connect the far end\'s network to this LAN too.') ],
	[ 'pppoe',       _('PPPoE server'),
	  _('Port 5 in VLAN 10 (interface "vdsl"); the PPPoE server answers there.  Users / RADIUS: Network → PPPoE Server.') ],
	[ 'lac',         _('L2TP LAC'),
	  _('Port 5 in VLAN 10; every PPPoE session is tunnelled to the LNS.  More settings: Network → L2TP LAC.') ]
];

function parseKV(text) {
	var r = {};
	(text || '').split(/\n/).forEach(function(l) {
		var i = l.indexOf('=');
		if (i > 0) r[l.substr(0, i)] = l.substr(i + 1);
	});
	return r;
}

/* "set conf.sec.opt='v'" / "set conf.sec=type" / "delete conf.sec[.opt]" */
function applyOps(text) {
	(text || '').split(/\n/).forEach(function(l) {
		var m = l.match(/^(set|delete) ([^.=\s]+)\.([^.=\s]+)(?:\.([^.=\s]+))?(?:=(.*))?$/);
		if (!m) return;
		var cmd = m[1], conf = m[2], sec = m[3], opt = m[4],
		    val = (m[5] || '').replace(/^'(.*)'$/, '$1');
		if (cmd == 'set' && !opt)
			uci.add(conf, val, sec);
		else if (cmd == 'set')
			uci.set(conf, sec, opt, val);
		else if (opt)
			uci.unset(conf, sec, opt);
		else
			uci.remove(conf, sec);
	});
}

return view.extend({
	load: function() {
		return Promise.all([
			L.resolveDefault(fs.exec(QS, [ 'status' ]), {}),
			uci.load([ 'network', 'pppoe', 'lacd', 'firewall' ])
		]);
	},

	args: function() {
		var mode = (document.querySelector('input[name="qs-mode"]:checked') || {}).value;
		if (!mode) return null;
		var a = [ '--print', mode ];
		if (mode == 'pppoe' && document.getElementById('qs-nat').checked)
			a.push('--nat');
		if (mode == 'lac') {
			var lns = document.getElementById('qs-lns').value.trim(),
			    sec = document.getElementById('qs-secret').value;
			if (lns) { a.push(lns); if (sec) a.push(sec); }
		}
		return a;
	},

	plan: function() {
		var a = this.args(), out = document.getElementById('qs-plan');
		if (!a) {
			ui.addNotification(null, E('p', _('Choose a setup first.')));
			return Promise.resolve(null);
		}
		return fs.exec(QS, a).then(function(r) {
			if (r.code != 0) {
				out.textContent = (r.stderr || r.stdout || '').trim();
				return null;
			}
			out.textContent = (r.stdout || '').trim().replace(/(secret=)'[^']*'/g, "$1'********'") ||
				_('No changes needed: already set up like this.');
			return r.stdout || '';
		});
	},

	handlePreview: function() {
		return this.plan();
	},

	handleApplyPreset: function() {
		return this.plan().then(function(ops) {
			if (!ops || !ops.trim())
				return;
			applyOps(ops);
			return uci.save().then(function() {
				return ui.changes.apply(true);
			});
		});
	},

	render: function(data) {
		var st = parseKV((data[0] || {}).stdout), self = this, cur = st.mode || 'custom';

		var current = {
			'bridge': _('Bridged with the LAN'),
			'pppoe': _('PPPoE server') + (st.nat == '1' ? ' (' + _('NAT via LAN') + ')' : ''),
			'lac': _('L2TP LAC') + (st.lns ? ' → ' + st.lns : ''),
			'custom': _('Custom') + (st.detail ? ': ' + st.detail : '')
		}[cur] || cur;

		var rows = MODES.map(function(m) {
			var extra = null;
			if (m[0] == 'pppoe')
				extra = E('label', {}, [
					E('input', { 'type': 'checkbox', 'id': 'qs-nat', 'checked': (st.nat == '1') || null }), ' ',
					_('Give subscribers internet (NAT via the LAN)')
				]);
			else if (m[0] == 'lac')
				extra = E('div', { 'style': 'display:flex;gap:.5em;flex-wrap:wrap' }, [
					E('input', { 'id': 'qs-lns', 'class': 'cbi-input-text', 'style': 'width:14em',
						'placeholder': _('LNS address'), 'value': uci.get('lacd', 'default', 'address') || '' }),
					E('input', { 'id': 'qs-secret', 'class': 'cbi-input-password', 'type': 'password', 'style': 'width:18em',
						'placeholder': _('tunnel secret (unchanged if empty)') })
				]);
			return E('div', { 'style': 'padding:.6em 0;border-bottom:1px solid rgba(128,128,128,.25)' }, [
				E('label', { 'style': 'display:flex;align-items:center;gap:.6em;font-weight:bold;cursor:pointer' }, [
					E('input', { 'type': 'radio', 'name': 'qs-mode', 'value': m[0], 'style': 'margin:0',
						'checked': (m[0] == cur) || null }),
					m[1]
				]),
				E('div', { 'style': 'margin:.3em 0 0 1.9em' }, [
					E('div', { 'class': 'cbi-value-description', 'style': 'margin:0' }, [ m[2] ]),
					extra ? E('div', { 'style': 'margin-top:.4em' }, [ extra ]) : E([])
				])
			]);
		});

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, [ _('VDSL quick setup') ]),
			E('div', { 'class': 'cbi-map-descr' }, [
				_('Sets up what the VDSL side (switch port 5) connects to, in one go.  ' +
				  'It only changes the switch VLANs, the PPPoE server / LAC on-off switches ' +
				  'and, if asked, NAT; never the line itself (no retrain).  Afterwards it is ' +
				  'ordinary config on the native pages, and nothing reapplies it.  Same as ' +
				  'the command vdsl-quicksetup.')
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, [ _('Now') ]),
				E('p', {}, [ E('strong', {}, [ current ]) ])
			]),
			E('div', { 'class': 'cbi-section' }, [ E('h3', {}, [ _('Set up as') ]) ].concat(rows)),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, [ _('Changes') ]),
				E('pre', { 'id': 'qs-plan', 'style': 'white-space:pre-wrap' }, [ _('Preview shows the exact uci changes.') ]),
				E('div', { 'class': 'cbi-page-actions' }, [
					E('button', { 'class': 'btn cbi-button', 'click': ui.createHandlerFn(self, 'handlePreview') }, [ _('Preview') ]), ' ',
					E('button', { 'class': 'btn cbi-button cbi-button-apply', 'click': ui.createHandlerFn(self, 'handleApplyPreset') }, [ _('Apply') ])
				])
			])
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
