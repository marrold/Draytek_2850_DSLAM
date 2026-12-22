// SPDX-License-Identifier: GPL-2.0
'use strict';
'require view';
'require form';
'require fs';
'require uci';
'require ui';

/*
 * /etc/config/vdsl: the VDSL2 line only.  Saving + applying runs the procd
 * reload trigger: /etc/init.d/vdsl reload retrains the line if a setting
 * changed.  Switch (port 5), interface 'vdsl', firewall, PPPoE server and LAC
 * are native config on their own pages.
 */

var FW_DIR = '/lib/firmware/metanoia';
var INSTALLER = '/usr/sbin/vdsl-firmware-install';

var FW_STATUS = '/tmp/vdsl-firmware.status';
var FW_LOG = '/tmp/vdsl-firmware.log';

/*
 * Run the on-router firmware installer (published images have no firmware).
 * It takes a minute or more, longer than rpcd lets an exec call run (it kills
 * the command after ~30 s), so start it detached with --background and poll
 * its status and log files.
 */
function fetchFirmware(version) {
	var log = E('pre', { 'style': 'white-space:pre-wrap;min-height:6em' }, [ '' ]);
	var busy = E('p', { 'class': 'spinning' }, [ _('Fetching Planet\'s firmware download and extracting the DSP firmware; this takes a minute or two.') ]);
	var started = Date.now();

	ui.showModal(_('Downloading VDSL firmware'), [ busy, log ]);

	function finish(ok, text) {
		ui.showModal(ok ? _('VDSL firmware installed') : _('VDSL firmware: failed'), [
			E('pre', { 'style': 'white-space:pre-wrap' }, [ text ]),
			E('div', { 'class': 'right' }, [
				E('button', { 'class': 'btn cbi-button', 'click': function() { location.reload(); } }, [ _('Close') ])
			])
		]);
	}

	function poll() {
		return Promise.all([
			L.resolveDefault(fs.read(FW_STATUS), ''),
			L.resolveDefault(fs.read(FW_LOG), '')
		]).then(function(r) {
			var st = (r[0] || '').trim(), text = (r[1] || '').trim();
			log.textContent = text;
			if (st == 'ok')
				return finish(true, text);
			if (st.indexOf('failed') == 0)
				return finish(false, text || st);
			if (Date.now() - started > 10 * 60 * 1000)
				return finish(false, text + '\n' + _('No result after 10 minutes; see System → System Log.'));
			window.setTimeout(poll, 2000);
		});
	}

	return fs.exec(INSTALLER, [ '--background', version, '--restart' ]).then(function(r) {
		if (r.code != 0)
			return finish(false, ((r.stdout || '') + (r.stderr || '')).trim());
		window.setTimeout(poll, 1000);
	}).catch(function(e) {
		ui.hideModal();
		ui.addNotification(null, E('p', [ _('VDSL firmware: %s').format(e.message) ]));
	});
}

/* MIB values: any number of hex digits (LuCI's 'hexstring' wants pairs) */
function hexval(section_id, value) {
	return (value == '' || /^[0-9a-fA-F]{1,6}$/.test(value)) ? true
		: _('Expecting 1 to 6 hexadecimal digits');
}

function rate(s, name, title) {
	var o = s.option(form.Value, name, title,
		_('kbit/s, 128–200000.  Empty = no cap.'));
	o.datatype = 'range(128,200000)';
	o.placeholder = name.indexOf('max') == 0 ? '200000' : '128';
	return o;
}

