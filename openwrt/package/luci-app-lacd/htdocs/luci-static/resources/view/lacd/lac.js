// SPDX-License-Identifier: GPL-2.0
'use strict';
'require view';
'require form';
'require fs';
'require uci';
'require poll';
'require tools.widgets as widgets';

/*
 * /etc/config/lacd: every PPPoE session arriving on the interface is carried
 * in an L2TPv2 tunnel to the LNS, which does LCP and authentication.
 * Live state from lacd's /var/run/lacd.status.
 */

function parseLac(text) {
	var r = { tunnels: [], sessions: [] }, seen = false;

	(text || '').split(/\n/).forEach(function(l) {
		var f = l.trim().split(/\s+/);
		switch (f[0]) {
		case 'tunnel':
			seen = true;
			r.tunnels.push({ name: f[1], addr: f[2], state: f[3], since: +f[4], ids: f[5] + '/' + f[6] });
			break;
		case 'sessions': seen = true; r.active = +f[1]; r.max = +f[2]; break;
		case 'session':
			r.sessions.push({ id: f[1], mac: f[2], state: f[3], since: +f[4], l2tp: f[5],
			                  lns: f[6], user: f.slice(7).join(' ') });
			break;
		}
	});
	return seen ? r : null;
}

function ago(epoch) {
	var s = Math.max(0, Math.floor(Date.now() / 1000) - epoch);
	return epoch ? '%t'.format(s) : '-';
}

function row(label, value) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'width': '33%' }, [ label ]),
		E('td', { 'class': 'td left' }, [ value ])
	]);
}

function table(titles, rows) {
	var t = E('table', { 'class': 'table' }, [
		E('tr', { 'class': 'tr table-titles' }, titles.map(function(h) {
			return E('th', { 'class': 'th' }, [ h ]);
		}))
	]);
	rows.forEach(function(r) {
		t.appendChild(E('tr', { 'class': 'tr' }, r.map(function(c) {
			return E('td', { 'class': 'td' }, [ c ]);
		})));
	});
	return t;
}

