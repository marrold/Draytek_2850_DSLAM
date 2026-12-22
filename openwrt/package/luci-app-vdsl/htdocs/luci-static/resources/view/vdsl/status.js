// SPDX-License-Identifier: GPL-2.0
'use strict';
'require view';
'require fs';
'require uci';
'require poll';

/*
 * Line status from vdsl-monitor's /tmp/vdsl.status:
 *   "<epoch> showtime rate <us>/<ds> kbit/s margin <us>/<ds> (0.1 dB)"
 *   (margin: lowest band each way, '-' if not reported)
 *   "<epoch> training (2.1.5=000228)" etc.
 */

function parseStatus(text) {
	var r = { state: _('unknown') }, m;

	text = (text || '').trim();
	if (!text)
		return { state: _('not running') };

	m = text.match(/^(\d+)\s+(\S+)/);
	if (!m)
		return r;
	r.time = +m[1];
	r.state = m[2];

	m = text.match(/rate (\d+)\/(\d+) kbit\/s/);
	if (m) { r.up = +m[1]; r.down = +m[2]; }

	m = text.match(/margin (\d+|-)\/(\d+|-)/);
	if (m) {
		r.mup = m[1] == '-' ? null : +m[1] / 10;
		r.mdown = m[2] == '-' ? null : +m[2] / 10;
	}

	m = text.match(/\(2\.1\.5=([0-9a-fA-F]*)\)/);
	if (m) r.raw = m[1];

	return r;
}

function mbit(kbps) {
	return (kbps / 1000).toFixed(1) + ' Mbit/s';
}

function row(label, value) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'width': '33%' }, [ label ]),
		E('td', { 'class': 'td left' }, [ value ])
	]);
}

return view.extend({
	load: function() {
		return uci.load('vdsl');
	},

	update: function(table) {
		return Promise.all([
			L.resolveDefault(fs.read('/tmp/vdsl.status'), ''),
			L.resolveDefault(fs.read('/tmp/vdsl.package'), '')
		]).then(function(data) {
			var st = parseStatus(data[0]),
			    pkg = (data[1] || '').trim(),
			    enabled = uci.get('vdsl', 'global', 'enabled') == '1',
			    mode = uci.get('vdsl', 'global', 'mode') || 'co',
			    stateText = st.state, rows;

			if (st.state == 'nofirmware')
				stateText = E('strong', {}, [ _('No DSP firmware installed (Network → VDSL)') ]);
			else if (st.state == 'showtime')
				stateText = E('strong', {}, [ _('Up (showtime)') ]);
			else if (st.state == 'showtime-pending')
				stateText = _('Up, waiting for line statistics');

			rows = [
				row(_('VDSL'), enabled ? _('enabled') : _('disabled')),
				row(_('Mode'), mode == 'cpe' ? _('CPE (customer end)') : _('CO (exchange end)')),
				row(_('Line state'), stateText)
			];

			if (st.down != null) {
				rows.push(row(_('Rate downstream'), mbit(st.down)));
				rows.push(row(_('Rate upstream'), mbit(st.up)));
			}
			if (st.mdown != null)
				rows.push(row(_('SNR margin downstream'), st.mdown.toFixed(1) + ' dB'));
			if (st.mup != null)
				rows.push(row(_('SNR margin upstream'), st.mup.toFixed(1) + ' dB'));
			if (st.raw)
				rows.push(row(_('Chip state (MIB 2.1.5)'), st.raw));
			if (st.time)
				rows.push(row(_('Last update'), new Date(st.time * 1000).toLocaleString()));
			rows.push(row(_('Firmware loaded'), pkg || '-'));

			while (table.firstChild)
				table.removeChild(table.firstChild);
			rows.forEach(function(r) { table.appendChild(r); });

		});
	},

	render: function() {
		var table = E('table', { 'class': 'table' });

		this.update(table);
		poll.add(L.bind(this.update, this, table), 5);

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, [ _('VDSL status') ]),
			E('div', { 'class': 'cbi-map-descr' }, [
				E('a', { 'href': L.url('admin/network/vdsl/line') }, [ _('VDSL settings') ])
			]),
			E('div', { 'class': 'cbi-section' }, [ table ])
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
