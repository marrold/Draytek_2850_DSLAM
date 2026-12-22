// SPDX-License-Identifier: GPL-2.0
'use strict';
'require view';
'require form';
'require fs';
'require uci';
'require tools.widgets as widgets';

function ip2n(ip) {
	var m = String(ip || '').match(/^(\d+)\.(\d+)\.(\d+)\.(\d+)$/);
	if (!m || m.slice(1).some(function(x) { return +x > 255; })) return null;
	return ((+m[1] << 24) >>> 0) + (+m[2] << 16) + (+m[3] << 8) + +m[4];
}
function n2ip(n) {
	return [ n >>> 24, (n >>> 16) & 255, (n >>> 8) & 255, n & 255 ].join('.');
}
/* "a.b.c.d-e.f.g.h" -> [ first, count ] or null */
function parsePool(v) {
	var m = String(v || '').replace(/\s+/g, '').match(/^([\d.]+)-([\d.]+)$/), a, b;
	if (!m || (a = ip2n(m[1])) == null || (b = ip2n(m[2])) == null || b < a) return null;
	return [ m[1], b - a + 1 ];
}

/*
 * /etc/config/pppoe: OpenWrt's pppoe-server (pppoe_server sections) plus the
 * options pppoe-server-aaa adds (auth, radius_*, dns) and local users.
 * pppoe-server-aaa writes the pppd options, RADIUS client files and
 * /etc/ppp/chap-secrets, and restarts pppoe-server when they change.
 */

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('lacd').catch(function() {}),
			L.resolveDefault(fs.list('/sys/class/net'), [])
		]);
	},

	render: function(data) {
		var sessions = (data[1] || []).filter(function(e) { return /^ppp\d+$/.test(e.name); }).length,
		    m, s, o;

		m = new form.Map('pppoe', _('PPPoE Server'),
			_('Terminates PPPoE sessions on an interface (normally "vdsl": switch port 5 ' +
			  'in VLAN 10).  Subscribers land in firewall zone "vdsl"; routing or NAT ' +
			  'towards the uplink is ordinary firewall config.  Active sessions: %d.')
				.format(sessions));

		s = m.section(form.TypedSection, 'pppoe_server', _('Server'));
		s.anonymous = true;
		s.addremove = false;
		s.tab('general', _('General'));
		s.tab('auth', _('Authentication'));

		o = s.taboption('general', form.Flag, 'enabled', _('Enabled'));
		o.rmempty = false;
		o.validate = function(section_id, value) {
			var ifc = this.section.formvalue(section_id, 'interface'),
			    lac = uci.get('lacd', 'main', 'enabled') == '1' &&
			          (uci.get('lacd', 'main', 'interface') || 'vdsl') == ifc;
			return (value == '1' && lac)
				? _('The L2TP LAC is enabled on "%s" as well: only one of them can answer PPPoE there.').format(ifc)
				: true;
		};

		o = s.taboption('general', widgets.NetworkSelect, 'interface', _('Interface'));
		o.nocreate = true;
		o.default = 'vdsl';

		o = s.taboption('general', form.Value, 'ac_name', _('Access concentrator name'));
		o.placeholder = 'vigor2850';
		o = s.taboption('general', form.DynamicList, 'service_name', _('Service names'),
			_('Empty = answer any service name.'));
		o = s.taboption('general', form.Value, 'localip', _('Local address'));
		o.datatype = 'ip4addr';
		o.placeholder = '10.66.0.1';
		/* rp-pppoe hands out firstremoteip, +1, ... and allows maxsessions
		 * sessions: the pool is both, shown and edited as one range */
		o = s.taboption('general', form.Value, '_pool', _('Client address pool'),
			_('IP pool used for subscribers'));
		o.placeholder = '10.66.0.2-10.66.0.65';
		o.cfgvalue = function(section_id) {
			var first = uci.get('pppoe', section_id, 'firstremoteip') || '10.66.0.2',
			    max = +(uci.get('pppoe', section_id, 'maxsessions') || 64),
			    n = ip2n(first);
			return n == null ? '' : first + '-' + n2ip(n + max - 1);
		};
		o.validate = function(section_id, value) {
			var p = parsePool(value);
			if (!p) return _('Expecting a range: first-last, e.g. 10.66.0.2-10.66.0.65');
			if (p[1] > 4096) return _('At most 4096 addresses');
			var local = ip2n(this.section.formvalue(section_id, 'localip') || uci.get('pppoe', section_id, 'localip'));
			if (local != null && local >= ip2n(p[0]) && local < ip2n(p[0]) + p[1])
				return _('The local address must not be inside the pool');
			return true;
		};
		o.write = function(section_id, value) {
			var p = parsePool(value);
			if (!p) return;
			uci.set('pppoe', section_id, 'firstremoteip', p[0]);
			uci.set('pppoe', section_id, 'maxsessions', String(p[1]));
		};
		o.remove = function() {};

		o = s.taboption('general', form.Value, 'maxsessionsperpeer', _('Max. sessions per client MAC'));
		o.datatype = 'range(1,1024)';
		o = s.taboption('general', form.Value, 'dns', _('DNS server for clients'),
			_('Empty = the local address.'));
		o.datatype = 'ip4addr';

		o = s.taboption('auth', form.ListValue, 'auth', _('Authentication'));
		o.value('local', _('Local users (below)'));
		o.value('radius', _('RADIUS'));
		o.default = 'local';

		o = s.taboption('auth', form.Value, 'radius_server', _('RADIUS server'));
		o.datatype = 'host';
		o.depends('auth', 'radius');
		o = s.taboption('auth', form.Value, 'radius_secret', _('RADIUS secret'));
		o.password = true;
		o.depends('auth', 'radius');
		o = s.taboption('auth', form.Flag, 'radius_acct', _('RADIUS accounting'));
		o.default = '1';
		o.depends('auth', 'radius');

		s = m.section(form.TableSection, 'user', _('Local users'),
			_('Used with "Local users" authentication.  Written to /etc/ppp/chap-secrets; ' +
			  'lines added there by hand are kept.'));
		s.anonymous = true;
		s.addremove = true;
		s.sortable = true;

		o = s.option(form.Flag, 'enabled', _('Enabled'));
		o.default = '1';
		o.rmempty = false;
		o = s.option(form.Value, 'username', _('Username'));
		o.rmempty = false;
		o.validate = function(section_id, value) {
			return (value && !/\s/.test(value)) ? true : _('Required, without spaces');
		};
		o = s.option(form.Value, 'password', _('Password'));
		o.password = true;
		o.rmempty = false;
		o = s.option(form.Value, 'ipaddr', _('Fixed address'));
		o.datatype = 'ip4addr';
		o.placeholder = _('from the pool');

		return m.render();
	}
});