function renderStatus(box, text) {
	var lac = parseLac(text);

	while (box.firstChild)
		box.removeChild(box.firstChild);
	box.appendChild(E('h3', {}, [ _('Status') ]));
	if (!lac) {
		box.appendChild(E('p', {}, [ _('lacd is not running (disabled, or see the system log).') ]));
		return;
	}
	box.appendChild(table([ _('LNS'), _('Address'), _('Tunnel'), _('For'), _('Tunnel IDs (local/peer)') ],
		lac.tunnels.map(function(t) {
			return [ t.name, t.addr, t.state == 'up' ? E('strong', {}, [ _('up') ]) : t.state,
			         t.state == 'down' ? '-' : ago(t.since), t.ids ];
		})));
	box.appendChild(E('p', {}, [ _('Sessions: %d / %d').format(lac.active, lac.max) ]));
	if (lac.sessions.length)
		box.appendChild(table([ _('User'), _('LNS'), _('Client MAC'), _('State'), _('For'),
		                        _('PPPoE / L2TP session') ],
			lac.sessions.map(function(x) {
				return [ x.user || '-', x.lns, x.mac, x.state, ago(x.since), x.id + ' / ' + x.l2tp ];
			})));
}

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('pppoe').catch(function() {}),
			uci.load('lacd'),
			L.resolveDefault(fs.read('/var/run/lacd.status'), '')
		]);
	},

	render: function(data) {
		var box = E('div', { 'class': 'cbi-section' }), m, s, o;

		renderStatus(box, data[2]);
		poll.add(function() {
			return L.resolveDefault(fs.read('/var/run/lacd.status'), '').then(function(t) {
				renderStatus(box, t);
			});
		}, 5);

		m = new form.Map('lacd', _('L2TP Access Concentrator'),
			_('Every PPPoE session on the interface (normally "vdsl": switch port 5 in ' +
			  'VLAN 10) is tunnelled to the LNS, which does LCP and authentication.  ' +
			  'Only one LNS for now.'));

		s = m.section(form.NamedSection, 'main', 'lacd', _('Access concentrator'));

		o = s.option(form.Flag, 'enabled', _('Enabled'));
		o.rmempty = false;
		o.validate = function(section_id, value) {
			var ifc = this.section.formvalue(section_id, 'interface'), clash = null;
			uci.sections('pppoe', 'pppoe_server', function(p) {
				if (p.enabled != '0' && p.interface == ifc) clash = p['.name'];
			});
			return (value == '1' && clash)
				? _('The PPPoE server is enabled on "%s" as well: only one of them can answer PPPoE there.').format(ifc)
				: true;
		};

		o = s.option(widgets.NetworkSelect, 'interface', _('Interface'));
		o.nocreate = true;
		o.default = 'vdsl';
		o = s.option(form.Value, 'ac_name', _('Access concentrator name'));
		o.placeholder = 'vigor2850';
		o = s.option(form.Value, 'hostname', _('L2TP host name'));
		o.placeholder = 'vigor2850-lac';
		o = s.option(form.Value, 'max_sessions', _('Max. sessions'));
		o.datatype = 'range(1,4096)';
		o.placeholder = '64';

		o = s.option(form.ListValue, 'auth', _('Authentication'),
			_('Automatic: with one LNS and no domains lacd is transparent (the LNS does ' +
			  'LCP and authentication).  Otherwise lacd authenticates the client itself ' +
			  'to learn the user name, picks the LNS, and hands the session over with ' +
			  'proxy LCP / proxy authentication (an LNS that ignores those simply ' +
			  'authenticates again).'));
		o.value('auto', _('Automatic'));
		o.value('chap', _('CHAP (PAP if the client refuses CHAP)'));
		o.value('chap-only', _('CHAP only'));
		o.value('pap', _('PAP'));
		o.value('transparent', _('Transparent (no steering)'));
		o.default = 'auto';

		o = s.option(form.ListValue, 'default', _('Default LNS'),
			_('For users whose domain matches no LNS below.'));
		o.value('', _('Default'));
		uci.sections('lacd', 'lns', function(l) { if (l['.name'] != 'default') o.value(l['.name']); });
		o.value('reject', _('none: reject the user'));

		o = s.option(form.Value, 'radius_server', _('RADIUS server'),
			_('Ask RADIUS first: tunnel attributes in the Access-Accept (RFC 2868 ' +
			  'Tunnel-Server-Endpoint / Tunnel-Password, or Cisco vpdn:ip-addresses / ' +
			  'vpdn:l2tp-tunnel-password) pick the LNS.  No tunnel attributes or no ' +
			  'answer: the domains / default.  Empty = off.'));
		o.datatype = 'ip4addr';
		o = s.option(form.Value, 'radius_port', _('RADIUS port'));
		o.datatype = 'port';
		o.placeholder = '1812';
		o.depends({ radius_server: /.+/ });
		o = s.option(form.Value, 'radius_secret', _('RADIUS secret'));
		o.password = true;
		o.depends({ radius_server: /.+/ });
		o = s.option(form.ListValue, 'radius_mode', _('RADIUS lookup'));
		o.value('user', _('Per user: the subscriber\'s credentials (reject = refuse the user)'));
		o.value('domain', _('Per domain (Cisco style): the realm + a fixed password'));
		o.default = 'user';
		o.depends({ radius_server: /.+/ });
		o = s.option(form.Value, 'radius_password', _('Domain lookup password'));
		o.placeholder = 'cisco';
		o.password = true;
		o.depends('radius_mode', 'domain');
		o = s.option(form.Value, 'radius_nas_id', _('NAS-Identifier'));
		o.placeholder = _('the L2TP host name');
		o.depends({ radius_server: /.+/ });

		s = m.section(form.GridSection, 'lns', _('LNS'),
			_('user@DOMAIN is tunnelled to the LNS that lists DOMAIN.  The one called ' +
			  '"default" takes unmatched users unless Default LNS says otherwise.'));
		s.addremove = true;
		s.anonymous = false;
		s.nodescriptions = true;
		s.addbtntitle = _('Add LNS');

		o = s.option(form.DynamicList, 'domain', _('Domains'),
			_('e.g. isp-a.example for user@isp-a.example.'));
		o.datatype = 'hostname';
		o.textvalue = function(section_id) {
			var v = L.toArray(uci.get('lacd', section_id, 'domain'));
			return v.length ? v.join(', ') : '-';
		};

		o = s.option(form.Value, 'address', _('Address'));
		o.datatype = 'ip4addr';
		o.rmempty = false;

		o = s.option(form.Value, 'port', _('Port'));
		o.datatype = 'port';
		o.placeholder = '1701';
		o.textvalue = function(section_id) {
			return uci.get('lacd', section_id, 'port') || '1701';
		};

		o = s.option(form.Value, 'secret', _('Tunnel secret'),
			_('Empty = no tunnel authentication.'));
		o.password = true;
		o.modalonly = true;

		return m.render().then(function(node) {
			node.insertBefore(box, node.firstChild.nextSibling);
			return node;
		});
	}
});