return view.extend({
	load: function() {
		return Promise.all([
			L.resolveDefault(fs.list(FW_DIR), []),
			L.resolveDefault(fs.exec('/usr/sbin/metanoia-ctl', [ 'bandplans' ]), {}),
			L.resolveDefault(fs.stat(INSTALLER), null)
		]);
	},

	render: function(data) {
		var fw = data[0].map(function(e) { return e.name; }),
		    plans = ((data[1] || {}).stdout || '').trim().split(/\n/).filter(Boolean),
		    installer = !!data[2],
		    nofw = !fw.some(function(n) { return /^firmware_package.*\.b$/.test(n); }),
		    m, s, o;

		m = new form.Map('vdsl', _('VDSL'),
			_('Metanoia VDSL2 line, CO or CPE.  Changing a setting here retrains the ' +
			  'line.  Line state: Status → VDSL.  The VDSL side is switch port 5 ' +
			  '(Network → Switch): in VLAN 1 it is bridged with the LAN (default); in ' +
			  'VLAN 10 it is interface "vdsl", for the PPPoE server or the L2TP LAC.'));

		s = m.section(form.NamedSection, 'global', 'vdsl');

		o = s.option(form.Flag, 'enabled', _('Enabled'));
		o.rmempty = false;

		o = s.option(form.ListValue, 'mode', _('Mode'),
			_('CO: this unit is the exchange end (the far end is a modem). ' +
			  'CPE: this unit is the modem (the far end is a DSLAM).'));
		o.value('co', _('CO (exchange end)'));
		o.value('cpe', _('CPE (customer end)'));
		o.default = 'co';

		o = s.option(form.ListValue, 'firmware', _('DSP firmware'),
			_('v2 trains with third-party modems (e.g. Lantiq/vectoring CPEs). ' +
			  'v1 is optional: opkg install metanoia-vdsl-firmware-v1.'));
		o.value('v2', 'v2 (Planet 2.0b131014)' +
			(fw.indexOf('firmware_package_v2.0b131014.b') < 0 ? ' – ' + _('not installed') : ''));
		if (fw.indexOf('firmware_package_v1.1b121005.b') >= 0)
			o.value('v1', 'v1 (Planet 1.1b121005)');
		o.default = 'v2';

		o = s.option(form.ListValue, 'bandplan', _('Band plan'),
			_('Named set from the DSP firmware package. (Openreach FTTC: AnnexB_B8-11_998ADE17-M2x-A)'));
		o.value('', _('DSP defaults'));
		plans.forEach(function(p) { o.value(p); });
		o.cfgvalue = function(section_id) {
			var v = uci.get('vdsl', section_id, 'bandplan') || '';
			if (v && plans.indexOf(v) < 0)
				this.value(v, v + ' – ' + _('not in this firmware'));
			return v;
		};

		o = s.option(form.ListValue, 'line', _('Shared with'),
			_('What else runs on the pair (ADSL-style Annex A / B).  The ' +
			  '"AnnexB_*" band plans are the European 997/998 plans, usually over ' +
			  'POTS too (e.g. UK): ISDN only for VDSL above ISDN.'));
		o.value('', _('Telephone / nothing (POTS)'));
		o.value('isdn', _('ISDN'));
		o.value('plan', _('As the band plan sets it'));
		o.depends({ bandplan: /.+/ });

		o = s.option(form.MultiValue, 'profiles', _('VDSL2 profiles'),
			_('Profiles allowed on the line; it trains the highest one both ends ' +
			  'support.  None selected = all.'));
		[ '8a', '8b', '8c', '8d', '12a', '12b', '17a', '30a' ].forEach(function(p) { o.value(p); });
		o.default = [ '8a', '8b', '8c', '8d', '12a', '12b', '17a', '30a' ];
		o.display_size = 8;

		o = s.option(form.ListValue, 'carrier', _('Handshake carrier set'),
			_('G.994.1 tones used to start training.  Auto suits almost every modem.'));
		o.value('auto', _('Auto'));
		o.value('a43', 'A43 (Annex A / POTS)');
		o.value('b43', 'B43 (Annex B / ISDN)');
		o.value('v43', 'V43');
		o.default = 'auto';
		o.cfgvalue = function(section_id) {
			var v = uci.get('vdsl', section_id, 'carrier');
			return ({ '0': 'auto', '1': 'a43', '2': 'b43', '7': 'v43' })[v] || v || 'auto';
		};

		rate(s, 'max_rate_down', _('Max. rate downstream'));
		rate(s, 'max_rate_up', _('Max. rate upstream'));
		rate(s, 'min_rate_down', _('Min. rate downstream'));
		rate(s, 'min_rate_up', _('Min. rate upstream'));
		o = s.option(form.DummyValue, '_ratenote', ' ');
		o.default = _('Rates are externally limited by the internal 100Mb/s link');

		/* the same UCI section again: the rarely needed settings */
		s = m.section(form.NamedSection, 'global', 'vdsl', _('Advanced'));

		o = s.option(form.Value, 'package', _('Firmware package path'),
			_('Overrides "DSP firmware".'));
		o.placeholder = FW_DIR + '/firmware_package.b';

		o = s.option(form.Value, 'profile', _('CPE profile mask (MIB 1.1.21.1, hex)'),
			_('Overrides the mask derived from "VDSL2 profiles" (Metanoia layout: ' +
			  '8a–12b = bits 0–5, 17a = bit 8, 30a = bit 9).  Has no effect in CO mode.'));
		o.validate = hexval;

		o = s.option(form.Value, 'vendor_id', _('CPE vendor ID (hex)'),
			_('CPE mode only.'));
		o.datatype = 'hexstring';
		o.depends('mode', 'cpe');
		o = s.option(form.Value, 'version', _('CPE version (hex)'));
		o.datatype = 'hexstring';
		o.depends('mode', 'cpe');
		o = s.option(form.Value, 'serial', _('CPE serial (hex)'),
			_('Empty = this unit\'s MAC address.'));
		o.datatype = 'hexstring';
		o.depends('mode', 'cpe');

		if (installer && fw.indexOf('firmware_package_v1.1b121005.b') < 0) {
			o = s.option(form.Button, '_fetch_v1', _('Optional v1 firmware'),
				_('Downloads Planet 1.1b121005 from Planet (Wayback Machine copy as fallback) ' +
				  'and extracts it on this router.'));
			o.inputtitle = _('Download v1');
			o.onclick = function() { return fetchFirmware('v1'); };
		}

		return m.render().then(function(node) {
			if (nofw)
				node.insertBefore(E('div', { 'class': 'alert-message warning' }, [
					E('h4', {}, [ _('No VDSL DSP firmware installed') ]),
					E('p', {}, [ _('The Metanoia DSP firmware is proprietary and is not part of this ' +
					  'image.  It can be downloaded from Planet (the VC-230N firmware, ' +
					  'Wayback Machine copy as fallback), checked and extracted on this router.') ]),
					installer
						? E('button', { 'class': 'btn cbi-button cbi-button-action',
						                'click': function() { fetchFirmware('v2'); } }, [ _('Download VDSL firmware') ])
						: E('p', {}, [ _('Install the package metanoia-vdsl-firmware-installer first.') ])
				]), node.firstChild);
			return node;
		});
	}
});
