// Copyright (c) 2016-2023 John Seamons, ZL4VO/KF6VO

// TODO
//		input range validation
//		NTP status?

var admin = {
   current_tab_name: '',
   console_open: false,
   
   long_running: false,
   
   update_interval: null,
   reg_status: {},
   
   pie_size: 25,
   
   spectral_inversion_lockout: false,
   

   c_rates: [
      '12kHz', '24kHz', '36kHz'
   ],

   airband_adc_clock_s: [
      '98.304 MHz (recommended)',
      '110.592 MHz'
   ],

   _last_: 0
};


////////////////////////////////
// status
////////////////////////////////

function status_card(icon, title, description, content, classes)
{
   return '<section class="ui-admin-status-card '+ (classes || '') +'">' +
      '<header class="ui-admin-status-card-header">' +
         w3_icon('ui-admin-status-card-icon', icon, 18) +
         '<div><h3>'+ title +'</h3><p>'+ description +'</p></div>' +
      '</header>' +
      '<div class="ui-admin-status-card-body">'+ content +'</div>' +
   '</section>';
}

var status_runtime_history = [];

function status_runtime_histogram(values, buckets, label)
{
   var grouped = [];
   var stride = Math.max(1, Math.ceil(values.length / buckets));
   for (var i = 0; i < values.length; i += stride) {
      var total = 0;
      for (var j = i; j < Math.min(i + stride, values.length); j++)
         total += +values[j] || 0;
      grouped.push(total);
   }

   var max = Math.max.apply(null, grouped.concat([1]));
   var bars = '';
   for (var i = 0; i < grouped.length; i++) {
      var value = grouped[i];
      var height = value? Math.max(5, Math.sqrt(value / max) * 100) : 2;
      var tone = (i >= grouped.length * 0.75)? ' is-danger' :
         ((i >= grouped.length * 0.5)? ' is-warning' : '');
      var first = i * stride;
      var last = Math.min((i + 1) * stride - 1, values.length - 1);
      bars += '<i class="'+ tone +'" style="height:'+ height.toFixed(1) +
         '%" title="Queue depth '+ first + (last == first? '' : '-'+ last) +
         ': '+ value.toUnits() +' samples"></i>';
   }

   return '<div class="ui-admin-runtime-histogram" role="img" aria-label="'+ label +'">' +
      '<div class="ui-admin-runtime-histogram-bars">'+ bars +'</div>' +
      '<div class="ui-admin-runtime-histogram-axis"><span>0</span><span>Queue depth</span>' +
         '<span>'+ (values.length - 1) +'</span></div>' +
   '</div>';
}

function status_runtime_sparkline(values)
{
   var width = 320, height = 64;
   var max = Math.max.apply(null, values.concat([1]));
   var points = values.map(function(value, i) {
      var x = values.length == 1? width : i * width / (values.length - 1);
      var y = height - (+value || 0) * (height - 4) / max - 2;
      return x.toFixed(1) +','+ y.toFixed(1);
   }).join(' ');
   if (values.length == 1) points = '0,'+ points.split(',')[1] +' '+ points;
   return '<svg class="ui-admin-runtime-sparkline" viewBox="0 0 '+ width +' '+ height +
      '" preserveAspectRatio="none" role="img" aria-label="Recent total network throughput">' +
      '<polyline points="'+ points +'"></polyline></svg>';
}

function status_runtime_update(o)
{
   var el = w3_el('id-status-runtime-cpu');
   if (!el || !o || !o.cu || !o.cs || !o.ci) return;

   var cpu_rows = '';
   for (var i = 0; i < o.cu.length; i++) {
      var user = w3_clamp(+o.cu[i] || 0, 0, 100);
      var system = w3_clamp(+o.cs[i] || 0, 0, 100);
      var idle = w3_clamp(+o.ci[i] || 0, 0, 100);
      var used = w3_clamp(user + system, 0, 100);
      cpu_rows += '<div class="ui-admin-runtime-cpu-row">' +
         '<span>CPU '+ i +'</span>' +
         '<div class="ui-admin-runtime-cpu-bar" title="User '+ user +
            '%, system '+ system +'%, idle '+ idle +'%">' +
            '<i class="is-user" style="width:'+ user +'%"></i>' +
            '<i class="is-system" style="width:'+ system +'%"></i>' +
         '</div><strong>'+ used.toFixed(0) +'%</strong></div>';
   }

   var temp = +o.cc || 0;
   var temp_percent = w3_clamp(temp / 85 * 100, 0, 100);
   var temp_tone = temp >= 70? ' is-danger' : (temp >= 61? ' is-warning' : '');
   var freq = (+o.cf >= 1000)? (+o.cf / 1000).toFixed(1) +' GHz' :
      (+o.cf? (+o.cf).toFixed(0) +' MHz' : 'Unavailable');
   el.innerHTML =
      '<div class="ui-admin-runtime-cpu-list">'+ cpu_rows +'</div>' +
      '<div class="ui-admin-runtime-readouts">' +
         '<div><span>Temperature</span><strong>'+ (temp? temp.toFixed(0) +' °C' : 'Unavailable') +
            '</strong><div class="ui-admin-runtime-gauge"><i class="'+ temp_tone +
            '" style="width:'+ temp_percent.toFixed(1) +'%"></i></div></div>' +
         '<div><span>Clock</span><strong>'+ freq +'</strong><small>Current CPU frequency</small></div>' +
      '</div>';

   var audio = +o.ac || 0;
   var waterfall = +o.wc || 0;
   var http = +o.ah || 0;
   var total = Math.max(+o.as || 0, audio + waterfall + http);
   var scale = total || 1;
   status_runtime_history.push(total);
   if (status_runtime_history.length > 60) status_runtime_history.shift();
   w3_innerHTML('id-status-runtime-traffic',
      '<div class="ui-admin-runtime-throughput-total"><strong>'+ total.toFixed(0) +
         ' kB/s</strong><span>'+ (total * 8).toFixed(0) +' kbps total outbound</span></div>' +
      '<div class="ui-admin-runtime-throughput-bar" aria-label="Traffic composition">' +
         '<i class="is-audio" style="width:'+ (audio / scale * 100).toFixed(1) +
            '%" title="Audio '+ audio.toFixed(0) +' kB/s"></i>' +
         '<i class="is-waterfall" style="width:'+ (waterfall / scale * 100).toFixed(1) +
            '%" title="Waterfall '+ waterfall.toFixed(0) +' kB/s"></i>' +
         '<i class="is-http" style="width:'+ (http / scale * 100).toFixed(1) +
            '%" title="HTTP '+ http.toFixed(0) +' kB/s"></i>' +
      '</div>' +
      '<div class="ui-admin-runtime-legend">' +
         '<span class="is-audio">Audio <strong>'+ audio.toFixed(0) +'</strong></span>' +
         '<span class="is-waterfall">Waterfall <strong>'+ waterfall.toFixed(0) +'</strong></span>' +
         '<span class="is-http">HTTP <strong>'+ http.toFixed(0) +'</strong></span>' +
      '</div>' +
      status_runtime_sparkline(status_runtime_history) +
      '<div class="ui-admin-runtime-sparkline-label"><span>Up to 10 minutes</span>' +
         '<span>10-second samples</span></div>'
   );

   var diagnostics = [
      ['Dropped audio', o.ad],
      ['Active-client underruns', o.au],
      ['Active-client sequence errors', o.ae],
      ['Datapump resets', o.ar]
   ];
   var counters = diagnostics.map(function(metric) {
      var value = +metric[1] || 0;
      return '<div class="'+ (value? 'has-warning' : '') +'"><span>'+ metric[0] +
         '</span><strong>'+ value.toUnits() +'</strong></div>';
   }).join('');
   w3_innerHTML('id-status-runtime-diagnostics',
      '<div class="ui-admin-runtime-counters">'+ counters +'</div>' +
      '<div class="ui-admin-runtime-histograms">' +
         '<div><h4>Datapump response backlog</h4><p>How many receiver buffers were pending when the datapump ran.</p>' +
            status_runtime_histogram(o.ap || [], 16, 'Datapump response backlog distribution') +
         '</div>' +
         '<div><h4>Sound input queue occupancy</h4><p>How deeply received samples accumulated before processing.</p>' +
            status_runtime_histogram(o.ai || [], 16, 'Sound input queue occupancy distribution') +
         '</div>' +
      '</div>'
   );
}

function status_html()
{
   var s2 = admin_sdr_mode?
      (
         status_card('fa-clock-o', 'Nightly maintenance', 'What can restart the receiver automatically',
            '<p class="ui-admin-status-copy">During the nightly update window, maintenance may restart the server when no interactive users are connected. ' +
               'Background sessions such as FT8/WSPR autorun and kiwirecorder do not prevent a restart.</p>' +
            '<div class="ui-admin-status-policy">' +
               w3_inline('', w3_icon('id-rst-comm',  'fa-square', 16, 'grey'), w3_text('', 'Community DX database download')) +
               w3_inline('', w3_icon('id-rst-swupd', 'fa-square', 16, 'grey'), w3_text('', 'Automatic software installation')) +
            '</div>' +
            '<p class="ui-admin-status-note">A colored indicator means that restart source is enabled. Disable both to prevent automatic maintenance restarts.</p>',
            'ui-admin-status-card-wide'
         )
      ) : '';

   var receiver_card = status_card('fa-microchip', 'Receiver', 'Build, platform and uptime',
      w3_div('id-msg-config ui-admin-status-primary') +
      w3_div('id-msg-debian ui-admin-status-secondary'),
      ''
   );

   var health_card = status_card('fa-heartbeat', 'Signal', 'RF environment and SNR',
      w3_div('id-msg-snr ui-admin-status-row'),
      ''
   );

   var runtime_card = admin_sdr_mode?
      status_card('fa-dashboard', 'Runtime health',
         'Processor load, outbound data flow and realtime pipeline stability',
         '<div class="ui-admin-runtime-grid">' +
            '<section class="ui-admin-runtime-panel"><header><h4>Compute load</h4>' +
               '<span>Per-core utilization</span></header>' +
               w3_div('id-status-runtime-cpu', 'Waiting for processor data') +
            '</section>' +
            '<section class="ui-admin-runtime-panel"><header><h4>Network output</h4>' +
               '<span>Traffic mix and recent trend</span></header>' +
               w3_div('id-status-runtime-traffic', 'Waiting for traffic data') +
            '</section>' +
            '<section class="ui-admin-runtime-panel ui-admin-runtime-panel-wide">' +
               '<header><div><h4>Realtime pipeline</h4><span>Queue pressure and delivery faults</span></div>' +
                  w3_button('w3-aqua', 'Reset queue stats', 'status_dpump_hist_reset_cb') +
               '</header>' +
               w3_div('id-status-runtime-diagnostics', 'Waiting for pipeline data') +
            '</section>' +
         '</div>',
         'ui-admin-status-card-wide ui-admin-status-runtime'
      ) : '';

   var client_card = status_card('fa-desktop', 'Admin client', 'Browser used for this management session',
      w3_div('ui-admin-status-client', navigator.userAgent),
      'ui-admin-status-card-wide ui-admin-status-card-muted'
   );

	var s =
      w3_div('id-status w3-hide',
         '<header class="ui-admin-status-header">' +
            '<div><span>LIVE OPERATIONS</span><h2>System status</h2></div>' +
            '<p>Receiver health, resource use and connected sessions update automatically.</p>' +
         '</header>' +
         w3_div('id-problems ui-admin-status-alerts') +
         w3_div('ui-admin-status-grid',
            receiver_card +
            health_card +
            runtime_card
         ) +
         '<section class="ui-admin-status-users">' +
            '<header><div><span>RECEIVER ACCESS</span><h2>Active sessions</h2></div>' +
               '<strong id="id-status-user-count">Waiting for channel data</strong></header>' +
            w3_div('id-users-list ui-admin-status-user-list') +
         '</section>' +
         '<div class="ui-admin-status-grid ui-admin-status-secondary-grid">' +
            s2 + client_card +
         '</div>'
      );
   
	return s;
}

function status_focus()
{
   if (admin_sdr_mode) {
      w3_colors('id-rst-comm',  'grey', 'lime', adm.dx_comm_auto_download);
      w3_colors('id-rst-swupd', 'grey', 'lime', adm.update_install);
   }

   if (kiwi.test_cfg_save_seq) {
      cfg_save_json('test_cfg_save_seq 1', 'cfg');
      setTimeout(function() { cfg_save_json('test_cfg_save_seq 2', 'cfg'); }, 100);
      setTimeout(function() { cfg_save_json('test_cfg_save_seq 3', 'cfg'); }, 200);
      setTimeout(function() { cfg_save_json('test_cfg_save_seq 4', 'cfg'); }, 300);
   }
}

function status_dpump_hist_reset_cb(id, idx)
{
	ext_send('SET dpump_hist_reset');
}

function status_user_kick_cb(id, idx)
{
   console.log('status_user_kick_cb='+ idx);
	ext_send('SET user_kick='+ idx);
}

function admin_page_header(eyebrow, title, description)
{
   return '<header class="ui-admin-page-header">' +
      '<div><span>'+ eyebrow +'</span><h2>'+ title +'</h2></div>' +
      '<p>'+ description +'</p>' +
   '</header>';
}

function admin_section(title, description, content, classes)
{
   return '<section class="ui-admin-section '+ (classes || '') +'">' +
      '<header><h3>'+ title +'</h3><p>'+ description +'</p></header>' +
      '<div class="ui-admin-section-body">'+ content +'</div>' +
   '</section>';
}

////////////////////////////////
// control
////////////////////////////////
function control_html()
{
   var init_ifrate = adm.snd_rate;
   var airband_clock = isNumber(adm.airband_adc_clock)? adm.airband_adc_clock : 0;
   var service =
      w3_div('ui-admin-control-actions',
         w3_div('ui-admin-control-action',
            w3_div('ui-admin-control-action-copy',
               w3_div('ui-admin-control-action-title', 'Server process') +
               w3_div('ui-admin-control-action-desc',
                  'Restart the OpenSDR server process.')
            ) +
            w3_button('ui-admin-control-action-button w3-aqua', 'Restart server',
               'control_restart_cb')
         )
      );

   var radio =
      w3_div('ui-admin-control-fields',
         w3_div('ui-admin-control-field w3-restart',
            w3_div('ui-admin-control-field-title', 'Receiver bandwidth') +
            w3_div('ui-admin-control-field-desc',
               'Select the receiver audio sample-rate bandwidth.') +
            w3_select('w3-center', '', '', 'adm.snd_rate', init_ifrate,
               admin.c_rates, 'airband_rx_rate_cb')
         )
      );

   // Let cfg.ext_api_nchans retain values > rx_chans if it was set when another configuration
   // was used. Just clamp the menu value to the current rx_chans;
	var ext_api_ch = ext_get_cfg_param('ext_api_nchans', -1);
	if (ext_api_ch == -1) ext_api_ch = rx_chans;      // has never been set
	var ext_api_nchans = Math.min(ext_api_ch, rx_chans);
   var ext_api_chans_u = { 0:'none' };
   for (var i = 1; i <= rx_chans; i++)
      ext_api_chans_u[i] = i.toFixed(0);

   var availability =
      w3_div('ui-admin-control-fields',
         w3_div('ui-admin-control-field',
            w3_div('ui-admin-control-field-title', 'Receiver connections') +
            w3_div('ui-admin-control-field-desc',
               'Allow new users to connect to the receiver.') +
            w3_switch_label('w3-center', '', 'Yes', 'No',
               'adm.server_enabled', adm.server_enabled, 'server_enabled_cb')
         ) +
         w3_div('ui-admin-control-field w3-restart',
            w3_div('ui-admin-control-field-title', 'Waterfall channel assignment') +
            w3_div('ui-admin-control-field-desc',
               'Share waterfall channels between users or reserve one per session.') +
            w3_switch_label('w3-center', '', 'Share', 'Exclusive',
               'adm.wf_share', adm.wf_share, 'wf_share_enabled_cb')
         ) +
         w3_div('ui-admin-control-field w3-restart',
            w3_div('ui-admin-control-field-title', 'Waterfall and spectrum') +
            w3_div('ui-admin-control-field-desc',
               'Disable visual data streams to reduce Internet bandwidth usage.') +
            w3_switch_label('w3-center', '', 'Disable', 'Enable',
               'cfg.no_wf', cfg.no_wf, 'admin_radio_YN_cb')
         ) +
         w3_div('ui-admin-control-field ui-admin-control-field-wide',
            w3_div('ui-admin-control-field-title', 'External application capacity') +
            w3_div('ui-admin-control-field-desc',
               'Limit simultaneous channels used by Web clients such as kiwirecorder. ' +
               'This overrides the matching TDoA setting.') +
            w3_select('w3-width-auto', '', '', 'ext_api_nchans', ext_api_nchans,
               ext_api_chans_u, 'admin_select_cb')
         )
      );

   var sessions =
      w3_div('ui-admin-control-session-action',
         w3_div('ui-admin-control-action-copy',
            w3_div('ui-admin-control-action-title', 'Active receiver sessions') +
            w3_div('ui-admin-control-action-desc',
               'Disconnect every user currently connected to the receiver.')
         ) +
         w3_button('ui-admin-control-action-button w3-red', 'Kick all users',
            'control_user_kick_cb')
      ) +
      w3_div('ui-admin-control-messages',
         w3_div('ui-admin-control-message',
            w3_input_get('', 'Message shown when receiver access is disabled',
               'reason_disabled', 'reason_cb', '', 'shown to users attempting to connect') +
            w3_div('id-reason-disabled-preview ui-admin-control-message-preview ' +
               'w3-text-black w3-background-pale-aqua', '')
         ) +
         w3_div('ui-admin-control-message',
            w3_input_get('', 'Message shown after users are disconnected',
               'reason_kicked', 'reason_cb', '', 'shown to users when kicked') +
            w3_div('id-reason-kicked-preview ui-admin-control-message-preview ' +
               'w3-text-black w3-background-pale-aqua', '')
         )
      );
	
	var n_camp = ext_get_cfg_param('n_camp', -1);
	console.log('rx_chans='+ rx_chans +' n_camp='+ n_camp +' max_camp='+ max_camp);
   var n_camp_u = [ 'disable camping' ];
   for (var i = 1; i <= max_camp; i++)
      n_camp_u[i] = i.toFixed(0);
   var snr_interval_u = [ 'disable', 'hourly', '4 hours', '6 hours', '24 hours' ];
   var tlimit_help =
				w3_div('w3-text-black', 'Password users can give to override time limits. <br> To specify in URL: opensdr.local:8073/?pwd=<i>password</i>')
         ;

   var limits =
      w3_div('ui-admin-control-fields',
         w3_div('ui-admin-control-field',
            w3_input_get('', 'Inactivity limit (minutes, 0 = no limit)',
               'inactivity_timeout_mins', 'admin_int_cb') +
            w3_div('ui-admin-control-field-desc',
               'Connections from the local network are exempt.')
         ) +
         w3_div('ui-admin-control-field',
            w3_input_get('', 'Per-IP daily limit (minutes, 0 = no limit)',
               'ip_limit_mins', 'admin_int_cb') +
            w3_div('ui-admin-control-field-desc',
               'Connections from the local network are exempt.')
         ) +
         w3_div('ui-admin-control-field ui-admin-control-field-wide',
            w3_input_get('', 'Time-limit exemption password',
               'adm.tlimit_exempt_pwd', 'w3_string_set_cfg_cb') +
            w3_div('ui-admin-control-field-desc', tlimit_help)
         )
      );

   var capacity =
      w3_div('ui-admin-control-fields ui-admin-control-fields-single',
         w3_div('ui-admin-control-field w3-restart',
            w3_select('w3-width-auto', 'Audio campers per receiver channel', '',
               'n_camp', n_camp, n_camp_u, 'admin_select_cb') +
            w3_div('ui-admin-control-field-desc',
               'Reduce this value if audio monitoring causes receiver performance problems.')
         ) +
         w3_div('ui-admin-control-field w3-restart',
            w3_checkbox_get_param('//w3-label-inline',
               'Allow non-native connections to preempt autorun processes',
               'any_preempt_autorun', 'admin_bool_cb', true)
         )
      );

   var monitoring =
      w3_div('ui-admin-control-monitoring',
         w3_div('ui-admin-control-fields',
            w3_div('ui-admin-control-field',
               w3_select('w3-width-auto', 'Automatic measurement interval', '',
                  'cfg.snr_meas_interval_hrs', cfg.snr_meas_interval_hrs,
                  snr_interval_u, 'admin_select_cb') +
               w3_div('ui-admin-control-field-desc',
                  'Samples receiver signal-to-noise ratio and publishes the data at /snr.')
            ) +
            w3_div('ui-admin-control-field',
               w3_checkbox_get_param('//w3-label-inline',
                  'Timestamp SNR measurements with local time',
                  'snr_local_time', 'admin_bool_cb', true)
            )
         ) +
         w3_div('ui-admin-control-session-action',
            w3_div('ui-admin-control-action-copy',
               w3_div('ui-admin-control-action-title', 'On-demand measurement') +
               w3_div('ui-admin-control-action-desc',
                  'Run an SNR measurement now instead of waiting for the schedule.')
            ) +
            w3_button('ui-admin-control-action-button w3-aqua', 'Measure SNR now',
               'control_snr_measure_cb')
         )
      );

   var content =
      admin_page_header('OPERATIONS', 'Receiver control',
         'Manage receiver operation, access, capacity and measurement policy.') +
      '<div class="ui-admin-section-grid">' +
         admin_section('Service lifecycle',
            'Restart the OpenSDR server process.',
            service, 'ui-admin-section-wide') +
         (admin_sdr_mode?
            admin_section('Radio configuration',
               'Configure receiver audio sample-rate bandwidth.',
               radio) +
            admin_section('Listener availability',
               'Control new connections and the receiver resources exposed to clients.',
               availability) +
            admin_section('Session management',
               'Disconnect active users and maintain the messages shown when access ends.',
               sessions, 'ui-admin-section-wide') +
            admin_section('Connection time limits',
               'Limit inactive sessions and daily usage by client IP address.',
               limits) +
            admin_section('Receiver capacity',
               'Control audio monitoring capacity and autorun channel preemption.',
               capacity) +
            admin_section('SNR monitoring',
               'Schedule automatic SNR measurements or run one immediately.',
               monitoring,
               'ui-admin-section-wide')
         : '') +
      '</div>';
   return w3_div('id-control w3-text-teal w3-hide ui-admin-control', content);
}

function control_focus()
{
	w3_innerHTML('id-reason-disabled-preview', admin_preview_status_box('disabled_preview_1', cfg.reason_disabled));
	w3_innerHTML('id-reason-kicked-preview', admin_preview_status_box('kicked_preview_1', cfg.reason_kicked));
   airband_adc_clock_status();
}

function airband_adc_clock_effective(requested, snd_rate_idx)
{
   return (requested == 0 && snd_rate_idx == 2)? 1 : requested;
}

function airband_adc_clock_status()
{
   var el = w3_el('id-airband-adc-clock');
   if (!el) return;

   w3_hide2('id-airband-adc-clock-field', !adm.airband);
   if (!adm.airband) {
      w3_innerHTML('id-airband-adc-clock-status', '');
      return;
   }

   var requested = isNumber(adm.airband_adc_clock)? +adm.airband_adc_clock : 0;
   var effective = airband_adc_clock_effective(requested, +adm.snd_rate);
   var forced = (+adm.snd_rate == 2);
   el.value = effective;
   w3_disable(el, forced);
   var s;
   if (requested != effective) {
      s = '<b>Effective: 110.592 MHz</b><br>36 kHz audio requires this clock.';
   } else
   if (effective == 0) {
      s = '<b>Effective: 98.304 MHz</b><br>12/24 kHz; 98.304-147.456 MHz.<br>Best rejection of 88-108 MHz FM aliases.';
   } else {
      s = '<b>Effective: 110.592 MHz</b><br>12/24/36 kHz; 110.592-165.888 MHz.<br>108-110.592 MHz is unavailable.';
   }
   w3_innerHTML('id-airband-adc-clock-status', s);
}

function airband_rx_rate_cb(path, idx, first)
{
   if (!first) {
      adm.snd_rate = +idx;
      admin_select_cb(path, idx, first);
   }
   airband_adc_clock_status();
}

function airband_adc_clock_cb(path, idx, first)
{
   if (!first) {
      adm.airband_adc_clock = +idx;
      admin_select_cb(path, idx, first);
   }
   airband_adc_clock_status();
}

function server_enabled_cb(path, idx, first)
{
	idx = +idx;
	var enabled = (idx == 0);
	//console.log('server_enabled_cb: first='+ first +' enabled='+ enabled);

	if (!first) {
		ext_send('SET server_enabled='+ (enabled? 1:0));
	}
	
	admin_bool_cb(path, enabled, first);
}

function wf_share_enabled_cb(path, idx, first)
{
	idx = +idx;
	var enabled = (idx == 0);
	//console.log('server_enabled_cb: first='+ first +' enabled='+ enabled);

	admin_bool_cb(path, enabled, first);
}

function wf_narrowband_enabled_cb(path, idx, first)
{
   idx = +idx;
	var enabled = (idx == 0);
	//console.log('server_enabled_cb: first='+ first +' enabled='+ enabled);
	
	admin_bool_cb(path, enabled, first);
}

function airband_switch_cb(path, idx, first)
{
	idx = +idx;
	var enabled = (idx == 0);
	console.log('airband_switch_cb: first='+ first +' enabled='+ enabled);
   if (!first) adm.airband = enabled;
	
	admin_bool_cb(path, enabled, first);

   if (enabled) {
      var effective = airband_adc_clock_effective(
         isNumber(adm.airband_adc_clock)? +adm.airband_adc_clock : 0, +adm.snd_rate);
	   admin_float_cb("freq_offset", effective? 110592 : 98304, first, [0,3]);
   } else {
      admin_float_cb("freq_offset", "0", first, [0,3]);
   }
	//console.log('### config_freq_offset '+ path +'='+ val +' cfg.freq_offset='+ cfg.freq_offset);
	kiwi_set_freq_offset(cfg.freq_offset);
   airband_adc_clock_status();
}

function control_user_kick_cb(id, idx)
{
	ext_send('SET user_kick=-1');
}

function control_snr_measure_cb(id, idx)
{
	ext_send('SET snr_meas');
}

function reason_cb(path, val)
{
	w3_string_set_cfg_cb(path, val);
	w3_el('id-reason-disabled-preview').innerHTML = admin_preview_status_box('disabled_preview_2', cfg.reason_disabled);
	w3_el('id-reason-kicked-preview').innerHTML = admin_preview_status_box('kicked_preview_2', cfg.reason_kicked);
}

var pending_restart = false;
var pending_reboot = false;
var pending_power_off = false;
var control_confirm_cb_func = null;

function control_confirm_show(msg, cb_func)
{
   control_confirm_cb_func = cb_func;
   w3_innerHTML('id-confirm-msg', '<h5>'+ msg +'</h5>');
	w3_show_block('id-confirm');
}

function control_restart_cb()
{
	pending_restart = true;
	control_confirm_show('Really restart?');
}

function control_reboot_cb()
{
	pending_reboot = true;
	control_confirm_show('Really reboot?');
}

function control_confirm_cb()
{
	if (pending_restart) {
		admin_restart_now_cb();
	} else
	if (pending_reboot) {
		admin_reboot_now_cb();
	} else
	if (pending_power_off) {
		ext_send('SET power_off');
		wait_then_reload_page(0, 'Powering off OpenSDR');
	} else {
	   w3_call(control_confirm_cb_func);
	}
}

function control_confirm_cancel_cb()
{
	w3_hide('id-confirm');
}


////////////////////////////////
// connect
////////////////////////////////

var connect = {
   focus: 0,
   timeout: null
};

// REMEMBER: cfg.server_url is what's used in registration
// cfg.sdr_hu_dom_sel is just the selector of connect_dom_sel (e.g. cfg.sdr_hu_dom_sel == connect_dom_sel.NAM)
// Both these are cfg parameters stored in kiwi.json, so don't get confused.

// cfg.{sdr_hu_dom_sel(num), sdr_hu_dom_name(str), sdr_hu_dom_ip(str), server_url(str)}

var connect_dom_sel = { NAM:0, DUC:1, PUB:2, SIP:3, REV:4 };
var duc_update_i = { 0:'5 min', 1:'10 min', 2:'15 min', 3:'30 min', 4:'60 min' };
var duc_update_v = { 0:5, 1:10, 2:15, 3:30, 4:60 };

function connect_html()
{
   // remove old references to yourname.example.com so empty field message shows
   if (ext_get_cfg_param('server_url') == 'yourname.example.com')
      ext_set_cfg_param('cfg.server_url', '', EXT_SAVE);
   if (ext_get_cfg_param('sdr_hu_dom_name') == 'yourname.example.com')
      ext_set_cfg_param('cfg.sdr_hu_dom_name', '', EXT_SAVE);

   var ci = 0;
   var s1 =
		w3_div('w3-valign',
			'<header class="ui-admin-warning"><h5>' +
			'If you are not able to make an incoming connection from the Internet to your SDR because ' +
			'of problems <br> with your router or Internet Service Provider (ISP) then please consider using' +
         '<a href="https://github.com/gojdaAE/opensdr" target="_blank">OpenSDR documentation</a>' +
			'</h5></header>'
		) +
		
      '<hr>' +
      w3_divs('w3-container/w3-tspace-8',
         w3_label('w3-bold', 'What domain name or IP address will people use to connect to your OpenSDR?<br>' +
            'This address will be used for external links and sharing.<br>' +
            'Click one of the five options below and enter any additional information:<br><br>'),
         
         // (n/a anymore) w3-static because w3-sidenav does a position:fixed which is no good here at the bottom of the page
         // w3-left to get float:left to put the input fields on the right side
         // w3-sidenav-full-height to match the height of the w3_input() on the right side
		   w3_sidenav('id-admin-nav-dom w3-margin-R-16 w3-restart',
		      w3_nav(admin_colors[ci++] +' w3-border', 'Domain Name', 'connect_dom_nam', 'connect_dom_nam', (cfg.sdr_hu_dom_sel == connect_dom_sel.NAM)),
		      w3_nav(admin_colors[ci++] +' w3-border', 'DUC Domain', 'connect_dom_duc', 'connect_dom_duc', (cfg.sdr_hu_dom_sel == connect_dom_sel.DUC)),
		      w3_nav(admin_colors[ci++] +' w3-border', 'Reverse Proxy', 'connect_dom_rev', 'connect_dom_rev', (cfg.sdr_hu_dom_sel == connect_dom_sel.REV)),
		      w3_nav(admin_colors[ci++] +' w3-border', 'Public IP', 'connect_dom_pub', 'connect_dom_pub', (cfg.sdr_hu_dom_sel == connect_dom_sel.PUB)),
		      w3_nav(admin_colors[ci++] +' w3-border', 'Specified IP', 'connect_dom_sip', 'connect_dom_sip', (cfg.sdr_hu_dom_sel == connect_dom_sel.SIP))
		   ),
		   
		   w3_divs('w3-padding-L-16/w3-padding-T-1',
            w3_div('w3-show-inline-block|width:70%;', w3_input_get('', '', 'sdr_hu_dom_name', 'connect_dom_name_cb', '',
               'Enter domain name that you will point to public IP address, e.g. sdr.my_domain.com (don\'t include port number)')),
            w3_div('id-connect-duc-dom w3-padding-TB-8 ui-admin-connect-source'),
            w3_div('id-connect-rev-dom w3-padding-TB-8 ui-admin-connect-source'),
            w3_div('id-connect-pub-ip w3-padding-TB-8 ui-admin-connect-source'),
            w3_div('w3-show-inline-block|width:70%;', w3_input_get('', '', 'sdr_hu_dom_ip', 'connect_dom_ip_cb', '',
               'Enter known public IP address (don\'t include port number or use a local ip address)'))
         ),
         
		   w3_div('w3-margin-T-16', 
            w3_label('id-connect-url-text-label w3-show-inline-block w3-margin-R-16 w3-text-teal') +
			   w3_div('id-connect-url w3-show-inline-block ui-admin-connect-value')
         )
      );

   var s2 =
		'<hr>' +
      w3_div('w3-container w3-text-teal|width:80%',
         w3_input_get('', 'Next SDR URL redirect', 'adm.url_redirect', 'w3_url_set_cfg_cb'),
         w3_div('w3-text-black',
            'Use this setting to get multiple SDRs to respond to a single URL.<br>' +
            'When all the channels of this SDR are busy further connection attempts ' +
            'will be redirected to the above URL.<br>' +
            'Example: Your SDR is known as "mysdr.com:8073". ' +
            'Configure another SDR to use port 8074 and be known as "mysdr.com:8074".<br>' +
            'On the port 8073 SDR set the above field to "http://mysdr.com:8074".<br>' +
            'On the port 8074 SDR leave the above field blank.<br>' +
            'Configure the port 8074 SDR as normal (i.e. router port open, dynamic DNS, proxy etc.)<br><br>' +
            '<b>CAUTION:</b> Do not create a cycle by redirecting SDRs like: A -> B -> A &nbsp;' +
            'Always create a chain that stops redirecting at the end: A -> B <br>' +
            'This prevents the browser from going into a loop when all channels on all SDRs are full.'
         )
		);

   var s3 =
		'<hr>' +
		w3_div('ui-admin-duc',
         w3_div('ui-admin-duc-guide',
            '<strong>Setup guide</strong>' +
            '<span>Configure a noip.com DDNS key before enabling the update client. ' +
            '<a href="https://github.com/gojdaAE/opensdr" target="_blank">OpenSDR GitHub</a>.</span>'
         ),

         w3_div('ui-admin-duc-group',
            w3_div('ui-admin-duc-group-heading',
               w3_div('', 'No-IP account'),
               w3_div('', 'Credentials and hostname associated with your DDNS key')
            ),
            w3_div('ui-admin-duc-fields',
               w3_input_get('', 'Username or email', 'adm.duc_user', 'w3_string_set_cfg_cb', '', 'required'),
               w3_input_get('', 'Password', 'adm.duc_pass', 'w3_string_set_cfg_cb', '', 'required'),
               w3_div('ui-admin-duc-host',
                  w3_input_get('', 'Host', 'adm.duc_host', 'connect_DUC_host_cb', '', 'required')
               )
            )
         ),

         w3_div('ui-admin-duc-group',
            w3_div('ui-admin-duc-group-heading',
               w3_div('', 'Update client'),
               w3_div('', 'Choose the refresh interval and control the local DUC process')
            ),
            w3_div('ui-admin-duc-controls',
               w3_div('ui-admin-duc-control',
                  w3_switch_label('', 'Enable at startup', 'Yes', 'No', 'adm.duc_enable', adm.duc_enable,
                     'connect_DUC_enabled_cb')
               ),
               w3_div('ui-admin-duc-control',
                  w3_select('w3-width-auto', 'Update interval', '', 'adm.duc_update', adm.duc_update,
                     duc_update_i, 'admin_select_cb')
               )
            ),
            w3_div('ui-admin-duc-action',
               w3_button('w3-aqua', 'Start or restart DUC', 'connect_DUC_start_cb'),
               w3_div('', 'Run this after changing the credentials or hostname to test the new settings.')
            )
         ),

         w3_div('ui-admin-duc-status',
            w3_div('', 'Status'),
				w3_div('id-net-duc-status w3-text-black w3-background-pale-aqua', '')
			),
		);

   var s4 =
      '<hr>' +
      w3_divs('/w3-tspace-8',
         w3_div('w3-container w3-valign',
            '<header class="ui-admin-warning"><h6>' +
            'Please read these instructions before use: ' +
            '<a href="https://github.com/gojdaAE/opensdr" target="_blank">OpenSDR documentation</a>' +
            '</h6></header>'
         ),

         w3_text('id-proxy-menu w3-margin-left w3-valign w3-nopad w3-width-min w3-red w3-hide',
            'When adding or making changes to the proxy user key or host name fields <br>' +
            'you must click the re-register button below AND select "Reverse proxy" <br>' +
            'in the menu at the top of the page.'
         ),

			w3_col_percent('w3-text-teal/w3-container',
			   w3_div('w3-text-teal w3-bold', 'Reverse proxy configuration'), 50,
				w3_div('id-proxy-hdr w3-text-teal w3-bold w3-center w3-light-grey',
				   'Proxy information for '+ admin.proxy_host), 50
			),
			
			w3_col_percent('w3-text-teal/w3-container',
				w3_div(), 50,
				w3_input_get('', 'User key (see instructions)', 'adm.rev_user', 'connect_rev_user_cb', '', 'required'
				), 50
			),
			
			w3_col_percent('w3-text-teal/w3-container',
				w3_div('w3-center w3-tspace-8',
					w3_button('w3-aqua', 'Click to (re)register', 'connect_rev_register_cb'),
					w3_div('w3-text-black',
						'After changing user key or<br>host name click to register proxy.'
					)
				), 50,
				
			w3_div('',
               w3_div('w3-show-inline-block|width:60%;',
                  w3_input_get('', "Host name: a-z, 0-9, -, _<br>(all lower case, see instructions)",
                     'adm.rev_host', 'connect_rev_host_cb', '', 'required'
                  )
               ) +
               w3_div('id-connect-proxy_server w3-margin-L-8 w3-show-inline-block')
            ), 50
			),
			
			w3_div('w3-container',
            w3_label('w3-show-inline-block w3-margin-R-16 w3-text-teal', 'Status:') +
				w3_div('id-connect-rev-status w3-show-inline-block w3-text-black w3-background-pale-aqua', '')
			),

         w3_half('w3-margin-top w3-margin-bottom w3-text-teal', 'w3-container',
            w3_div('w3-restart',
               w3_input_get('id-proxy-server', 'Proxy server hostname', 'adm.proxy_server', 'connect_proxy_server_cb'),
               w3_div('w3-text-black',
                  'Change <b>only</b> if you have implemented a private proxy server. <br>' +
                  'Set to '+ dq(admin.proxy_host) +' for the default proxy service.'
               )
            ),
            w3_div()
         )
		) +
		'<hr>';

   var content =
      admin_page_header('CONNECTIVITY', 'Internet access',
         'Choose the public address for this receiver and configure failover, dynamic DNS or reverse proxy access.') +
      '<div class="ui-admin-section-grid">' +
         admin_section('Public address', 'Select the address listeners use to reach this receiver', s1,
            'ui-admin-section-wide') +
         admin_section('Busy-server redirect', 'Send new listeners to another receiver when all channels are occupied', s2,
            'ui-admin-section-wide') +
         admin_section('Dynamic DNS', 'Keep a noip.com hostname synchronized with the public address', s3) +
         admin_section('Reverse proxy', 'Reach the receiver when direct inbound connections are unavailable', s4) +
      '</div>';
	return w3_div('id-connect w3-text-teal w3-hide ui-admin-connect', content);
}

function connect_focus()
{
   connect.focus = 1;
   connect_update_url();
   w3_el('id-proxy-hdr').innerHTML = 'Proxy information for '+ adm.proxy_server;
   ext_send('SET DUC_status_query');
	
   w3_hide('id-proxy-menu');
	if (cfg.sdr_hu_dom_sel == connect_dom_sel.REV)
	   ext_send('SET rev_status_query');
}

function connect_blur()
{
   connect.focus = 0;
}

function connect_update_url()
{
   var ok, value_class;
   
   ok = (adm.duc_host && adm.duc_host != '');
   value_class = ok? ' ui-admin-connect-value-ready' : ' ui-admin-connect-value-missing';
	w3_el('id-connect-duc-dom').innerHTML =
      w3_div('ui-admin-connect-source-label', 'Use domain name from DUC configuration below:') +
	   w3_div('ui-admin-connect-value'+ value_class, ok? adm.duc_host : '(none currently set)');

   ok = (adm.rev_host && adm.rev_host != '');
   value_class = ok? ' ui-admin-connect-value-ready' : ' ui-admin-connect-value-missing';
   var rev_host_fqdn = ok? (adm.rev_host +'.'+ adm.proxy_server) : '(none currently set)';
	w3_el('id-connect-rev-dom').innerHTML =
      w3_div('ui-admin-connect-source-label', 'Use domain name from reverse proxy configuration below:') +
	   w3_div('ui-admin-connect-value'+ value_class, rev_host_fqdn);
	w3_el('id-connect-proxy_server').innerHTML = '.'+ adm.proxy_server;

   ok = config_net.pub_ip;
   value_class = ok? ' ui-admin-connect-value-ready' : ' ui-admin-connect-value-missing';
	w3_el('id-connect-pub-ip').innerHTML =
      w3_div('ui-admin-connect-source-label', 'Public IP address detected by:') +
	   w3_div('ui-admin-connect-value'+ value_class, ok? config_net.pub_ip : '(no public IP address detected)');

   var host = decodeURIComponent(cfg.server_url);
   var host_and_port = host;
   
   //console.log('connect_update_url: sdr_hu_dom_sel='+ cfg.sdr_hu_dom_sel +' REV='+ connect_dom_sel.REV +' host='+ host_and_port +' port_ext='+ adm.port_ext);

   if (cfg.sdr_hu_dom_sel != connect_dom_sel.REV) {
      host_and_port += ':'+ adm.port_ext;
      w3_set_label('Based on above selection, and external port from Network tab, the URL to connect to your SDR is:', 'connect-url-text');
   } else {
      // using proxy
      if (admin.proxy_port != 80) {
         host_and_port += ':'+ admin.proxy_port;
         if (adm.port_ext != admin.proxy_port)
            host_and_port += ' (proxy always uses port '+ admin.proxy_port +' even though your external port is '+ adm.port_ext +')';
      }
      w3_set_label('Based on the above selection the URL to connect to your SDR is:', 'connect-url-text');
   }

   ok = (host != '');
   w3_remove_then_add_cond('id-connect-url', ok,
      'ui-admin-connect-value-ready', 'ui-admin-connect-value-missing');
   w3_el('id-connect-url').innerHTML = ok? ('http://'+ host_and_port) : '(incomplete information)';
}

function connect_dom_nam_focus()
{
   console.log('connect_dom_nam_focus server_url='+ cfg.sdr_hu_dom_name);
	ext_set_cfg_param('cfg.server_url', cfg.sdr_hu_dom_name, EXT_NO_SAVE);
	ext_set_cfg_param('cfg.sdr_hu_dom_sel', connect_dom_sel.NAM, EXT_SAVE);
	connect_update_url();
}

function connect_dom_duc_focus()
{
   console.log('connect_dom_duc_focus server_url='+ adm.duc_host);
	ext_set_cfg_param('cfg.server_url', adm.duc_host, EXT_NO_SAVE);
	ext_set_cfg_param('cfg.sdr_hu_dom_sel', connect_dom_sel.DUC, EXT_SAVE);
	connect_update_url();
}

function connect_dom_rev_focus()
{
   var dom = (adm.rev_host == '')? '' : (adm.rev_host +'.'+ adm.proxy_server);
   console.log('connect_dom_rev_focus server_url='+ dom);
	ext_set_cfg_param('cfg.server_url', dom, EXT_NO_SAVE);
	ext_set_cfg_param('cfg.sdr_hu_dom_sel', connect_dom_sel.REV, EXT_SAVE);
	connect_update_url();
}

function connect_dom_pub_focus()
{
   console.log('connect_dom_pub_focus server_url='+ config_net.pub_ip);
	ext_set_cfg_param('cfg.server_url', config_net.pub_ip, EXT_NO_SAVE);
	ext_set_cfg_param('cfg.sdr_hu_dom_sel', connect_dom_sel.PUB, EXT_SAVE);
	connect_update_url();
}

function connect_dom_sip_focus()
{
   console.log('connect_dom_sip_focus server_url='+ cfg.sdr_hu_dom_ip);
	ext_set_cfg_param('cfg.server_url', cfg.sdr_hu_dom_ip, EXT_NO_SAVE);
	ext_set_cfg_param('cfg.sdr_hu_dom_sel', connect_dom_sel.SIP, EXT_SAVE);
	connect_update_url();
}

function connect_dom_name_cb(path, val, first)
{
	connect_remove_port_and_local_ip(path, val, first, { if_ip:1 });
   if (cfg.sdr_hu_dom_sel == connect_dom_sel.NAM)     // if currently selected option update the value
      connect_dom_nam_focus();
}

function connect_dom_ip_cb(path, val, first)
{
	connect_remove_port_and_local_ip(path, val, first, { always:1 });
   if (cfg.sdr_hu_dom_sel == connect_dom_sel.SIP)     // if currently selected option update the value
      connect_dom_sip_focus();
}

function connect_remove_port_and_local_ip(el, s, first, check_ip)
{
	var state = { bad:0, number:1, alpha:2, remove:3 };
	var st = state.bad;
	
	s = s.replace('http://', '').replace('https://', '');
	var sl = s.length;
	
	for (var i = sl-1; i >= 0; i--) {
		var c = s.charAt(i);
		if (c >= '0' && c <= '9') {
			st = state.number;
			continue;
		}
		if (c == ':') {
			if (st == state.number)
				st = state.remove;
			break;
		}
		st = state.alpha;
		if (c == ']')
		   break;      // start of escaped ipv6 with embedded ':'s
	}
	
	if (st == state.remove) {
		s = s.substr(0,i);
	}
	
	if (check_ip['always'] && kiwi_inet4_d2h(s, true) == null) s = '';
	
	// only check for local ip if entry is a valid ip to begin with (i.e. allows domain name)
	if (check_ip['if_ip'] && kiwi_inet4_d2h(s, false) != null) {
	   if (kiwi_inet4_d2h(s, true) == null) s = '';
	}
	
	w3_string_set_cfg_cb(el, s, first);
	admin_set_decoded_value(el);
}


// DUC

function connect_DUC_enabled_cb(path, idx, first)
{
	idx = +idx;
	var enabled = (idx == 0);
	//console.log('connect_DUC_enabled_cb: first='+ first +' enabled='+ enabled);

	if (!first) {
		//?(enabled? 1:0);
	}
	
	admin_bool_cb(path, enabled, first);
}

function connect_DUC_start_cb(id, idx)
{
	// decode stored json values because we recode below to encode spaces of composite string
	var s = '-u '+ sq(decodeURIComponent(adm.duc_user)) +' -p '+ sq(decodeURIComponent(adm.duc_pass)) +
	   ' -U '+ duc_update_v[adm.duc_update];
	console.log('start DUC: '+ s);
	w3_innerHTML('id-net-duc-status', w3_icon('', 'fa-refresh fa-spin', 24) + '&nbsp; Getting status from DUC server...');
	ext_send('SET DUC_start args='+ encodeURIComponent(s));
}

function connect_DUC_host_cb(path, val, first)
{
   w3_string_set_cfg_cb(path, val, first);
   if (cfg.sdr_hu_dom_sel == connect_dom_sel.DUC)     // if currently selected option update the value
      connect_dom_duc_focus();
   else
      connect_update_url();
}

function connect_DUC_status_cb(status)
{
	status = +status;
	console.log('DUC_status='+ status);
	var s;
	
	switch (status) {
		case 0:   s = 'DUC started successfully'; break;
		case 100: s = 'Incorrect username or password'; break;
		case 101: s = 'No hosts defined on your account at noip.com; please correct and retry'; break;
		case 102: s = 'Please specify a host'; break;
		case 103: s = 'Host given isn\'t defined on your account at noip.com; please correct and retry'; break;
		case 300: s = 'DUC start failed'; break;
		case 301: s = 'DUC enabled and running'; break;
		default:  s = 'DUC internal error: '+ status; break;
	}
	
	w3_innerHTML('id-net-duc-status', s);
}


// reverse proxy

function connect_rev_usage()
{
   w3_show('id-proxy-menu');
   w3_scrollDown('id-kiwi-container');
}

function connect_rev_register_cb(id, idx)
{
   if (adm.rev_user == '' || adm.rev_host == '')
      return connect_rev_status_cb(100);
   
   connect_rev_usage();
   kiwi_clearTimeout(connect.timeout);
	w3_innerHTML('id-connect-rev-status', w3_icon('', 'fa-refresh fa-spin', 24) + '&nbsp; Getting status from proxy server...');
	var s = 'user='+ adm.rev_user +' host='+ adm.rev_host;
	console.log('start rev: '+ s);
	ext_send('SET rev_register '+ s);
}

function connect_rev_user_cb(path, val, first)
{
   connect_rev_usage();
   w3_clearInnerHTML('id-connect-rev-status');
   w3_string_set_cfg_cb(path, val, first);
}

function connect_rev_host_cb(path, val, first)
{
   connect_rev_usage();
   w3_clearInnerHTML('id-connect-rev-status');
   w3_string_set_cfg_cb(path, val, first);
   if (cfg.sdr_hu_dom_sel == connect_dom_sel.REV)     // if currently selected option update the value
      connect_dom_rev_focus();
   else
      connect_update_url();
}

function connect_rev_status_cb(status)
{
   if (!connect.focus) return;
	status = +status;
	console.log('rev_status='+ status);
	var s;
	
	if (status >= 0 && status <= 99 && cfg.sdr_hu_dom_sel == connect_dom_sel.REV) {
      connect_dom_rev_focus();
   }
	
	switch (status) {
		case   0: s = 'Existing account, registration successful'; break;
		case   1: s = 'New account, registration successful'; break;
		case   2: s = 'Updating host name, registration successful'; break;
		case 100: s = 'User key or host name field blank'; break;
		case 101: s = 'User key invalid. Check your proxy configuration in OpenSDR docs (github.com/gojdaAE/opensdr).'; break;
		case 102: s = 'Host name already in use; please choose another and retry'; break;
		case 103: s = 'Invalid characters in user key or host name field (use a-z, 0-9, -, _)'; break;
		case 200: s = 'Reverse proxy enabled and running'; break;
		case 201: s = 'Reverse proxy enabled and pending'; break;
		case 900: s = 'Problem contacting proxy server; please check Internet connection'; break;
		case 901: s = 'Proxy server returned invalid status data?'; break;
		default:  s = 'Reverse proxy internal error: '+ status; break;
	}
	
	w3_innerHTML('id-connect-rev-status', s);
	
	// if pending keep checking
	if (status == 201) {
	   connect.timeout = setTimeout(function() { ext_send('SET rev_status_query'); }, 5000);
	}
}

function connect_proxy_server_cb(path, val)
{
   val = val.trim();
   if (val == '') {
      val = 'proxy.rx-888.com';
      w3_set_value('id-proxy-server', val);
   }
	w3_string_set_cfg_cb(path, val);
	connect_update_url();
}


////////////////////////////////
// all in admin_sdr.js
// config
// webpage
// public
// dx
////////////////////////////////


////////////////////////////////
// update
//		auto reload page when build finished?
////////////////////////////////

function update_html()
{
   var update_channel = adm.update_channel !== false;
   var header =
      '<header class="ui-admin-page-header ui-admin-update-header">' +
         '<div><span>SOFTWARE</span><h2>Updates</h2>' +
            '<p>Keep this receiver current with the latest software release.</p>' +
            '<div id="id-update-last-check" class="ui-admin-update-last-check">Last checked: Not checked yet</div></div>' +
         w3_button_path('w3-aqua', 'id-update-primary-action', 'Check for updates',
            'update_primary_cb') +
      '</header>';

   var status =
      w3_div('id-update-progress ui-admin-update-progress w3-hide',
         '<div><i></i></div><span id="id-update-progress-text"></span>') +
      w3_div('id-msg-update w3-container');

   var result = w3_div('id-update-result-row w3-hide',
      admin_section('Available update', 'Version and change log for the latest release',
         w3_div('id-update-result'), 'ui-admin-section-wide'));

   var settings =
      admin_section('Update settings', 'Choose the release channel and automatic update behavior',
         w3_div('ui-admin-update-policy',
            w3_div('ui-admin-update-policy-row',
               w3_switch_label('w3-label-inline w3-label-left', 'Release channel',
                  'Alpha', 'Stable', 'adm.update_channel', update_channel, 'update_channel_cb') +
               w3_switch_label('w3-label-inline w3-label-left', 'Auto download',
                  'On', 'Off', 'adm.update_check', adm.update_check, 'admin_radio_YN_cb') +
               w3_switch_label('w3-label-inline w3-label-left', 'Auto install',
                  'On', 'Off', 'adm.update_install', adm.update_install, 'admin_radio_YN_cb')
            ) +
            w3_div('ui-admin-update-policy-note',
               'Updates are fetched from GitHub Releases (github.com/gojdaAE/opensdr). ' +
               'Stable checks latest release; Alpha also includes pre-releases. Config and opensdr.conf are preserved.')
         ),
         'ui-admin-section-wide');

   var content =
      header +
      '<div class="ui-admin-section-grid">' +
         admin_section('Update status', 'Current update activity', status, 'ui-admin-section-wide') +
         result +
         settings +
         admin_section('GitHub releases',
            'Browse and install or roll back to any published OpenSDR release from GitHub.',
            w3_button_path('w3-aqua', 'id-update-previous-releases', 'Load GitHub Releases',
               'update_previous_releases_cb') +
            w3_div('id-release-picker ui-admin-release-picker w3-margin-T-16 w3-hide'),
            'ui-admin-section-wide') +
      '</div>';
   setTimeout(function() { ext_send('SET update_status'); }, 0);
	return w3_div('id-update w3-hide ui-admin-update', content);
}

var update_primary_mode = 'check';

function update_primary_set(mode)
{
   var action = w3_el('id-update-primary-action');
   if (!action) return;
   update_primary_mode = mode;
   action.disabled = (mode == 'checking' || mode == 'installing' || mode == 'restarting');
   action.textContent = ({
      check: 'Check for updates',
      checking: 'Checking for updates',
      install: 'Install',
      installing: 'Installing',
      restart: 'Restart',
      restarting: 'Restarting'
   })[mode] || 'Check for updates';
}

function update_progress(show, message)
{
   var progress = w3_el('id-update-progress');
   if (!progress) return;
   if (show) w3_show_block(progress);
   else w3_hide(progress);
   w3_innerHTML('id-update-progress-text', message || '');
}

function update_result_progress(message)
{
   var progress = w3_el('id-update-result-progress');
   if (progress)
      progress.innerHTML = update_escape_html(message || '');
}

function update_last_check_age(last_check, now)
{
   var checked_ms = Number(last_check) * 1000;
   if (!isFinite(checked_ms)) return 'Unknown';

   var elapsed = Math.max(0, Math.floor(((now === undefined)? Date.now() : now) - checked_ms) / 1000);
   var amount, unit;
   if (elapsed < 60) return 'just now';
   if (elapsed < 60 * 60) {
      amount = Math.floor(elapsed / 60);
      unit = 'minute';
   } else
   if (elapsed < 24 * 60 * 60) {
      amount = Math.floor(elapsed / (60 * 60));
      unit = 'hour';
   } else {
      amount = Math.floor(elapsed / (24 * 60 * 60));
      unit = 'day';
   }
   return amount +' '+ unit + (amount == 1? '' : 's') +' ago';
}

function update_channel_cb(path, idx, first)
{
   admin_radio_YN_cb(path, idx, first);
   if (first) return;

   update_primary_set('checking');
   update_progress(true, 'Checking for updates');
   w3_innerHTML('id-msg-update', '');
   ext_send_after_cfg_save('SET force_check=1 force_build=0');
}

function update_primary_cb()
{
   if (update_primary_mode == 'check') {
      update_primary_set('checking');
      update_progress(true, 'Checking for updates');
      w3_innerHTML('id-msg-update', '');
      ext_send('SET force_check=1 force_build=0');
   } else
   if (update_primary_mode == 'install') {
      update_primary_set('installing');
      update_progress(false);
      update_result_progress('Preparing installation');
      w3_innerHTML('id-msg-update', '');
      ext_send('SET force_check=1 force_build=1 force_reboot=0');
   } else
   if (update_primary_mode == 'restart') {
      update_primary_set('restarting');
      update_progress(false);
      ext_send('SET restart');
      wait_then_reload_page(10, 'Restarting OpenSDR');
   }
}

function update_status_cb(status)
{
   if (!w3_el('id-update-primary-action')) return;
   if (status.last_check)
      w3_innerHTML('id-update-last-check', 'Last checked: '+ update_last_check_age(status.last_check));

   if (status.message) {
      update_result_progress(status.message);
      if (status.message.indexOf('Update installed.') == 0) {
         update_progress(false);
         ext_send('SET update_status');
      } else
      if (update_primary_mode == 'checking') {
         update_progress(true, status.message);
      } else {
         update_progress(false);
      }
      return;
   }

   if (status.restart_required) {
      update_primary_set('restart');
      update_progress(false);
      update_result_progress('Installed. Restart required to activate this release.');
      return;
   }

   if (status.fail_reason) {
      update_primary_set('check');
      update_progress(false);
      return;
   }

   var update_available = status.pmaj > status.vmaj ||
      (status.pmaj == status.vmaj && status.pmin > status.vmin);
   var result_row = w3_el('id-update-result-row');
   var result = w3_el('id-update-result');
   if (update_available && result_row && result) {
      var changes_html = status.release_changes ? kiwi_render_changelog_md(status.release_changes) : '';
      result.innerHTML =
         '<div><b>Installed version:</b> '+ kiwi_fmt_ver(status.vmaj, status.vmin) +'</div>' +
         '<div><b>New version:</b> '+ kiwi_fmt_ver(status.pmaj, status.pmin) +
         (status.release_date? ' — '+ update_escape_html(status.release_date) : '') +'</div>' +
         (status.release_filename? '<div>'+ update_escape_html(status.release_filename) +'</div>' : '') +
         '<div id="id-update-result-progress" class="ui-admin-update-result-progress">Ready to install</div>' +
         (changes_html? '<h4>Changes</h4>'+ changes_html : '');
      w3_show_block(result_row);
      update_primary_set('install');
   } else {
      if (result_row) w3_hide(result_row);
      update_primary_set('check');
      if (status.release_date)
         w3_innerHTML('id-msg-update',
            'No new updates. This receiver is running the same or newer software than the latest available release.');
   }
   update_progress(false);
}

var update_release_catalog = {};
var update_selected_release_id = null;

function update_escape_html(value)
{
   return String(value).replace(/&/g, '&amp;').replace(/</g, '&lt;')
      .replace(/>/g, '&gt;').replace(/"/g, '&quot;').replace(/'/g, '&#39;');
}

function update_previous_releases_cb(id, idx)
{
   var picker = w3_el('id-release-picker');
   if (!picker) return;
   w3_show_block(picker);
   if (picker.dataset.loaded == 'true') return;
   picker.innerHTML = w3_icon('', 'fa-refresh fa-spin', 20) + ' Loading cached releases...';
   ext_send('SET release_list');
}

function update_release_list_cb(response)
{
   var picker = w3_el('id-release-picker');
   if (!picker) return;
   if (!response || response.error || !response.releases) {
      picker.innerHTML = '<span class="w3-text-red">'+
         update_escape_html(response?.error || 'Unable to retrieve release list.') +'</span>';
      return;
   }

   var local = Array.isArray(response.local)? response.local : [];
   update_release_catalog = {};
   var ids = Object.keys(response.releases).filter(function(id) {
      var release = response.releases[id];
      if (!release || !Array.isArray(release.downloads) || !release.downloads.length)
         return false;
      release.local = local.includes(release.downloads[0].filename);
      update_release_catalog[id] = release;
      return /^[A-Za-z0-9._-]+$/.test(id);
   });

   if (!ids.length) {
      picker.innerHTML = '<span class="w3-text-red">No compatible OpenSDR releases found on GitHub.</span>';
      return;
   }

   picker.dataset.loaded = 'true';
   picker.innerHTML =
      '<div class="ui-admin-release-picker-content">' +
         '<div id="id-update-release-list" class="ui-admin-release-list" role="listbox" ' +
            'aria-label="Available releases"></div>' +
         '<div id="id-update-release-details" class="ui-admin-release-details"></div>' +
      '</div>' +
      '<div id="id-update-release-actions" class="ui-admin-release-actions">' +
         w3_div('ui-admin-update-action-buttons',
            '<button id="id-update-release-install" class="w3-button w3-aqua">Install</button>' +
            '<button id="id-update-release-reboot" class="w3-button w3-green">Install &amp; restart</button>') +
      '</div>';
   var list = w3_el('id-update-release-list');
   ids.forEach(function(id) {
      var release = update_release_catalog[id];
      var download = release.downloads[0];
      var card = document.createElement('button');
      card.type = 'button';
      card.className = 'ui-admin-release-card';
      card.dataset.releaseId = id;
      card.setAttribute('role', 'option');
      card.innerHTML =
         '<strong>'+ update_escape_html(release.date || id) +'</strong>' +
         '<span>'+ update_escape_html(download.filename || '') +'</span>' +
         (release.local? '<em>Cached locally</em>' : '<em>GitHub Release</em>');
      card.onclick = function() { update_release_select_cb(id); };
      list.appendChild(card);
   });
   w3_el('id-update-release-install').onclick = function() { update_release_install_cb(false); };
   w3_el('id-update-release-reboot').onclick = function() { update_release_install_cb(true); };
   update_release_select_cb(ids[0]);
}

function update_release_select_cb(release_id)
{
   var details = w3_el('id-update-release-details');
   if (!details) return;

   var id = release_id || update_selected_release_id;
   var release = update_release_catalog[id];
   var download = release?.downloads?.[0];
   if (!release || !download) {
      details.innerHTML = '<span class="w3-text-red">Selected release is unavailable.</span>';
      return;
   }

   update_selected_release_id = id;
   Array.from(w3_el('id-update-release-list').querySelectorAll('.ui-admin-release-card'))
      .forEach(function(card) {
         var selected = card.dataset.releaseId === id;
         card.classList.toggle('is-selected', selected);
         card.setAttribute('aria-selected', selected? 'true' : 'false');
      });

   var changes_html = (Array.isArray(release.changes) && release.changes.length)?
      kiwi_render_changelog_md(release.changes.join('\n')) : '';
   details.innerHTML =
      '<div><b>'+ update_escape_html(release.date || id) +'</b> — '+
         update_escape_html(download.filename || '') +'</div>' +
      (release.local? '<div class="ui-admin-release-local">Cached locally</div>' : '<div class="ui-admin-release-local">Will download from GitHub</div>') +
      changes_html;
}

function update_release_install_cb(reboot)
{
   if (!/^[A-Za-z0-9._-]+$/.test(update_selected_release_id || '')) return;
   ext_send('SET release_install date='+ update_selected_release_id +' reboot='+ (reboot? 1 : 0));
   w3_el('id-msg-update').innerHTML =
      w3_icon('', 'fa-refresh fa-spin', 24) + ' Installing release '+ update_escape_html(update_selected_release_id);
   if (reboot) wait_then_reload_page(15, 'Updating & restarting OpenSDR');
}

////////////////////////////////
// network
////////////////////////////////

var network = {
   auto_nat_color:   null,
   show_updating: true,
   
   ip_blacklist_file_base: 'downloads.rx-888.com/webconfig/ip_blacklist3.cjson',
   ip_blacklist_check_mtime: true,
};

function network_html()
{
	var s1 =
		'<hr>' +
		w3_div('id-net-reboot w3-container',
			w3_inline('w3-halign-space-between w3-margin-bottom w3-text-teal/',
			   w3_divs('w3-valign w3-flex-col w3-restart/w3-tspace-6',
					w3_input_get('', 'Internal port', 'adm.port', 'admin_int_cb'),
					w3_input_get('', 'External port', 'adm.port_ext', 'admin_int_cb')
				),
				w3_divs('id-net-ssl-vis w3-hide/ w3-center w3-restart',
					w3_switch_label_get_param('id-net-ssl w3-center', 'Enable HTTPS/SSL on<br>network connections?',
					   'Yes', 'No', 'adm.use_ssl', true, false, 'network_use_ssl_cb')
				)
			),
			w3_div('id-net-ssl-container w3-restart w3-hide',
            w3_inline('w3-halign-space-between w3-margin-bottom w3-text-teal/',
               w3_input_get('', 'Local port (HTTP)', 'adm.port_http_local', 'admin_int_cb')
            )
         )
		);
	
	var s2 =
		'<hr>' +
		w3_div('id-net-config w3-container');

      var s3 = '<hr>' +
      w3_third('w3-container w3-text-teal', 'w3-container',
            w3_div('',
               w3_text('w3-bold w3-text-teal', 'MQTT Configurations'),
               w3_text('w3-text-black w3-show-block', "Leave Server name blank to disable MQTT.<br> Have to restart server to take effect.")
            ),
            w3_div('w3-margin-B-8 w3-text-teal',
               w3_input_get('', 'MQTT Server', 'adm.mqtt_server', 'w3_string_set_cfg_cb', '', 'server name'),
               w3_input_get('', 'MQTT Port', 'adm.mqtt_port', 'w3_int_set_cfg_cb', '1899', ''),
            ),
            w3_div('w3-margin-B-8 w3-text-teal',
				   w3_input_get('', 'MQTT Username', 'adm.mqtt_user', 'w3_string_set_cfg_cb', '', 'mqtt user'),
				   w3_input_get('', 'MQTT Password', 'adm.mqtt_password', 'w3_string_set_cfg_cb', '', 'mqtt password')
            )
      );

   var s4 =
		'<hr>' +
      w3_div('w3-container w3-text-teal',
         w3_inline('w3-valign w3-halign-space-between/',
            w3_div('',
               w3_text('w3-bold w3-text-teal', 'IP address blacklist'),
               w3_text('w3-text-black w3-show-block',
                  'IP addresses/ranges listed here are blocked from accessing your SDR.<br>' +
                  'Use CIDR notation for ranges, e.g. "1.2.3.0/24" is netmask "255.255.255.0".'
               )
            ),
            w3_switch_label('w3-center w3-margin-B-24', 'Prevent multiple connections<br>from the same IP address?',
               'Yes', 'No', 'adm.no_dup_ip', adm.no_dup_ip, 'admin_radio_YN_cb')
         ),
         
         w3_inline('w3-valign w3-margin-top/', 
            w3_text('w3-text-teal', 'Blacklist status:'),
            w3_div('id-ip-blacklist-status w3-margin-left w3-text-black w3-background-pale-aqua', '')
         ),
         
         w3_textarea_get_param('w3-margin-T-16//w3-input-any-change|width:100%',
            w3_div('w3-flex',
               w3_text('w3-bold  w3-text-teal', 'Local blacklist (writeable)'),
               w3_text('w3-text-black w3-margin-left',
                  'Press enter(return) key while positioned at end of text to submit data.<br>' +
                  'Always add whitelist entries ("+" character before ip address) after corresponding ip range, ' +
                  'e.g. 1.2.3.0/24 +1.2.3.22'
               )
            ),
            'adm.ip_blacklist_local', 8, 100, 'network_user_blacklist_cb', ''
         )
      ) +
      '<hr>';

   var content =
      admin_page_header('CONNECTIVITY', 'Network',
         'Configure receiver ports, active network interface, MQTT and IP access controls.') +
      '<div class="ui-admin-section-grid">' +
         admin_section('Ports', 'Configure internal and external listening ports', s1,
            'ui-admin-section-wide') +
         admin_section('Active interface', 'Detected local network addressing', s2,
            'ui-admin-section-wide') +
         admin_section('MQTT', 'Publish receiver information to an MQTT broker', s3) +
         admin_section('Access controls', 'Manage duplicate connections and local IP blacklist', s4,
            'ui-admin-section-wide') +
      '</div>';
	return w3_div('id-network w3-hide ui-admin-network', content);
}

function network_ssl_container_init()
{
   var show = dbgUs;
   w3_hide2('id-net-ssl-vis', !show);

   var use_ssl = show && adm.use_ssl;
   var s = '';
   if (use_ssl) s = ' (HTTPS)';
   w3_innerHTML('id-adm.port-label', 'Internal port'+ s);
   w3_innerHTML('id-adm.port_ext-label', 'External port'+ s);
   w3_hide2('id-net-ssl-container', !use_ssl);
}

function network_use_ssl_cb(path, idx, first)
{
   if (first) return;
	var use_ssl = (+idx == 0);
	console.log('network_use_ssl_cb use_ssl='+ use_ssl);
   admin_bool_cb(path, use_ssl);
   network_ssl_container_init();
}

function network_download_button_cb(id, idx, first)
{
   if (first) return;
   w3_innerHTML('id-ip-blacklist-status', 'updating..'+ w3_icon('w3-margin-left', 'fa-refresh fa-spin', 24));
   //kiwi_ajax(network.ip_blacklist_file_SSL, 'network_download_blacklist_cb', 0, -2000);
   kiwi_ajax(network.ip_blacklist_file_SSL, 'network_download_blacklist_cb', 0, 10000);
}

function network_download_clear_cb(id, idx, first)
{
   network_ip_blacklist_cb('adm.ip_blacklist', '');
   w3_int_set_cfg_cb('adm.ip_blacklist_mtime', 0);
}

function network_user_blacklist_cb(path, val)
{
   //console.log('network_user_blacklist_cb val='+ val);
   network_ip_blacklist_cb('adm.ip_blacklist_local', val);
}

function network_download_blacklist_cb(bl)
{
   var fault = false;
   
   if (!bl) {
      console.log('network_download_blacklist_cb: bl='+ bl);
      fault = true;
   } else
   
   if (bl.AJAX_error) {
      console.log('network_download_blacklist_cb: '+ bl.AJAX_error);
      console.log(bl);
      fault = true;
   } else
   if (!isArray(bl)) {
      console.log('network_download_blacklist_cb: not array');
      console.log(bl);
      fault = true;
   }
   
   if (fault) {
      if (network.ip_blacklist_double_fault) {
         console.log('network_download_blacklist_cb: default blacklist fetch FAILED');
         console.log(bl);
         w3_innerHTML('id-ip-blacklist-status', 'download failed: could not contact rx-888.com or find default file');
         return;
      } else {
         w3_innerHTML('id-ip-blacklist-status', 'download failed, using default..'+ w3_icon('w3-margin-left', 'fa-refresh fa-spin', 24));
         network.show_updating = false;
      }
      
      // load the default blacklist if unable to contact rx-888.com
      var url = kiwi_url_origin() +'/kiwi/ip_blacklist.default.cjson';
      console.log('network_download_blacklist_cb: using default station list '+ url);
      network.ip_blacklist_double_fault = true;
      kiwi_ajax(url, 'network_download_blacklist_cb', 0, /* timeout */ 10000);
      return;
   }
   
   network.ip_blacklist_double_fault = false;
   //console.log('network_download_blacklist_cb:');
   //console.log(bl);
   
   var bl_debug = false;
   var n = [];
   bl.forEach(function(s, i) {
      if (!isString(s)) return;
      var a = s.split('/');

      var nmd;
      if (a.length == 1)
         nmd = 32;
      else
         nmd = +a[1];
      var nm = (~((1<<(32-nmd))-1)) & 0xffffffff;
      //console.log(a[0]);
      //console.log('nm '+ nmd +' '+ nm.toHex(8));
      
      // NB: if a[0] begins with '+' due to being a whitelist entry, kiwi_inet4_d2h() still works
      // because the first component of the ip address string is just treated as a positive number
      var ip1 = kiwi_inet4_d2h(a[0], true);
      if (ip1 == null) return;
      var ip = ip1 & nm;
      if (ip1 != ip)
         console.log('ip/netmask mismatch: '+ kiwi_ip_str(ip1) +'|'+ ip1.toHex(8) +' '+
            kiwi_ip_str(ip) +'|'+ ip.toHex(8) +' '+ nm.toHex(8) +'/'+ nmd);

      n.push( { ip: ip, nm: nm, nmd: nmd, whitelist: (a[0][0] == '+')? 1:0, del: 0 } );
   });
   
   // sort largest netmask first
   n.sort(function(a, b) {
      return a.nm - b.nm;
   });
   
   if (bl_debug) n.forEach(function(o, i) {
      console.log('sorted: #'+ i +' '+ (o.whitelist? '+':'') + kiwi_ip_str(o.ip) +'|'+ o.ip.toHex(8) +' '+ o.nm.toHex(8) +'/'+ o.nmd);
   });
   
   // remove duplicates
   var nn = kiwi_dup_array(n);
   if (bl_debug) console.log('blacklist: #'+ nn.length +' entries pre duplicate check');
   n.forEach(function(oi, i) {
      var stop = false;
      nn.forEach(function(oj, j) {
         if (stop || j <= i || oj.ip == 0) return;
         if ((oj.ip & oi.nm) == oi.ip && (!oj.whitelist && !oi.whitelist)) {
            console.log('blacklist: #'+ j +' '+ kiwi_ip_str(oj.ip) +'|'+ oj.ip.toHex(8) +' '+ oj.nm.toHex(8) +'/'+ oj.nmd +
               ' is a subset of #'+
               i +' '+ kiwi_ip_str(oi.ip) +'|'+ oi.ip.toHex(8) +' '+ oi.nm.toHex(8) +'/'+ oi.nmd);
            oj.del = 1;
            stop = true;
         }
      });
   });
   
   var nnn = [];
   nn.forEach(function(o, i) { if (!o.del) nnn.push(o); });
   
   console.log('blacklist: #'+ nnn.length +' entries post duplicate check');
   if (bl_debug) nnn.forEach(function(o, i) {
      console.log('final: #'+ i +' '+ (o.whitelist? '+':'') +
         kiwi_ip_str(o.ip) +'|'+ o.ip.toHex(8) +' '+ o.nm.toHex(8) +'/'+ o.nmd + (o.del? ' DELETE':''));
   });

   var ip_bl_s = '';
   nnn.forEach(function(o, i) {
      ip_bl_s = ip_bl_s +' '+ (o.whitelist? '+':'') + kiwi_ip_str(o.ip) +'/'+ o.nmd;
   });
   
   network_ip_blacklist_cb('adm.ip_blacklist', ip_bl_s);
   network.show_updating = true;

   // silently fail if rx-888.com can't be contacted for the mtime check
   //kiwi_ajax(network.ip_blacklist_file_SSL_mtime, 'network_blacklist_mtime_cb', 1, -2000);
   kiwi_ajax(network.ip_blacklist_file_SSL_mtime, 'network_blacklist_mtime_cb', 1, 10000);
}

function network_blacklist_mtime_cb(mt, update)
{
   var fault = false;
   
   if (isNoArg(mt)) {
      console.log('network_blacklist_mtime_cb: mt='+ mt);
      fault = true;
   } else
   
   if (isObject(mt) && mt.AJAX_error && mt.AJAX_error == 'timeout') {
      console.log('network_blacklist_mtime_cb: TIMEOUT');
      fault = true;
   }

   if (fault) {
      console.log(mt);
      return;
   }
   //console.log(mt);
   
   //if (dbgUs) console.log(mt);
   var mtime = parseInt(mt);
   if (dbgUs) console.log('network_blacklist_mtime_cb: '+ (update? 'UPDATE' : 'AVAIL') +
      ' mtime='+ mtime +' adm.ip_blacklist_mtime='+ adm.ip_blacklist_mtime);
   
   if (update) {
      // new blacklist downloaded -- update file mtime into our configuration
      w3_remove_then_add('id-ip-blacklist-download', 'w3-red', 'w3-aqua');
      w3_hide2('id-ip-blacklist-new', true);
      w3_int_set_cfg_cb('adm.ip_blacklist_mtime', mtime);
   } else {
      // update download button ui if new blacklist available
      if (adm.ip_blacklist_mtime < mtime) {
         w3_remove_then_add('id-ip-blacklist-download', 'w3-aqua', 'w3-red');
         w3_hide2('id-ip-blacklist-new', false);
      }
   }
}

function network_ip_blacklist_cb(path, val)
{
   //console.log('network_ip_blacklist_cb path='+ path +' val='+ val);
   
	var re = /([^,;\s]+)/gm;
	var ar = val.match(re);
	//console.log(ar);
	if (ar == null) ar = [];
	var ar2 = [];

   var s = '';
   ar.forEach(function(v, i) {
      if (kiwi_inet4_d2h(v, true) == null) return;    // filter out bad and local ip addresses
      s += v +' ';
      ar2.push(v);
   });
   w3_set_value(path, s);
   w3_string_set_cfg_cb(path, s);

   if (path.endsWith('ip_blacklist_local')) {
	   network.ip_blacklist_local = ar2;
	   
	   // make sure network.ip_blacklist is valid
	   ar = decodeURIComponent(adm.ip_blacklist).match(re);
	   if (ar == null) ar = [];
	   network.ip_blacklist = ar;
	} else {
	   network.ip_blacklist = ar2;

	   // make sure network.ip_blacklist_local is valid
	   ar = decodeURIComponent(adm.ip_blacklist_local).match(re);
	   if (ar == null) ar = [];
	   network.ip_blacklist_local = ar;
	}

   ext_send('SET network_ip_blacklist_clear');
   if (network.show_updating) {
      w3_innerHTML('id-ip-blacklist-status', 'updating..'+ w3_icon('w3-margin-left', 'fa-refresh fa-spin', 24));
   }
   
   network.seq = 0;
	network.ip_address_error = false;
	console.log('ip_blacklist:');
	console.log(network.ip_blacklist);
	console.log('ip_blacklist_local:');
	console.log(network.ip_blacklist_local);
	network_ip_blacklist_send( {idx:0, type:0} );
}

function network_ip_blacklist_send(p)
{
   if (p.type == 0) {
      if (p.idx == network.ip_blacklist.length) {
         network_ip_blacklist_send( {idx:0, type:1} );
      } else {
         ext_send('SET network_ip_blacklist='+ encodeURIComponent(network.ip_blacklist[p.idx]));
         setTimeout(function() { network_ip_blacklist_send( {idx:p.idx+1, type:0} ); }, 250);   // rate limit
      }
   } else {
      if (p.idx == network.ip_blacklist_local.length) {
         ext_send('SET network_ip_blacklist_enable');
      } else {
         ext_send('SET network_ip_blacklist='+ encodeURIComponent(network.ip_blacklist_local[p.idx]));
         setTimeout(function() { network_ip_blacklist_send( {idx:p.idx+1, type:1} ); }, 250);   // rate limit
      }
   }
}

function network_ip_blacklist_status(status, ip)
{
	console.log('network_ip_blacklist_status #'+ network.seq +' status='+ status +' ip='+ ip);
	network.seq++;
	if (status == 0) return;
	network.ip_address_error = true;
   w3_innerHTML('id-ip-blacklist-status', 'ip address error: '+ dq(ip));
}

function network_port_open_init()
{
   // proxy always uses a fixed port number
   w3_do_when_rendered('id-net-check-port-dom-q',
      function() {
         var el = w3_el('id-net-check-port-dom-q');
         var port = (cfg.sdr_hu_dom_sel == connect_dom_sel.REV)? admin.proxy_port : adm.port_ext;
         el.innerHTML =
            (cfg.server_url != '')?
               'http://'+ cfg.server_url +':'+ port +' :' :
               '(incomplete information -- on "connect" tab please use a valid setting in menu) :';


         w3_el('id-net-check-port-dom-s').innerHTML = '';
         w3_el('id-net-check-port-ip-s').innerHTML = '';
      }
   );
   // REMINDER: w3_do_when_rendered() returns immediately
   
   w3_do_when_cond(
      function() { return isArg(config_net.pvt_ip); },
      function() {
         w3_el('id-net-check-port-ip-q').innerHTML =
            'http://'+ config_net.pvt_ip +':'+ adm.port_ext +' :';
      }
   );
   // REMINDER: w3_do_when_cond() returns immediately
}

function network_focus()
{
	network_ssl_container_init();
}

function network_blur()
{
	kiwi_clearInterval(network.status_interval);
}

function network_auto_nat_status_poll()
{
	ext_send('SET auto_nat_status_poll');
}

function network_auto_nat_cb(path, idx, first)
{
   if (first) return;
   idx = +idx;
	var auto_nat = (idx == 0)? 1:0;
	console.log('network_auto_nat_cb: path='+ path +' auto_nat='+ auto_nat);
   admin_radio_YN_cb(path, idx);
   ext_send_after_cfg_save('SET auto_nat_set');    // server inspects adm.auto_add_nat to add or delete NAT
}

function network_check_port_status_cb(status)
{
   console.log('network_check_port_status_cb status='+ status.toHex());
   if (!w3_el('id-net-check-port-dom-s')) return;
   if (status < 0) {
      w3_el('id-net-check-port-dom-s').innerHTML = 'Error checking port status';
      w3_el('id-net-check-port-ip-s').innerHTML = 'Error checking port status';
   } else {
      var dom_status = status & 0xf0;
      var ip_status = status & 0x0f;
      w3_el('id-net-check-port-dom-s').innerHTML = dom_status? 'NO' : 'YES';
      w3_el('id-net-check-port-ip-s').innerHTML = ip_status? 'NO' : 'YES';
   }
}

function net_port_open_cb()
{
   w3_el('id-net-check-port-dom-s').innerHTML = w3_icon('', 'fa-refresh fa-spin', 20);
   w3_el('id-net-check-port-ip-s').innerHTML = w3_icon('', 'fa-refresh fa-spin', 20);
	ext_send('SET check_port_open');
}

function network_dhcp_static_update_cb(path, idx)
{
   var use_static = adm.ip_address.use_static;
	if (use_static) {
      ext_send('SET dns dns1=x'+ encodeURIComponent(adm.ip_address.dns1) +' dns2=x'+ encodeURIComponent(adm.ip_address.dns2));
      ext_send('SET static_ip='+ kiwi_ip_str(network_ip) +' static_nb='+ network_nm.nm +' static_nm='+ kiwi_ip_str(network_nm) +' static_gw='+ kiwi_ip_str(network_gw));
	} else {
		ext_send('SET use_DHCP');
	}

   ext_set_cfg_param('adm.ip_address.commit_use_static', use_static, EXT_SAVE)
   w3_hide('id-net-need-update');
   
   w3_reboot_cb();      // show reboot button after confirm button pressed
}

function network_static_init()
{
   w3_do_when_rendered('id-net-static',
      function() {
		   var use_static = ext_get_cfg_param('adm.ip_address.use_static', false);
		   network_use_static_cb('adm.ip_address.use_static', use_static, /* first */ true);
	   }
	);
   // REMINDER: w3_do_when_rendered() returns immediately
}

function network_use_static_cb(path, idx, first)
{
	idx = +idx;
	//console.log('network_use_static_cb idx='+ idx);
	var dhcp = (idx == 0);
	
	// only show IP fields if in static mode
	w3_hide2('id-net-static', dhcp);

	//console.log('network_use_static_cb: first='+ first +' dhcp='+ dhcp);

	// when mode is changed decide if update button needs to appear
	if (!first) {
		if (dhcp) {
			w3_show_block('id-net-need-update');
		} else {
			network_show_update(false);	// show based on prior static info (if any)
		}
	} else {
		// first time, fill-in the fields with the configured values
		network_ip_address_cb('adm.ip_address.ip', adm.ip_address.ip, true);
		network_netmask_cb('adm.ip_address.netmask', adm.ip_address.netmask, true);
		network_gw_address_cb('adm.ip_address.gateway', adm.ip_address.gateway, true);
	}
	
	admin_bool_cb(path, dhcp? 0:1, first);
}

function network_ip_nm_check(val, ip)
{
	var rexp = '^([0-9]*)\.([0-9]*)\.([0-9]*)\.([0-9]*)$';
	var p = new RegExp(rexp).exec(val);
	var a, b, c, d;
	
	if (p != null) {
		//console.log('regexp p='+ p);
		a = parseInt(p[1]);
		a = (a > 255)? NaN : a;
		b = parseInt(p[2]);
		b = (b > 255)? NaN : b;
		c = parseInt(p[3]);
		c = (c > 255)? NaN : c;
		d = parseInt(p[4]);
		d = (d > 255)? NaN : d;
	}
	
	if (p == null || isNaN(a) || isNaN(b) || isNaN(c) || isNaN(d)) {
		ip.ok = false;
	} else {
		ip.ok = true; ip.a = a; ip.b = b; ip.c = c; ip.d = d;
	}
	
	return ip.ok;
}

network_ip = { ok:false, a:null, b:null, c:null, d:null };
network_nm = { ok:false, a:null, b:null, c:null, d:null };
network_gw = { ok:false, a:null, b:null, c:null, d:null };

function network_show_update(first)
{
	//console.log('network_show_update: first='+ first);

	if (!first && network_ip.ok && network_nm.ok && network_gw.ok) {
		//console.log('network_show_update: SHOW');
		w3_show_block('id-net-need-update');
	} else {
		w3_hide('id-net-need-update');
	}
}

function network_show_check(id, name, path, val_str, ip, first, check_func)
{
	if (val_str != '') {
		var el = w3_el(id);
		var check = network_ip_nm_check(val_str, ip), check2 = true;
		
		if (check == true && check_func != undefined) {
			check2 = check_func(val_str, ip);
		}
	
		if (check == false || check2 == false) {
			el.innerHTML = 'bad '+ name +' entered';
			w3_remove(el, 'w3-green');
			w3_add(el, 'w3-red');
		} else {
			el.innerHTML = name +' okay, check: '+ ip.a +'.'+ ip.b +'.'+ ip.c +'.'+ ip.d;
			w3_remove(el, 'w3-red');
			w3_add(el, 'w3-green');
			w3_string_set_cfg_cb(path, val_str, first);
		}

		network_show_update(first);		// when a field is made good decide if update button needs to be shown
	}
}

function network_ip_address_cb(path, val, first)
{
	network_show_check('network-check-ip', 'IP address', path, val, network_ip, first);
}

function network_netmask_cb(path, val, first)
{
	network_nm.nm = -1;
	network_show_check('network-check-nm', 'netmask', path, val, network_nm, first,
		function(val_str, ip) {
			var ip_host = kiwi_inet4_d2h(val_str);
			if (ip_host == null) { ip.ok = false; return false; }
			ip.nm = 0;		// degenerate case: no one-bits in netmask at all
			for (var i = 0; i < 32; i++) {
				if (ip_host & (1<<i)) {		// first one-bit hit
					ip.nm = 32-i;
					for (; i < 32; i++) {
						if ((ip_host & (1<<i)) == 0) {
							ip.nm = -1;		// rest of bits weren't ones like they're supposed to be
							ip.ok = false;
							return false;
						}
					}
				}
			}
			ip.ok = true;
			return true;
		});

	if (network_nm.nm != -1)
		w3_el('network-check-nm').innerHTML += ' (/'+ network_nm.nm +')';
}

function network_gw_address_cb(path, val, first)
{
	network_show_check('network-check-gw', 'gateway', path, val, network_gw, first);
}

function net_set_dns_cb(path, s)
{
   //console.log('net_set_dns_cb path='+ path +' s='+ s);
   w3_string_set_cfg_cb(path, s);
	network_show_update(false);
}

function net_public_dns_cb(id, idx)
{
	w3_string_set_cfg_cb('adm.ip_address.dns1', '1.1.1.1');
	w3_set_value('adm.ip_address.dns1', '1.1.1.1');
	w3_string_set_cfg_cb('adm.ip_address.dns2', '8.8.8.8');
	w3_set_value('adm.ip_address.dns2', '8.8.8.8');
	network_show_update(false);
}


////////////////////////////////
// GPS
//		tracking tasks aren't stopped when !enabled
////////////////////////////////

var pin = {
    green: w3_div('cl-leaflet-marker cl-legend-marker|background-color:lime'),
      red: w3_div('cl-leaflet-marker cl-legend-marker|background-color:red'),
   yellow: w3_div('cl-leaflet-marker cl-legend-marker|background-color:yellow')
};

var _gps = {
   leaflet: true,

   legend_sep: w3_inline('', pin.green, 'Navstar/QZSS only', pin.yellow, 'Galileo only', pin.red, 'all sats'),
   legend_all: w3_inline('', pin.green, 'all sats (Navstar/QZSS/Galileo)')
};

//var E1B_offset_i = [ '-1', '-3/4', '-1/2', '-1/4', '0', '+1/4', '+1/2', '+3/4', '+1' ];

function gps_html()
{
   var solution =
      w3_div('id-gps-summary',
         w3_table('id-gps-info w3-table-6-8')
      );

   var channels =
      w3_div('w3-valign ui-admin-gps-channel-layout',
         w3_div('id-gps-channels|width:100%',
            w3_table('id-gps-ch w3-table-6-8 w3-striped')
         ),
         w3_div('id-gps-azel-container w3-hide',
            w3_div('w3-relative',
               '<canvas id="id-gps-azel-canvas" width="400" height="400"></canvas>'
            )
         )
      );

   var content =
      admin_page_header('TIMING', 'GPS',
         'Monitor receiver position, timing solution and per-satellite tracking quality.') +
      '<div class="ui-admin-section-grid">' +
         admin_section('Receiver solution', 'Fix state, clock correction and reported position', solution,
            'ui-admin-section-wide') +
         admin_section('Satellite channels', 'Tracking state, signal strength and sky history', channels,
            'ui-admin-section-wide') +
      '</div>';
	return w3_div('id-gps w3-hide ui-admin-gps|line-height:1.5', content);
}

function gps_acq_cb(path, val, first)
{
   if (first) return;
   console.log('gps_acq_cb path='+ path +' val='+ val);
   w3_bool_set_cfg_cb(path, val);
}

function gps_graph_cb()
{
 
   var el_ch = w3_el('id-gps-channels');
   el_ch.style.width = '65%';
   w3_el('id-gps-azel-container').style.width = '35%';

   w3_show_hide('id-gps-azel-container', true);
   
   gps_update_admin_cb();     // redraw immediately to keep display from glitching
   ext_send("SET gps_az_el_history");
}

function gps_E1B_offset_cb(path, idx, first)
{
   idx = +idx;
	if (idx == -1)
	   idx = 4;
	//console.log('gps_E1B_offset_cb idx='+ idx +' path='+ path+' first='+ first);
}

var gps_interval, gps_azel_interval;
var gps_has_lat_lon, gps_az_el_history_running = false;

function gps_schedule_azel()
{
   //console.log('gps_schedule_azel running='+ gps_az_el_history_running);
   if (gps_az_el_history_running == false) {
      gps_az_el_history_running = true;
      ext_send("SET gps_az_el_history");
      gps_azel_interval = setInterval(function() {ext_send("SET gps_az_el_history");}, 60000);
   }
}

function gps_focus(id)
{
   gps_schedule_azel();
   
	// only get updates while the gps tab is selected
	ext_send("SET gps_update");
	gps_interval = setInterval(function() {ext_send("SET gps_update");}, 1000);
   gps_graph_cb();
}

function gps_blur(id)
{
	kiwi_clearInterval(gps_interval);
	kiwi_clearInterval(gps_azel_interval);
   gps_az_el_history_running = false;
}

var gps_nsamp;
var gps_nsats;
var gps_now;
var gps_prn;
var gps_az = null;
var gps_el = null;
var gps_qzs3_az = 0;
var gps_qzs3_el = 0;
var gps_shadow_map = null;

function gps_az_el_history_cb(obj)
{
   gps_nsats = obj.n_sats;
   gps_nsamp = obj.n_samp;
   gps_now = obj.now;
   gps_prn = new Array(gps_nsats);
   gps_az = new Array(gps_nsamp*gps_nsats); gps_az.fill(0);
   gps_el = new Array(gps_nsamp*gps_nsats); gps_el.fill(0);
   
   var n_sat = obj.sat_seen.length;
   //console.log('gps_nsamp='+ gps_nsamp +' n_sat='+ n_sat +' alen='+ gps_az.length);
   for (var sat_i = 0; sat_i < n_sat; sat_i++) {
      var sat = obj.sat_seen[sat_i];
      gps_prn[sat] = obj.prn_seen[sat_i];
   }

   for (var samp = 0; samp < gps_nsamp; samp++) {
      for (var sat_i = 0; sat_i < n_sat; sat_i++) {
         var obj_i = samp*n_sat + sat_i;
         var az = obj.az[obj_i];
         var el = obj.el[obj_i];

         var sat = obj.sat_seen[sat_i];
         var azel_i = samp*gps_nsats + sat;
         gps_az[azel_i] = az;
         gps_el[azel_i] = el;

         //console.log('samp='+ samp +' sat_i='+ sat_i +' obj_i='+ obj_i +' sat='+ sat +' prn='+ obj.prn_seen[sat_i] +' az='+ az +' el='+ el);
      }
   }

   gps_qzs3_az = obj.qzs3.az;
   gps_qzs3_el = obj.qzs3.el;
   gps_shadow_map = kiwi_dup_array(obj.shadow_map);
   //for (var az=0; az<90; az++) gps_shadow_map[az] = (az < 45)? 0x0000ffff:0xffff0000;
   gps_update_azel();
}

var SUBFRAMES = 5;
var max_rssi = 1;

var refresh_icon = w3_icon('', 'fa-refresh', 20);

var sub_colors = [ 'w3-red', 'w3-green', 'w3-blue', 'w3-yellow', 'w3-orange' ];

var gps_canvas;
var gps_last_good_el = [];

function prn_name(input) {
   // Define the offsets based on the first character
   const offsets = {
       'N': 0,
       'B': 400,
       'G': 64,
       'Q': 192,
   };

   // Extract the first character
   const firstChar = input.charAt(0);
   if (!isNaN(firstChar)) return input;

   // Extract the numeric part
   const numberPart = parseInt(input.substring(1), 10);

   // Get the offset for the first character
   const offset = offsets[firstChar];

   // Calculate the new number part
   const newNumber = numberPart - offset;

   // Format the new number to be 2 digits
   if (newNumber < 10)
      formattedNumber = ('0' + newNumber).slice(-2);
   else
      formattedNumber = ('' + newNumber).slice(-2);

   // Combine the first character with the new number part
   return firstChar + formattedNumber;
}

function gps_update_admin_cb()
{
   if (!gps) return;

	var s;
	
	s =
		w3_table_row('',
			w3_table_heads('w3-right-align', 'chan', '&nbsp;PRN', 'eph age'),
			w3_table_heads('w3-right-align', 'az', 'el'),
			w3_table_heads('w3-right-align', 'RSSI')
		);
	
      for (var cn=0; cn < gps.ch.length; cn++) {
         s += w3_table_row('id-gps-ch-'+ cn, '');
      }

      s += w3_table_row('','&nbsp;');

	w3_el("id-gps-ch").innerHTML = s;
	
	var soln_color = (gps.stype == 0)? 'w3-green' : ((gps.stype == 1)? 'w3-yellow':'w3-red');

	for (var cn=0; cn < gps.ch.length; cn++) {
		var ch = gps.ch[cn];

		if (ch.rssi > max_rssi)
			max_rssi = ch.rssi;
		
		var prn = 0;
		var prn_pre = '';
		if (ch.prn != -1) {
		   if (ch.prn_s != 'N') prn_pre = ch.prn_s;
		   prn = ch.prn;
      }
      //if (cn == 3) console.log('ch04 ch.prn='+ ch.prn +' ch.prn_s='+ ch.prn_s +' snr='+ ch.snr);
      
		//var ch_soln_color = (adm.plot_E1B && ch.prn_s == 'E')? 'w3-yellow' : soln_color;
		var ch_soln_color = soln_color;

      var unlock = ch.alert? 'A' : ((ch.ACF == 1)? '+' : ((ch.ACF == 2)? '-':'U'));
	
		var cells =
			w3_table_cells('w3-right-align', cn+1) +
			w3_table_cells('w3-right-align',
				prn? prn_name(prn_pre + prn):'',
			) +
			w3_table_cells('w3-right-align'+ (ch.old? ' w3-text-red w3-bold':''), ch.age) +

         w3_table_cells('w3-right-align',
            ch.el? ch.az:'',
            ch.el? ch.el:''
         );

      var pct = ((ch.rssi / max_rssi) * 100).toFixed(0);
      var color = 'w3-light-green';
      cells +=
         w3_table_cells('',
            w3_div('w3-progress-container w3-round-xlarge w3-white',
               w3_div('w3-progressbar w3-round-xlarge '+ color +'|width:'+ pct +'%',
                  w3_div('w3-container w3-text-white', ch.rssi)
               )
            )
         );

      w3_el('id-gps-ch-'+ cn).innerHTML = cells;
	}

	s =
		w3_table_row('',
			w3_table_heads('', 'acq', 'track', 'good', 'fixes', 'f/min', 'run', 'TTFF', 'UTC offset',
				'ADC clock', 'lat', 'lon', 'alt', 'map')
		) +
		
		w3_table_row('',
			w3_table_cells('',
				gps.acq? 'yes':'paused',
				gps.track? gps.track:'',
				gps.good? gps.good:'',
				gps.fixes? gps.fixes.toUnits():'',
				gps.fixes_min,
				gps.run,
				gps.ttff? gps.ttff:'',
			//	gps.gpstime? gps.gpstime:'',
				gps.utc_offset? gps.utc_offset:'',
				gps.adc_clk.toFixed(6) +' '+
				w3_span('w3-round-xlarge w3-padding-LR-6 '+ (gps.is_corr? 'w3-green':'w3-red'), gps.adc_corr.toUnits()),
				gps.lat? gps.lat:'',
				gps.lat? gps.lon:'',
				gps.lat? gps.alt:'',
				gps.lat? gps.map:''
			)
		);
	w3_el("id-gps-info").innerHTML = s;
}

function gps_update_azel()
{
   ////////////////////////////////
   // AZEL
   ////////////////////////////////

   //console.log('gps_update_azel');

   var gps_azel_canvas = w3_el('id-gps-azel-canvas');
   if (gps_azel_canvas == null) return;
   gps_azel_canvas.ctx = gps_azel_canvas.getContext("2d");
   var ctx = gps_azel_canvas.ctx;

   // Create a new image object
   var img = new Image();

   // Set the source of the image
   img.src = 'gfx/gpsEarth.png';

   // Draw the image on the canvas once it has loaded
   img.onload = function() {

   var gW = 400;
   var gD = 360;
   var gHD = gD/2;
   var gM = (gW-gD)/2;
   var gO = gHD + gM;
   ctx.clearRect(0, 0, gW, gW);

   ctx.drawImage(img, 0, 0, gps_azel_canvas.width, gps_azel_canvas.height);

   if (gps_shadow_map) {
      ctx.fillStyle = "cyan";
      ctx.globalAlpha = 0.1;
      var z = 4;
      var zw = z*2 + 1;
      
      for (var az = 0; az < 360; az++) {
         var az_rad = az * Math.PI / gHD;
         var elm = gps_shadow_map[az];
         for (var n = 0, b = 1; n < 32; n++, b <<= 1) {
            if (elm & b) {
               var el = n/31 * 90;
               var r = (90 - el)/90 * gHD;
               var x = Math.round(r * Math.sin(az_rad));
               var y = Math.round(r * Math.cos(az_rad));
               ctx.fillRect(x+gO-z-1, gO-y-z-1, zw+2, zw+2);
            }
         }
      }
      ctx.globalAlpha = 1;
   }
   
   ctx.strokeStyle = "black";
   ctx.miterLimit = 2;
   ctx.lineJoin = "circle";
   ctx.font = '13px "Google Sans", sans-serif';

   if (gps_qzs3_el > 0) {
      var az_rad = gps_qzs3_az * Math.PI / gHD;
      var r = (90 - gps_qzs3_el)/90 * gHD;
      var x = Math.round(r * Math.sin(az_rad));
      var y = Math.round(r * Math.cos(az_rad));
      x += gO;
      y = gO - y;
      //console.log('QZS-3 az='+ gps_qzs3_az +' el='+ gps_qzs3_el +' x='+ x +' y='+ y);
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.arc(x,y,10, 0,2*Math.PI);
      ctx.stroke();

      // legend
      x = 12;
      y = 30;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.arc(x,y,10, 0,2*Math.PI);
      ctx.stroke();
      var xo = 16;
      var yo = 4;
      ctx.fillStyle = 'black';
      ctx.lineWidth = 1;
      ctx.fillText('QZS-3', x+xo, y+yo);
   }

   ctx.fillStyle = "black";
   
   // img & canvas alignment target
   //ctx.fillRect(100, 200, 200, 1);
   //ctx.fillRect(200, 100, 1, 200);

   for (var sat = 0; sat < gps_nsats; sat++) gps_last_good_el[sat] = -1;
   
   for (var off = gps_nsamp-10; off >= -1; off--) {
      for (var sat = 0; sat < gps_nsats; sat++) {
         var loff = (off == -1)? gps_last_good_el[sat] : off;
         if (off == -1 && loff == -1) continue;
         var m = gps_now - loff;
         if (m < 0) m += gps_nsamp;
         i = m*gps_nsats + sat;
         var az = gps_az[i];
         var el = gps_el[i];
         if (el == 0) continue;
         gps_last_good_el[sat] = off;
         
         var az_rad = az * Math.PI / gHD;
         var r = (90 - el)/90 * gHD;
         var x = Math.round(r * Math.sin(az_rad));
         var y = Math.round(r * Math.cos(az_rad));

         if (off == -1) {
            var prn = prn_name(gps_prn[sat]);
            var tw = ctx.measureText(prn).width;
            var tof = 8;
            var ty = 5;
            var toff = (az <= 180)? (-tw-tof) : tof;
            ctx.fillStyle = (loff > 1)? "pink" : "yellow";
            ctx.lineWidth = 3;   // rule of thumb: font size 13px /3 = 4.333
            ctx.strokeText(prn, x+toff+gO, gO-y+ty);
            ctx.lineWidth = 1;
            ctx.fillText(prn, x+toff+gO, gO-y+ty);

            var z = 3;
            var zw = z*2 + 1;
            ctx.fillStyle = "black";
            ctx.fillRect(x+gO-z-1, gO-y-z-1, zw+2, zw+2);
            ctx.fillStyle = (loff > 1)? "red" : "yellow";
            ctx.fillRect(x+gO-z, gO-y-z, zw, zw);
         } else {
            ctx.fillStyle = "black";
            ctx.fillRect(x+gO, gO-y, 2, 2);
         }
      }
   }
   };
}


////////////////////////////////
// log
////////////////////////////////

var log = { };
var nlog = 256;

function log_html()
{
   var controls =
      w3_inline('w3-valign w3-halign-space-between/',
         w3_div('ui-admin-log-actions',
            w3_button('w3-aqua', 'Log state', 'log_state_cb'),
            w3_button('w3-aqua|margin-left:10px', 'Log IP blacklist', 'log_blacklist_cb'),
            w3_button('w3-blue|margin-left:10px', 'Clear Histogram', 'log_clear_hist_cb')
         ),
         w3_switch_label('w3-label-inline w3-label-left', 'Log connections from local IP addresses?',
            'Yes', 'No', 'adm.log_local_ip', adm.log_local_ip, 'admin_radio_YN_cb')
      );

   var output = w3_div('id-log-msg w3-text-output w3-small w3-text-black', '');
   var content =
      admin_page_header('DIAGNOSTICS', 'Server log',
         'Inspect recent server events and request focused state or blacklist diagnostics.') +
      '<div class="ui-admin-section-grid">' +
         admin_section('Log controls', 'Choose local logging and request additional diagnostic entries', controls,
            'ui-admin-section-wide') +
         admin_section('Recent activity', 'Scrollable first and latest server log messages', output,
            'ui-admin-section-wide') +
      '</div>';
	return w3_div('id-log w3-text-teal w3-hide ui-admin-log', content);
}

function log_setup()
{
	var el = w3_el('id-log-msg');
	var s = '<pre>';
		for (var i = 0; i < nlog; i++) {
			if (i == nlog/2) s += '<code id="id-log-not-shown"></code>';
			s += '<code id="id-log-'+ i +'"></code>';
		}
	s += '</pre>';
	el.innerHTML = s;

	ext_send('SET log_update=1');
}

function log_state_cb(id, idx)
{
	ext_send('SET log_state');
}

function log_blacklist_cb(id, idx)
{
	ext_send('SET log_blacklist');
}

function log_clear_hist_cb(id, idx)
{
	ext_send('SET log_clear_hist');
}


function log_resize()
{
	var el = w3_el('id-log-msg');
	if (!el) return;
	var log_height = window.innerHeight - w3_el("id-admin-header-container").clientHeight - 100;
	el.style.height = px(log_height);
}

var log_interval;

function log_focus(id)
{
	log_resize();
	log_update();
	log_interval = setInterval(log_update, 3000);
}

function log_blur(id)
{
	kiwi_clearInterval(log_interval);
}

function log_update()
{
	ext_send('SET log_update=0');
}


////////////////////////////////
// console
////////////////////////////////

function console_html()
{
   // must set "inline_returns" since pty output lines are terminated with \r\n instead of \n alone
   // otherwise the \r overwrite logic in kiwi_output_msg() will be triggered
   //console.log('$console SETUP');
   //kiwi_trace();
   admin.console = {
      scroll_only_at_bottom: true, inline_returns: true, process_return_alone: false, remove_returns: false,
      rows: 10, cols: 140,
      show_cursor: true,
      is_char_oriented: false,
      paste_state: 0
   };
   
   admin.console.isMobile = kiwi_isMobile();
   //admin.console.isMobile = true;
   admin.console.always_char_oriented = admin.console.isMobile? false : true;
   //admin.console.always_char_oriented = false;

   var actions =
      w3_div('ui-admin-console-actions',
         w3_button('w3-aqua', 'Connect', 'console_connect_cb'),
         w3_button('w3-aqua', 'htop', 'console_cmd_cb', 'console_input_cb|TERM=xterm htop'),
         w3_button('w3-yellow', 'disk free', 'console_cmd_cb',
            'console_input_cb|df -H /media/mmcblk0p1'),
         w3_button('w3-aqua', 'enable hotspot', 'console_cmd_cb',
            'console_input_cb|/root/wifi/hotspot.sh'),
         w3_button('w3-blue', 'ping DNS', 'console_cmd_cb',
            'console_input_cb|ping -c3 1.1.1.1; ping -c3 8.8.8.8'),
         w3_button('w3-blue', 'ping rx-888', 'console_cmd_cb',
            'console_input_cb|ping -c3 github.com')
      );

   var terminal =
      w3_div('id-console-msg w3-text-output w3-scroll-always-y w3-scroll-down w3-small w3-text-black',
         '<pre><code id="id-console-msgs"></code></pre>'
      );

   var input =
      admin.console.always_char_oriented?
         w3_text('id-console-debug w3-text-black',
            kiwi_isWindows()?
               'Windows: Type <x1>control-v</x1> twice (quickly) for clipboard paste. Once to get a normal <x1>control-v</x1>. ' +
               'Control-w alternatives: nano <x1>fn-f6</x1>, bash <x1>esc</x1> <x1>control-h</x1>'
            :
               'Mac: Type <x1>command-v</x1> for clipboard paste.'
         )
      :
         w3_div('id-console-line',
            admin.console.isMobile?
               w3_inline('w3-halign-space-between/',
                  w3_input('w3-width-half//id-console-line-input w3-input-any-key', '', 'console_input', '',
                     'console_input_cb|console_key_cb', 'enter shell command'),
                  w3_inline('ui-admin-console-keys/',
                     w3_button('w3-yellow', 'Send ^C', 'console_ctrl_button_cb', 'c'),
                     w3_button('w3-blue', 'Send ^D', 'console_ctrl_button_cb', 'd'),
                     w3_button('w3-red', 'Send ^\\', 'console_ctrl_button_cb', '\x3c'),
                     w3_button('w3-blue', 'Send ^P', 'console_ctrl_button_cb', 'p'),
                     w3_button('w3-blue', 'Send ^N', 'console_ctrl_button_cb', 'n')
                  )
               )
            :
               w3_div('',
                  w3_input('id-console-line-input w3-input-any-key', '', 'console_input', '',
                     'console_input_cb|console_key_cb', 'enter shell command'),
                  w3_text('id-console-debug w3-text-black w3-margin-T-8',
                     'Control characters (^C, ^D, ^\\) and empty lines may now be typed directly into shell command field.')
               )
         );

   var content =
      admin_page_header('SYSTEM', 'Console',
         'Open an Alpine Linux shell for targeted receiver diagnostics and maintenance.') +
      '<div class="ui-admin-section-grid">' +
         admin_section('Session & shortcuts', 'Connect to the shell or run a common diagnostic command', actions,
            'ui-admin-section-wide') +
         admin_section('Terminal', 'Interactive shell output', terminal, 'ui-admin-section-wide') +
         admin_section('Input', 'Keyboard and clipboard guidance for this device', input,
            'ui-admin-section-wide') +
      '</div>';
	return w3_div('id-console w3-text-teal w3-hide ui-admin-console', content);
}

function console_is_char_oriented(is_char_oriented)
{
   is_char_oriented = isDefined(is_char_oriented)? is_char_oriented : admin.console.always_char_oriented;
   admin.console.is_char_oriented = is_char_oriented;
   
   if (admin.console.always_char_oriented) {
      return;
   }
   
   w3_disable('id-console-line', is_char_oriented);
   var el_input = w3_el('id-console-line-input');
   //console.log('console_is_char_oriented is_char_oriented='+ is_char_oriented);
   if (is_char_oriented) {
      el_input.blur();
   } else {
      el_input.focus();
   }
}

function console_input_cb(path, val)
{
   if (admin.console.is_char_oriented) {
	   //console.log('console_input_cb IGNORED due to admin.console.is_char_oriented');
	   return;
   }
   
	//console.log('console_input_cb '+ val.length +' <'+ val +'>');
	ext_send('SET console_w2c='+ encodeURIComponent(val +'\n'));
   w3_set_value(path, '');    // erase input field
   w3_scrollDown('id-console-msg');    // scroll to bottom on input
}

function console_key_cb(ev, called_from_w3_input)
{
   called_from_w3_input = called_from_w3_input || false;
   //console.log('console_key_cb called_from_w3_input='+ called_from_w3_input);

	//event_dump(ev, 'console_key_cb', 1);
   if (!ev || !ev.key) return;
   var k = ev.key;
   var ord_k = ord(k);
   var ctrl_k = ord_k & 0x1f;
   
   // NB: send SS3 versions of cursor keys (e.g. \x1bOA) instead of
   // CSI version (e.g. \x1b[A) since htop requires it
   // see: stackoverflow.com/questions/13585131/keyboard-transmit-mode-in-vt100-terminal-emulator

   if (!admin.console.is_char_oriented) {
   
      // line-oriented
      if (!called_from_w3_input) return;     // ignore the global keydown events
      var ctrl_s = k.toUpperCase();
      var ok = true;
      if (ev.ctrlKey && 'CDPN\\'.includes(ctrl_s)) ; else
      if (k == 'ArrowUp') k = '\x1bOA'; else
      if (k == 'ArrowDown') k = '\x1bOB'; else
      if (k == 'ArrowRight') k = '\x1bOC'; else
      if (k == 'ArrowLeft') k = '\x1bOD'; else
         ok = false;

      if (ok) {
         if (ev.ctrlKey) {
            //console.log('console_key_cb LINE: CTRL ^'+ ctrl_s +'('+ ctrl_k +') w3_input='+ called_from_w3_input);
            if (ctrl_k <= 0xff)
               ext_send('SET console_oob_key='+ ctrl_k);
         } else {
            //console.log('console_key_cb LINE: k='+ JSON.stringify(k) +' w3_input='+ called_from_w3_input);
	         ext_send('SET console_w2c='+ encodeURIComponent(k));
         }
         w3_scrollDown('id-console-msg');    // scroll to bottom on input
      }
   } else
   
   if (!ev.metaKey) {
   
      // character-oriented
      if (called_from_w3_input) return;      // ignore the w3_input keydown events
	   //event_dump(ev, 'CHAR:', 1);
      var k2 = k, ok = true, redo = false;

      if (k.length == 1)      { k2 = k; } else
      if (k == 'Enter')       { k2 = '\r';   redo = true; } else
      if (k == 'Backspace')   { k2 = '\x7f'; redo = true; } else
      if (k == 'Tab')         { k2 = '\t';   redo = true; } else
      if (k == 'Escape')      { k2 = '\x1b'; redo = true; } else
      if (k == 'ArrowUp')     { k2 = '\x1bOA'; } else
      if (k == 'ArrowDown')   { k2 = '\x1bOB'; } else
      if (k == 'ArrowRight')  { k2 = '\x1bOC'; } else
      if (k == 'ArrowLeft')   { k2 = '\x1bOD'; } else
      if (k == 'F1')          { k2 = '\x1bOP'; } else
      if (k == 'F2')          { k2 = '\x1bOQ'; } else
      if (k == 'F3')          { k2 = '\x1bOR'; } else
      if (k == 'F4')          { k2 = '\x1bOS'; } else
      if (k == 'F5')          { k2 = '\x1b[15~'; } else
      if (k == 'F6')          { k2 = '\x1b[17~'; } else
      if (k == 'F7')          { k2 = '\x1b[18~'; } else
      if (k == 'F8')          { k2 = '\x1b[19~'; } else
      if (k == 'F9')          { k2 = '\x1b[20~'; } else
      if (k == 'F10')         { k2 = '\x1b[21~'; } else
         ok = false;
      
      if (redo) { ord_k = ord(k2); ctrl_k = ord_k & 0x1f; }
      var ctrl = ev.ctrlKey;
      
      // hack to get clipboard paste on Windows without sacrificing ctrl-v (nano "page next")
      if (kiwi_isWindows() && ctrl && k == 'v') {
         //console.log('Windows ctrl-v paste_state='+ admin.console.paste_state);
         
         if (admin.console.paste_state == 0) {
            admin.console.paste_timeout = setTimeout(
               function() {
                  // happened once within window -- treat as regular ctrl-v
                  ext_send('SET console_oob_key='+ (ord('v') & 0x1f));
                  admin.console.paste_state = 0;
               }, 500
            );
            admin.console.paste_state = 1;
            ok = false;
         } else {
            // happened twice within window -- let paste event through
            kiwi_clearTimeout(admin.console.paste_timeout);
            admin.console.paste_state = 0;
            return;
         }
      }

      if (0 && dbgUs) {
         var ctrl1 = (k2.length == 1 && ord_k < 32);  // not ev.ctrlKey but still single char with ord_k < 32
         var esc = (k2.length > 1);
         var del = (k2.length == 1 && ord_k == 127);
         var k_s = ctrl? k2.toUpperCase() : (ctrl1? ('\\'+ chr(ord_k + 96)) : (del? 'del' : (esc? k : k2)));
         var ord_s =  esc? '' : ( '('+ (ctrl? ctrl_k : ord_k) +')' );
         console.log('console_key_cb CHAR: '+ (ctrl? 'CTRL ^':'') + k_s + ord_s +
            ' len='+ k.length +'|'+ k2.length +' w3_input='+ called_from_w3_input +' ok='+ ok);
      }

      if (ok) {
         if (ctrl) {
            if (ctrl_k <= 0xff)
               ext_send('SET console_oob_key='+ ctrl_k);
         } else {
            // htop requires multi-char sequences (e.g. arrow keys) to be written to server-side pty together
            // so use console_w2c= instead of repeated console_oob_key=
	         ext_send('SET console_w2c='+ encodeURIComponent(k2));
         }
         admin.console.must_scroll_down = true;
      }
   }

   // prevent Firefox "quick find" popup from appearing with ' and / keys
   // but let meta keys go through for things like page reload (meta-R), cut/paste etc.
   if (!ev.metaKey)
      ev.preventDefault();
}

// paste single char every 10 msec
function console_paste_char(i)
{
   var c = admin.console.pasted_text[i];
   //console.log(i +'>>> '+ c);
   ext_send('SET console_w2c='+ encodeURIComponent(c));
   i++;
   if (i < admin.console.pasted_text_len) {
	   setTimeout(function(i) { console_paste_char(i); }, 10, i);
	}
}

// paste multiple chars every 10 msec
function console_paste_chars(s)
{
   var sl = Math.min(s.length, 32);
   var s1 = s.slice(0, sl);
   var s2 = s.slice(sl);
   ext_send('SET console_w2c='+ encodeURIComponent(s1));
   if (s2 != '') {
	   setTimeout(function(s) { console_paste_chars(s); }, 10, s2);
	}
}

function console_paste_cb(ev)
{
	//event_dump(ev, 'console_paste_cb', 1);
	//console.log(ev);
   if (admin.console.is_char_oriented) {
	   var s = ev.clipboardData.getData('text');
      //admin.console.pasted_text = s.split('');
      //admin.console.pasted_text_len = admin.console.pasted_text.length;
      //console.log(admin.console.pasted_text);
      //console.log(admin.console.pasted_text_len);
      //console_paste_char(0);
      console_paste_chars(s);
   }
	ev.preventDefault();
}

function console_ctrl_button_cb(id, ch)
{
   console.log('console_ctrl_button_cb ch='+ ord(ch));
   ext_send('SET console_oob_key='+ (ord(ch) & 0x1f));
}

function console_calc_rows_cols(init)
{
   var h_msgs = parseInt(w3_el('id-console-msg').style.height) - /* margins +5 */ 25;
   var h_msg = 15.6;
   var h_ratio = h_msgs / h_msg;
   var rows = Math.floor(h_ratio);
   if (rows < 1) rows = 1;

   var w_msgs = parseInt(w3_el('id-console-msg').style.width) - /* margins +5 */ 25;
   var w_msg = 7.4;
   var w_ratio = w_msgs / w_msg;
   var cols = w3_clamp(Math.floor(w_ratio), 1, 256);

   if (1 && dbgUs)
      w3_innerHTML('id-console-debug', 'h_msgs='+ h_msgs +' rows: '+ h_ratio.toFixed(2) +' <x1>'+ rows +'</x1>  ' +
         'w_msgs='+ w_msgs +' cols: '+ w_ratio.toFixed(2) +' <x1>'+ cols +'</x1>');

   if (init || rows != admin.console.rows || cols != admin.console.cols) {
      //console_nv('$console_calc_rows_cols', {init}, {rows}, {cols});
      //kiwi_trace('$');
      kiwi_clearTimeout(admin.resize_timeout);
      var update_size = function() {
         admin.console.resized = true;
         // let server-side know so it can send a TIOCSWINSZ to libcurses et al
         ext_send('SET console_rows_cols='+ rows +','+ cols);
         admin.console.rows = rows;
         admin.console.cols = cols;
      };
      if (init) {
         update_size();
      } else {
         admin.resize_timeout = setTimeout(update_size, 1000);
      }
   }
}

function console_connect_cb(id)
{
   //console.log('console_connect_cb id='+ id);
   if (admin.console_open) return;
   
   console_calc_rows_cols(1);
	ext_send('SET console_open');
   console_is_char_oriented();
   admin.console_open = true;
}

function console_cmd_cb(id, cb_param)
{
   //console.log('console_cmd_cb id='+ id +' cb_param='+ cb_param);
   var delay = 1;
   
   if (!admin.console_open) {
      console_calc_rows_cols(1);
	   ext_send('SET console_open');
      console_is_char_oriented();
      admin.console_open = true;
      delay = 1000;
   }
   
	setTimeout(function() {
	   var a = cb_param.split('|');
	   var cb = a[0];
	   var cmd = a[1];
      //console.log('console_cmd_cb: cmd='+ cmd);
      if (admin.console.is_char_oriented) {
         cmd = cmd.replace('&vbar;', '|');
         ext_send('SET console_w2c='+ encodeURIComponent(cmd +'\n'));
         w3_scrollDown('id-console-msg');    // scroll to bottom on input
      } else {
	      w3_input_force('id-console-line-input', cb, cmd);
	   }
	}, delay);
}

function console_resize()
{
	var el = w3_el('id-console-msg');
	if (!el) return;
	var console_height = window.innerHeight - w3_el("id-admin-header-container").clientHeight
	   - (admin.console.always_char_oriented? 110 : (admin.console.isMobile? 120 : 150));
	el.style.height = px(console_height);
	var console_width = window.innerWidth - 65;
	el.style.width = px(console_width);
	//w3_innerHTML('id-console-debug', window.innerHeight +' '+ w3_el("id-admin-header-container").clientHeight +' '+ console_height);

   console_calc_rows_cols(0);
}

function console_focus(id)
{
	document.addEventListener("keydown", console_key_cb, false);
	document.addEventListener("paste", console_paste_cb, false);
	console_resize();
}

function console_blur(id)
{
	document.removeEventListener("keydown", console_key_cb, false);
	document.removeEventListener("paste", console_paste_cb, false);
}


////////////////////////////////
// extensions, in admin_sdr.js
////////////////////////////////


////////////////////////////////
// security
////////////////////////////////

function security_html()
{
   // Let cfg.chan_no_pwd retain values > rx_chans if it was set when another configuration
   // was used. Just clamp the menu value to the current rx_chans;
	var chan_no_pwd = ext_get_cfg_param('chan_no_pwd', 0);
	chan_no_pwd = Math.min(chan_no_pwd, rx_chans - 1);
   var chan_no_pwd_u = { 0:'none' };
   for (var i = 1; i < rx_chans; i++)
      chan_no_pwd_u[i] = i.toFixed(0);

	var s1 =
	/*
		w3_div('w3-valign',
			'<header class="ui-admin-warning"><h5>' +
			'Passwords are now stored in an encrypted format. After the page is reloaded the ' +
			'password fields will show "(encrypted)" instead of showing the passwords in the clear. <br>' +
			'As before, you may change passwords at any time and also set an empty password if, for example, ' +
			'you want to allow user connections without needing a password. <br>' +
			'If below "Admin auto-login from local net even if password set" is set to "No", ' +
			'<i>and you forget the admin password</i>, then you\'ll have no way to bring up the admin page. <br>' +
			'In that case the only way to recover is to edit admin.json in the OpenSDR config folder and remove the password fields manually.' +
			'</h5></header>'
		) +
	*/

		'<hr>' +
		w3_inline_percent('w3-container/w3-hspace-16 w3-text-teal',
			w3_div('',
            w3_switch_label('', 'User auto-login from local net<br>even if password set?',
               'Yes', 'No', 'adm.user_auto_login', adm.user_auto_login, 'admin_radio_YN_cb')
			), 25,

			w3_div('w3-center',
				w3_select('w3-width-auto', 'Number of channels<br>not requiring a password<br>even if password set',
					'', 'chan_no_pwd', chan_no_pwd, chan_no_pwd_u, 'admin_select_cb'),
				w3_div('w3-margin-T-8 w3-text-black',
					'Set this and a password to create two sets of channels. ' +
					'Some that have open-access requiring no password and some that are password protected.'
				)
			), 30,

			w3_div(''), 1,

			w3_div('',
				w3_input('w3-encrypted', 'User password', 'adm.user_password', '', 'security_set_upw_cb',
					'No password set: unrestricted Internet access to SDR')
			), 40
		) +

		'<hr>' +
		w3_inline_percent('w3-container/w3-hspace-16 w3-text-teal',
			w3_div('',
            w3_switch_label('', 'Admin auto-login from local net<br>even if password set?',
               'Yes', 'No', 'adm.admin_auto_login', adm.admin_auto_login, 'admin_radio_YN_cb')
			), 25,

			w3_div('w3-text-teal',
				''
			), 30,

			w3_div(''), 1,

			w3_div('',
				w3_input('w3-encrypted', 'Admin password', 'adm.admin_password', '', 'security_set_apw_cb',
					'No password set: no admin access from Internet allowed')
			), 40
		);

   var s2 =
		'<hr>' +
		w3_inline_percent('w3-container/w3-hspace-16 w3-text-teal',
			w3_div('',
            w3_switch_label('', 'Allow GPS timestamp information <br> to be sent on the network?',
               'Yes', 'No', 'adm.GPS_tstamp', adm.GPS_tstamp, 'admin_radio_YN_cb')
			), 25,

			w3_div('w3-text-black',
				'Set to "No" to prevent timestamp information from your GPS ' +
				'(assuming it is working) from being used by applications on the Internet ' +
				'such as the TDoA service. You would only do this if you had some concern ' +
				'about your publicly-listed Device participating in these kinds of projects. '
			), 33,

			w3_div('w3-text-black'), 1,

			w3_div('w3-text-black',
				'However we expect most owners will want to participate and we encourage ' +
				'you to do so. Your precise GPS location is not revealed by the timestamp information. '
			), 33
		);

   var s3 =
		'<hr>' +
		w3_inline_percent('w3-container/w3-hspace-16 w3-text-teal',
			w3_div('',
            w3_switch_label('', 'Automatically reload admin page <br> if server stops responding?',
               'Yes', 'No', 'adm.admin_keepalive', adm.admin_keepalive, 'admin_radio_YN_cb')
			), 25,

			w3_div('w3-text-black',
			   'Default "Yes". If set to "No" only a warning message will be displayed if the server ' +
			   'or network closes the connection.'
			), 33,

			w3_div('w3-text-black'), 1,

			w3_div('w3-text-black',
			   ''
			), 33
		) +
		'<hr>';

   var content =
      admin_page_header('ACCESS', 'Security',
         'Protect listener and administrator access and configure session resilience.') +
      '<div class="ui-admin-section-grid">' +
         admin_section('Passwords & listener access',
            'Set listener and administrator credentials, local auto-login and open channels', s1,
            'ui-admin-section-wide') +
         admin_section('Admin session resilience',
            'Choose how the admin interface responds when the server connection is lost', s3,
            'ui-admin-section-wide') +
      '</div>';
	return w3_div('id-security w3-hide ui-admin-security', content);
}

function security_focus(id)
{
	admin_set_decoded_value('adm.user_password');
	admin_set_decoded_value('adm.admin_password');
	//w3_el('id-security-json').innerHTML = w3_div('w3-padding w3-scroll', JSON.stringify(cfg));
}

function security_set_upw_cb(path, val, first)
{
   adm.user_pwd_seq = +adm.user_pwd_seq + 1;
   w3_string_set_cfg_cb(path, val, first);
}

function security_set_apw_cb(path, val, first)
{
   adm.admin_pwd_seq = +adm.admin_pwd_seq + 1;
   w3_string_set_cfg_cb(path, val, first);
}


////////////////////////////////
// admin
////////////////////////////////

var admin_colors = [
	'w3-hover-red',
	'w3-hover-blue',
	'w3-hover-purple',
	'w3-hover-black',
	'w3-hover-aqua',
	'w3-hover-pink',
	'w3-hover-yellow',
	'w3-hover-amber',
	'w3-hover-green',
	'w3-hover-orange',
	'w3-hover-grey',
	'w3-hover-lime',
	'w3-hover-indigo',
	'w3-hover-brown',
	'w3-hover-teal',
	'w3-hover-blue-grey'
];

function admin_main()
{
	ext_send("SET browser="+ navigator.userAgent);
	window.addEventListener("resize", admin_resize);
}

function admin_resize()
{
	log_resize();
	console_resize();
}

var usage = {
   metric: 'listener_minutes',
   heatmap: null,
   summary: null,
   selected_epoch: null,
   update_interval: null
};

function usage_html()
{
   return w3_div('id-usage w3-hide ui-admin-usage',
      '<header class="ui-admin-page-header">' +
         '<div><span>RECEIVER ANALYTICS</span><h2>Usage</h2></div>' +
         '<p>UTC activity summaries with privacy-preserving visitor identifiers.</p>' +
      '</header>' +
      '<section class="ui-usage-summary" id="id-usage-summary">' +
         '<div class="ui-usage-empty">Waiting for usage data</div>' +
      '</section>' +
      '<section class="ui-admin-section">' +
         '<header><div><h3>Monthly trend</h3>' +
            '<p>Daily listener time for the current UTC month.</p></div></header>' +
         '<div id="id-usage-month" class="ui-usage-chart"><div class="ui-usage-empty">Loading monthly trend</div></div>' +
      '</section>' +
      '<section class="ui-admin-section">' +
         '<header><div><h3>Visitor geography</h3>' +
            '<p>Country and region distribution over the last seven UTC days.</p></div></header>' +
         '<div id="id-usage-geo" class="ui-usage-chart"><div class="ui-usage-empty">Loading geographic distribution</div></div>' +
      '</section>' +
      '<section class="ui-admin-section ui-usage-heatmap-section">' +
         '<header><div><h3>Activity heatmap</h3>' +
            '<p>Past seven UTC days in one-hour cells. Select a cell for detailed activity.</p></div>' +
            '<label class="ui-usage-metric">Metric ' +
               '<select id="id-usage-metric" onchange="usage_metric_change(this.value)">' +
                  '<option value="listener_minutes">Listener minutes</option>' +
                  '<option value="sessions">Session starts</option>' +
                  '<option value="unique">Estimated unique visitors</option>' +
               '</select>' +
            '</label>' +
         '</header>' +
         '<div class="ui-usage-heatmap-hours" id="id-usage-heatmap-hours"></div>' +
         '<div class="ui-usage-heatmap" id="id-usage-heatmap">' +
            '<div class="ui-usage-empty">Loading seven-day heatmap</div>' +
         '</div>' +
         '<div class="ui-usage-legend"><span>Less active</span><i></i><i></i><i></i><i></i><i></i><span>More active</span></div>' +
      '</section>' +
      '<div class="ui-admin-status-grid ui-usage-detail-grid">' +
         '<section class="ui-admin-section">' +
            '<header><div><h3>Selected day</h3><p>Hourly activity for the selected UTC date.</p></div></header>' +
            '<div id="id-usage-day" class="ui-usage-chart"><div class="ui-usage-empty">Select a heatmap cell</div></div>' +
         '</section>' +
         '<section class="ui-admin-section">' +
            '<header><div><h3>Selected hour</h3><p>Frequency, extension, and geographic activity.</p></div></header>' +
            '<div id="id-usage-hour"><div class="ui-usage-empty">Select a heatmap cell</div></div>' +
         '</section>' +
      '</div>' +
      '<section class="ui-admin-section">' +
         '<header><div><h3>Recent sessions</h3>' +
            '<p>30-day detail uses keyed IP hashes; raw addresses are never shown or stored.</p></div></header>' +
         '<div id="id-usage-recent"><div class="ui-usage-empty">Select a heatmap cell</div></div>' +
      '</section>' +
      '<section class="ui-admin-section ui-usage-controls">' +
         '<header><div><h3>Collection controls</h3><p>Report writes occur only at UTC hour boundaries.</p></div></header>' +
         '<div class="ui-usage-control-row">' +
            '<label><input id="id-usage-enabled" type="checkbox" onchange="usage_enabled_change(this.checked)"> Enable usage tracking</label>' +
            '<button class="w3-button w3-red" onclick="usage_delete_click()">Delete all usage data</button>' +
         '</div>' +
         '<div id="id-usage-status" class="ui-admin-status-note"></div>' +
      '</section>'
   );
}

function usage_focus()
{
   usage_refresh();
   kiwi_clearInterval(usage.update_interval);
   usage.update_interval = setInterval(usage_refresh, 10000);
}

function usage_blur()
{
   kiwi_clearInterval(usage.update_interval);
}

function usage_refresh()
{
   var month = new Date().toISOString().slice(0, 7);
   ext_send('SET usage_summary');
   ext_send('SET usage_month month='+ month);
   ext_send('SET usage_geo days=7');
   ext_send('SET usage_heatmap days=7 metric='+ usage.metric);
}

function usage_metric_change(metric)
{
   usage.metric = metric;
   ext_send('SET usage_heatmap days=7 metric='+ usage.metric);
}

function usage_enabled_change(enabled)
{
   ext_send('SET usage_enabled='+ (enabled? 1:0));
}

function usage_delete_click()
{
   if (!confirm('Delete all usage reports and reset the private visitor hash key?')) return;
   ext_send('SET usage_delete=DELETE');
}

function usage_duration(seconds)
{
   seconds = Math.max(0, +seconds || 0);
   if (seconds < 60) return seconds.toFixed(0) +'s';
   if (seconds < 3600) return (seconds / 60).toFixed(1) +'m';
   return (seconds / 3600).toFixed(1) +'h';
}

function usage_summary_cb(o)
{
   usage.summary = o;
   var cards = [
      ['Today listener time', usage_duration(o.today_listener_seconds)],
      ['Today sessions', (+o.today_sessions || 0).toLocaleString()],
      ['Today estimated unique', (+o.today_unique || 0).toLocaleString()],
      ['Today peak', (+o.today_peak || 0).toLocaleString()],
      ['Month listener time', usage_duration(o.month_listener_seconds)],
      ['Month sessions', (+o.month_sessions || 0).toLocaleString()],
      ['Month estimated unique', (+o.month_unique || 0).toLocaleString()],
      ['Analytics memory', ((+o.memory_bytes || 0) / 1024).toFixed(1) +' KiB']
   ];
   w3_innerHTML('id-usage-summary', cards.map(function(card) {
      return '<div class="ui-usage-summary-card"><span>'+ card[0] +'</span><strong>'+ card[1] +'</strong></div>';
   }).join(''));
   var enabled = w3_el('id-usage-enabled');
   if (enabled) enabled.checked = !!o.enabled;
   var status = o.last_error? 'Last write error: '+ o.last_error :
      'Unique visitors are approximate. Current-hour activity is held in bounded memory.';
   w3_innerHTML('id-usage-status', status);
}

function usage_month_cb(o)
{
   var days = (o.days || []).filter(function(day) { return day.available; });
   w3_innerHTML('id-usage-month',
      '<h4>'+ (o.month || '') +' UTC listener minutes</h4>' +
      usage_bar_chart(days, 'listener_minutes', function(day) {
         return day.date.slice(8) + (day.partial? ' *':'');
      })
   );
}

function usage_geo_cb(o)
{
   if (o.error) {
      w3_innerHTML('id-usage-geo', '<div class="ui-usage-empty">Geographic report unavailable</div>');
      return;
   }
   var regions = (o.regions || []).sort(function(a,b) {
      return b.seconds - a.seconds || b.sessions - a.sessions;
   }).slice(0, 20);
   if (!regions.length) {
      w3_innerHTML('id-usage-geo', '<div class="ui-usage-empty">No geographic activity recorded</div>');
      return;
   }
   var total = +o.total_seconds || 0;
   var max = Math.max.apply(null, regions.map(function(region) { return +region.seconds || 0; }).concat([1]));
   var bars = '<div class="ui-usage-bars">'+ regions.map(function(region) {
      var seconds = +region.seconds || 0;
      return '<div class="ui-usage-bar-row"><span>'+ kiwi_clean_html(String(region.label || 'Unknown')) +'</span>' +
         '<div><i style="width:'+ (seconds / max * 100).toFixed(1) +'%"></i></div>' +
         '<strong>'+ usage_duration(seconds) +'</strong></div>';
   }).join('') +'</div>';
   var rows = regions.map(function(region) {
      var seconds = +region.seconds || 0;
      var share = total? seconds / total * 100:0;
      return '<tr><td>'+ kiwi_clean_html(String(region.label || 'Unknown')) +'</td>' +
         '<td>'+ (+region.sessions || 0).toLocaleString() +'</td>' +
         '<td>'+ usage_duration(seconds) +'</td><td>'+ share.toFixed(1) +'%</td></tr>';
   }).join('');
   var coverage = (+o.hours_available || 0) +'/'+ (+o.hours_expected || 0) +' hourly periods available';
   var note = 'Session counts represent session starts; listener share represents time spent.';
   if (o.overflow) note += ' Bounded geography overflow: '+ (+o.overflow).toLocaleString() +'.';
   w3_innerHTML('id-usage-geo',
      '<div class="ui-usage-geo-summary"><strong>'+ (+o.total_sessions || 0).toLocaleString() +
      '</strong><span>sessions</span><strong>'+ usage_duration(total) +
      '</strong><span>listener time</span></div>'+ bars +
      '<div class="ui-usage-table-wrap"><table class="ui-usage-table"><thead><tr>' +
      '<th>Country / region</th><th>Sessions</th><th>Listener time</th><th>Share</th>' +
      '</tr></thead><tbody>'+ rows +'</tbody></table></div>' +
      '<p class="ui-admin-status-note">'+ coverage +'. '+ note +'</p>');
}

function usage_heatmap_cb(o)
{
   usage.heatmap = o;
   var cells = o.cells || [];
   var values = cells.map(function(cell) { return cell.available? (+cell[usage.metric] || 0):0; });
   var max = Math.max.apply(null, values.concat([1]));
   var hours = '<span></span>';
   for (var h = 0; h < 24; h++) hours += '<span>'+ String(h).padStart(2, '0') +'</span>';
   w3_innerHTML('id-usage-heatmap-hours', hours);

   var rows = '';
   for (var day = 0; day < 7; day++) {
      var dayCells = cells.slice(day * 24, day * 24 + 24);
      var first = dayCells[0];
      var label = first? new Date(first.start * 1000).toISOString().slice(5, 10): '--';
      rows += '<div class="ui-usage-heatmap-row"><span class="ui-usage-day-label">'+ label +'</span>';
      dayCells.forEach(function(cell) {
         var value = cell.available? (+cell[usage.metric] || 0):0;
         var level = cell.available? Math.max(0.08, value / max):0;
         var dt = new Date(cell.start * 1000).toISOString().slice(0, 13) +':00 UTC';
         var title = dt +' | '+ value.toFixed(usage.metric == 'listener_minutes'? 1:0) +' '+ usage.metric.replace('_', ' ') +
            ' | peak '+ (+cell.peak || 0);
         rows += '<button class="ui-usage-heat-cell'+ (cell.partial? ' is-partial':'') +
            (cell.available? '':' is-unavailable') +'" style="--usage-level:'+ level.toFixed(3) +'" ' +
            'title="'+ title +'" aria-label="'+ title +'" onclick="usage_heatmap_click('+ cell.start +')">' +
            '<span>'+ (cell.available? (usage.metric == 'listener_minutes'? value.toFixed(0):value):'') +'</span></button>';
      });
      rows += '</div>';
   }
   w3_innerHTML('id-usage-heatmap', rows);
}

function usage_heatmap_click(epoch)
{
   usage.selected_epoch = epoch;
   var d = new Date(epoch * 1000);
   var date = d.toISOString().slice(0, 10);
   var hour = d.getUTCHours();
   ext_send('SET usage_day date='+ date);
   ext_send('SET usage_hour date='+ date +' hour='+ hour);
   ext_send('SET usage_recent date='+ date +' page=0 limit=50');
}

function usage_bar_chart(items, valueKey, labelFn)
{
   if (!items || !items.length) return '<div class="ui-usage-empty">No activity recorded</div>';
   var max = Math.max.apply(null, items.map(function(item) { return +item[valueKey] || 0; }).concat([1]));
   return '<div class="ui-usage-bars">'+ items.map(function(item) {
      var value = +item[valueKey] || 0;
      return '<div class="ui-usage-bar-row"><span>'+ kiwi_clean_html(String(labelFn(item))) +'</span>' +
         '<div><i style="width:'+ (value / max * 100).toFixed(1) +'%"></i></div>' +
         '<strong>'+ (valueKey == 'seconds'? usage_duration(value):value.toFixed(1)) +'</strong></div>';
   }).join('') +'</div>';
}

function usage_day_cb(o)
{
   var hours = (o.hours || []).map(function(item) {
      return { label: String(item.hour).padStart(2, '0'), value: item.available? item.listener_minutes:0, partial:item.partial };
   });
   w3_innerHTML('id-usage-day',
      '<h4>'+ o.date +' UTC listener minutes</h4>' +
      usage_bar_chart(hours, 'value', function(item) { return item.label +':00'+ (item.partial? ' *':''); })
   );
}

function usage_hour_cb(o)
{
   if (o.available === false || o.error) {
      w3_innerHTML('id-usage-hour', '<div class="ui-usage-empty">No hourly report available</div>');
      return;
   }
   var avg = o.concurrency_samples? o.concurrency_sum / o.concurrency_samples:0;
   var html = '<div class="ui-usage-hour-summary">' +
      '<strong>'+ usage_duration(o.listener_seconds) +'</strong><span>listener time</span>' +
      '<strong>'+ (+o.sessions || 0) +'</strong><span>sessions</span>' +
      '<strong>'+ (+o.unique_estimate || 0) +'</strong><span>estimated unique</span>' +
      '<strong>'+ avg.toFixed(2) +'</strong><span>average concurrent</span></div>';
   var freq = (o.frequencies || []).sort(function(a,b) { return b.seconds - a.seconds; }).slice(0, 12);
   var exts = (o.extensions || []).sort(function(a,b) { return b.seconds - a.seconds; }).slice(0, 10);
   var geo = (o.geography || []).sort(function(a,b) { return b.seconds - a.seconds; }).slice(0, 10);
   html += '<h4>Top frequencies</h4>' +
      usage_bar_chart(freq, 'seconds', function(item) { return item.khz +' kHz '+ item.mode; }) +
      '<h4>Extensions</h4>' +
      usage_bar_chart(exts, 'seconds', function(item) { return item.name; }) +
      '<h4>Country / region</h4>' +
      usage_bar_chart(geo, 'seconds', function(item) { return item.label; });
   if (o.frequency_overflow || o.geography_overflow)
      html += '<p class="ui-usage-overflow">Bounded aggregate overflow: frequency '+ (+o.frequency_overflow || 0) +
         ', geography '+ (+o.geography_overflow || 0) +'.</p>';
   w3_innerHTML('id-usage-hour', html);
}

function usage_recent_cb(o)
{
   var sessions = o.sessions || [];
   if (!sessions.length) {
      w3_innerHTML('id-usage-recent', '<div class="ui-usage-empty">No completed sessions for this date</div>');
      return;
   }
   var html = '<div class="ui-usage-table-wrap"><table class="ui-usage-table"><thead><tr>' +
      '<th>Start UTC</th><th>Duration</th><th>Visitor hash</th><th>Callsign</th><th>Country / region</th><th>Client</th>' +
      '<th>Start</th><th>End</th></tr></thead><tbody>';
   sessions.forEach(function(s) {
      html += '<tr><td>'+ new Date(s.start * 1000).toISOString().replace('T', ' ').slice(0, 19) +'</td>' +
         '<td>'+ usage_duration(s.duration) +'</td><td><code>'+ kiwi_clean_html(String(s.visitor_hash || '')) +'</code></td>' +
         '<td>'+ kiwi_clean_html(String(s.callsign || '-')) +'</td>' +
         '<td>'+ kiwi_clean_html(String(s.geo || 'Unknown')) +'</td>' +
         '<td>'+ kiwi_clean_html(String(s.client || '')) +'</td>' +
         '<td>'+ (+s.start_khz || 0) +' kHz '+ kiwi_clean_html(String(s.start_mode || '')) +'</td>' +
         '<td>'+ (+s.end_khz || 0) +' kHz '+ kiwi_clean_html(String(s.end_mode || '')) +'</td></tr>';
   });
   html += '</tbody></table></div>';
   w3_innerHTML('id-usage-recent', html);
}

function kiwi_ws_open(conn_type, cb, cbp)
{
	return open_websocket(conn_type, cb, cbp, admin_msg, admin_recv, null, admin_close);
}

////////////////////////////////
// soft sdr / hardware (opensdr.conf)
////////////////////////////////

var soft_sdr_state = {
   pending_restart: false,
   loaded: false
};

function soft_sdr_field(id, label, input_html, desc)
{
   return '<div class="ui-admin-control-field">' +
      '<label class="ui-admin-control-field-title" for="'+ id +'">'+ label +'</label>' +
      (desc? '<div class="ui-admin-control-field-desc">'+ desc +'</div>' : '') +
      '<div style="margin-top:8px;">'+ input_html +'</div>' +
   '</div>';
}

function soft_sdr_input(key, placeholder, type)
{
   var id = 'id-soft-sdr-' + key;
   return '<input id="'+ id +'" data-soft-key="'+ key +'" class="w3-input ui-input" type="'+ (type || 'text') +'" placeholder="'+ (placeholder || '') +'">';
}

function soft_sdr_select(key, options, onchange_fn)
{
   var id = 'id-soft-sdr-' + key;
   var oc = onchange_fn ? (' onchange="'+ onchange_fn +'"') : '';
   var html = '<select id="'+ id +'" data-soft-key="'+ key +'" class="w3-select ui-select"'+ oc +'>';
   options.forEach(function(opt) {
      html += '<option value="'+ opt[0] +'">'+ opt[1] +'</option>';
   });
   html += '</select>';
   return html;
}

function soft_sdr_html()
{
   var actions_body =
      '<div class="ui-admin-control-actions ui-soft-sdr-top-actions">' +
         '<div class="ui-admin-control-action">' +
            '<div class="ui-admin-control-action-copy">' +
               '<div class="ui-admin-control-action-title">Save configuration</div>' +
               '<div id="id-soft-sdr-status" class="ui-admin-control-action-desc">' +
                  'Settings are stored in <code>opensdr.conf</code>. Restart the server to apply changes.' +
               '</div>' +
            '</div>' +
            '<div class="ui-soft-sdr-buttons">' +
               '<button type="button" class="w3-btn ui-button" onclick="soft_sdr_focus()">Reload</button>' +
               '<button type="button" class="w3-btn ui-button w3-aqua" onclick="soft_sdr_save(false)">Save</button>' +
            '</div>' +
         '</div>' +
         '<div class="ui-admin-control-action">' +
            '<div class="ui-admin-control-action-copy">' +
               '<div class="ui-admin-control-action-title">Apply &amp; restart</div>' +
               '<div id="id-soft-sdr-runtime" class="ui-admin-control-action-desc">Loading live SDR status...</div>' +
            '</div>' +
            '<button type="button" class="w3-btn ui-button w3-green ui-admin-control-action-button" onclick="soft_sdr_save(true)">Save &amp; Restart</button>' +
         '</div>' +
      '</div>';

   var source_body =
      '<div class="ui-admin-control-fields">' +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_SRC', 'IQ Source',
            soft_sdr_select('SOFT_IQ_SRC', [
               ['auto', 'Auto'],
               ['rx888', 'RX-888 MkII (USB 3.0 · 0–32 MHz HF)'],
               ['sdrplay', 'SDRplay (API v3)'],
               ['rtlsdr', 'RTL-SDR (RTL2832U / Blog V3 & V4)'],
               ['tcp', 'TCP IQ (GNU Radio / SoapySDR)'],
               ['synth', 'Synthetic Sandbox']
            ], 'soft_sdr_update_visibility()'), 'Режим выбора источника сигнала') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_BAND', 'Band Mode (Scale)',
            soft_sdr_select('SOFT_IQ_BAND', [
               ['auto', 'Auto (by Center Frequency)'],
               ['hf', 'HF (0–30.72 MHz)'],
               ['vhf', 'VHF (30–300 MHz · Airband / 2m / NOAA)'],
               ['uhf', 'UHF (300–1700 MHz · 70cm / LPD / PMR)']
            ], 'soft_sdr_band_change()'), 'Автоматически сдвигает шкалу частот и стартовую частоту под выбранный диапазон') +
         soft_sdr_field('id-soft-sdr-WEBSDR_HARNESS_PORT', 'Web UI Port',
            soft_sdr_input('WEBSDR_HARNESS_PORT', '8073', 'number'), 'HTTP / WebSocket порт сервера') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_CF', 'Center Frequency (Hz)',
            soft_sdr_input('SOFT_IQ_CF', '8000000', 'number'), 'Центральная частота, Гц (HF: 8000000, VHF: 145000000, UHF: 433920000)') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_SR', 'Sample Rate (Hz)',
            soft_sdr_input('SOFT_IQ_SR', '10000000', 'number'), 'Частота дискретизации IQ, Гц') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_RX_CHANS', 'RX Audio Channels',
            soft_sdr_input('SOFT_IQ_RX_CHANS', '100', 'number'), 'Макс. аудио-слотов (1..128)') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_WF_CHANS', 'Waterfall Channels',
            soft_sdr_input('SOFT_IQ_WF_CHANS', '100', 'number'), 'Макс. водопадов (1..128)') +
      '</div>' +
      '<div id="id-soft-sdr-presets" class="ui-soft-sdr-presets">' +
         '<span class="ui-label">Presets:</span>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="sdrplay" onclick="soft_sdr_preset(5000000, 10000000, \'hf\')">HF 0–10 МГц (10M)</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="sdrplay" onclick="soft_sdr_preset(8000000, 10000000, \'hf\')">HF 3–13 МГц (10M)</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="sdrplay" onclick="soft_sdr_preset(125000000, 10000000, \'vhf\')">VHF Airband 125 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="sdrplay" onclick="soft_sdr_preset(145000000, 8000000, \'vhf\')">VHF 2m 145 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="sdrplay" onclick="soft_sdr_preset(434000000, 10000000, \'uhf\')">UHF 70cm 434 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="sdrplay" onclick="soft_sdr_preset(446000000, 8000000, \'uhf\')">UHF PMR 446 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="rtlsdr" onclick="soft_sdr_preset(7100000, 2400000, \'hf\')">HF 40m 7.1 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="rtlsdr" onclick="soft_sdr_preset(14100000, 2048000, \'hf\')">HF 20m 14.1 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="rtlsdr" onclick="soft_sdr_preset(125000000, 2400000, \'vhf\', 0)">VHF Airband 125 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="rtlsdr" onclick="soft_sdr_preset(145000000, 2400000, \'vhf\', 0)">VHF 2m 145 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="rtlsdr" onclick="soft_sdr_preset(433920000, 2400000, \'uhf\', 0)">UHF 70cm 433.92 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="rtlsdr" onclick="soft_sdr_preset(446000000, 2400000, \'uhf\', 0)">UHF PMR 446 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="tcp" onclick="soft_sdr_preset(9995000, 48000, \'hf\')">TCP HF 48 kSPS</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="tcp" onclick="soft_sdr_preset(145000000, 2400000, \'vhf\')">TCP VHF 145 МГц</button>' +
         '<button type="button" class="w3-btn ui-button" data-preset-for="tcp" onclick="soft_sdr_preset(433920000, 2400000, \'uhf\')">TCP UHF 433.92 МГц</button>' +
      '</div>';

   var sdrplay_body =
      '<div class="ui-admin-control-fields">' +
         soft_sdr_field('id-soft-sdr-SDRPLAY_USB', 'USB Transfer Mode',
            soft_sdr_select('SDRPLAY_USB', [
               ['bulk', 'BULK (0 drops @ 10 MSPS)'],
               ['isoch', 'ISOCH (legacy)']
            ]), 'BULK рекомендуется для 6–10 MSPS') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_BW', 'IF Bandwidth (kHz)',
            soft_sdr_select('SDRPLAY_BW', [
               ['0', 'Auto (by Sample Rate)'],
               ['200', '200 kHz'],
               ['300', '300 kHz'],
               ['600', '600 kHz'],
               ['1536', '1536 kHz'],
               ['5000', '5000 kHz'],
               ['6000', '6000 kHz'],
               ['7000', '7000 kHz'],
               ['8000', '8000 kHz']
            ]), 'Полоса аналогового фильтра IF') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_IF_GR', 'Manual IF Gain Reduction (dB)',
            soft_sdr_input('SDRPLAY_IF_GR', '32', 'number'), '20..59 дБ (меньше = выше усиление)') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_LNA', 'LNA State',
            soft_sdr_input('SDRPLAY_LNA', '0', 'number'), '0 = макс. усиление, больше = ослабление') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_AGC', 'Hardware AGC',
            soft_sdr_select('SDRPLAY_AGC', [
               ['1', 'On (Auto AGC, recommended)'],
               ['0', 'Off (Manual IFGR)']
            ]), 'Аппаратное АРУ драйвера SDRplay (защищает от перегруза)') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_AGC_SETPOINT', 'AGC Setpoint (dBFS)',
            soft_sdr_input('SDRPLAY_AGC_SETPOINT', '-30', 'number'), 'Целевой уровень при включённом AGC') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_ANT', 'Antenna Port',
            soft_sdr_select('SDRPLAY_ANT', [
               ['A', 'Port A'],
               ['B', 'Port B'],
               ['C', 'Port C'],
               ['HiZ', 'Hi-Z']
            ]), 'Выбор антенного входа RSP') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_PPM', 'Frequency Correction (ppm)',
            soft_sdr_input('SDRPLAY_PPM', '0', 'number'), 'Калибровка опорного генератора') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_NOTCH', 'MW/FM Notch',
            soft_sdr_select('SDRPLAY_NOTCH', [['0', 'Off'], ['1', 'On']]), 'Режекторный фильтр вещательных станций') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_DAB_NOTCH', 'DAB Notch',
            soft_sdr_select('SDRPLAY_DAB_NOTCH', [['0', 'Off'], ['1', 'On']]), 'Режекторный DAB фильтр') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_BIAST', 'Bias-T Power',
            soft_sdr_select('SDRPLAY_BIAST', [['0', 'Off'], ['1', 'On (4.7V)']]), 'Питание внешнего МШУ по кабелю') +
         soft_sdr_field('id-soft-sdr-SDRPLAY_SERIAL', 'Device Serial (optional)',
            soft_sdr_input('SDRPLAY_SERIAL', 'auto', 'text'), 'Пусто = первое найденное устройство') +
      '</div>';

   var rx888_body =
      '<div class="ui-admin-control-fields">' +
         soft_sdr_field('id-soft-sdr-RX888_SR', 'ADC Sample Rate (Real HF)',
            soft_sdr_select('RX888_SR', [
               ['64000000', '64 MSPS (0–32 MHz — full HF band)'],
               ['64800000', '64.8 MSPS (0–32.4 MHz — exact 27M XTAL)'],
               ['32000000', '32 MSPS (0–16 MHz — lower CPU/USB)'],
               ['16000000', '16 MSPS (0–8 MHz)']
            ]), 'Частота прямого 16-бит АЦП LTC2208') +
         soft_sdr_field('id-soft-sdr-RX888_ATT', 'DAT-31 RF Attenuator (dB)',
            soft_sdr_input('RX888_ATT', '0', 'number'), '0..31.5 дБ (шаг 0.5 дБ)') +
         soft_sdr_field('id-soft-sdr-RX888_GAIN', 'AD8370 VGA Gain (dB)',
            soft_sdr_input('RX888_GAIN', '10', 'number'), '-11..+34 дБ (оптимум 10..20 дБ)') +
         soft_sdr_field('id-soft-sdr-RX888_PGA', 'Front-End PGA',
            soft_sdr_select('RX888_PGA', [['1', 'On'], ['0', 'Off']]), 'Предусилитель тракта АЦП') +
         soft_sdr_field('id-soft-sdr-RX888_DITHER', 'ADC Dither',
            soft_sdr_select('RX888_DITHER', [['1', 'On (higher SFDR)'], ['0', 'Off']]), 'Дизеринг LTC2208 против спуров') +
         soft_sdr_field('id-soft-sdr-RX888_RAND', 'ADC Randomizer',
            soft_sdr_select('RX888_RAND', [['1', 'On'], ['0', 'Off']]), 'Скремблирование шины данных АЦП') +
         soft_sdr_field('id-soft-sdr-RX888_BIAS_HF', 'HF Bias-T Power',
            soft_sdr_select('RX888_BIAS_HF', [['0', 'Off'], ['1', 'On']]), 'Питание активной КВ-антенны по кабелю') +
         soft_sdr_field('id-soft-sdr-RX888_FIRMWARE', 'FX3 Firmware Image',
            soft_sdr_input('RX888_FIRMWARE', 'SDDC_FX3.img', 'text'), 'Авто-загрузка в RAM FX3 (04b4:00f3 → 00f1)') +
         soft_sdr_field('id-soft-sdr-RX888_SERIAL', 'Device Serial (optional)',
            soft_sdr_input('RX888_SERIAL', 'auto', 'text'), 'Пусто = первый найденный RX-888 MkII') +
      '</div>';

   var rtlsdr_body =
      '<div class="ui-admin-control-fields">' +
         soft_sdr_field('id-soft-sdr-RTLSDR_INDEX', 'Device Index',
            soft_sdr_input('RTLSDR_INDEX', '0', 'number'), 'Индекс USB-донгла (0 = первый)') +
         soft_sdr_field('id-soft-sdr-RTLSDR_GAIN', 'Tuner Gain (auto or dB)',
            soft_sdr_input('RTLSDR_GAIN', 'auto', 'text'), 'auto или ручное в дБ (напр. 29.7, 36.4, 49.6)') +
         soft_sdr_field('id-soft-sdr-RTLSDR_DIRECT', 'Direct Sampling Mode',
            soft_sdr_select('RTLSDR_DIRECT', [
               ['0', '0 — Quadrature (V4 / Upconverter / VHF)'],
               ['1', '1 — Direct I-branch'],
               ['2', '2 — Direct Q-branch (HF on Blog V3)']
            ]), 'Для КВ на RTL-SDR Blog V3 выбери Q-branch; для V4 или апконвертера оставь 0') +
         soft_sdr_field('id-soft-sdr-RTLSDR_OFFSET', 'Converter Offset / Shift (Hz)',
            soft_sdr_input('RTLSDR_OFFSET', '0', 'number') +
            '<div style="display:flex;flex-wrap:wrap;gap:4px;margin-top:4px">' +
               '<button type="button" class="w3-btn ui-button" style="padding:2px 6px;font-size:11px" onclick="soft_sdr_rtl_offset(0)">Off (0)</button>' +
               '<button type="button" class="w3-btn ui-button" style="padding:2px 6px;font-size:11px" onclick="soft_sdr_rtl_offset(-120000000)">SpyVerter (-120M)</button>' +
               '<button type="button" class="w3-btn ui-button" style="padding:2px 6px;font-size:11px" onclick="soft_sdr_rtl_offset(-125000000)">Ham It Up (-125M)</button>' +
               '<button type="button" class="w3-btn ui-button" style="padding:2px 6px;font-size:11px" onclick="soft_sdr_rtl_offset(-100000000)">Upconv (-100M)</button>' +
            '</div>',
            'Отрицательный для апконвертера (тюнер = CF − Offset, напр. 7.1 − (−125) = 132.1 МГц), положительный для LNB/даунконвертера') +
         soft_sdr_field('id-soft-sdr-RTLSDR_AGC', 'RTL2832U Digital AGC',
            soft_sdr_select('RTLSDR_AGC', [['0', 'Off (stable waterfall)'], ['1', 'On']]), 'Цифровая АРУ чипа RTL2832U') +
         soft_sdr_field('id-soft-sdr-RTLSDR_PPM', 'Frequency Correction (ppm)',
            soft_sdr_input('RTLSDR_PPM', '0', 'number'), 'Коррекция кварца в ppm') +
         soft_sdr_field('id-soft-sdr-RTLSDR_BIAST', 'Bias-T Power (4.5V)',
            soft_sdr_select('RTLSDR_BIAST', [['0', 'Off'], ['1', 'On']]), 'Питание МШУ (RTL-SDR Blog V3/V4)') +
         soft_sdr_field('id-soft-sdr-RTLSDR_SERIAL', 'Device Serial (optional)',
            soft_sdr_input('RTLSDR_SERIAL', 'auto', 'text'), 'Пусто = выбрать по индексу') +
      '</div>';

   var dsp_body =
      '<div class="ui-admin-control-fields">' +
         soft_sdr_field('id-soft-sdr-SOFT_WF_PYRAMID', 'Shared Per-Zoom FFT',
            soft_sdr_select('SOFT_WF_PYRAMID', [
               ['1', 'Enabled (100+ users @ ~20% CPU)'],
               ['0', 'Disabled (legacy per-user DDC)']
            ]), 'Отдельный общий FFT на каждый активный зум z0..z13') +
         soft_sdr_field('id-soft-sdr-SOFT_WF_WIN', 'Waterfall Window',
            soft_sdr_select('SOFT_WF_WIN', [
               ['bh', 'Blackman-Harris (-92 dB, recommended)'],
               ['blackman', 'Blackman (-58 dB, narrower)'],
               ['hann', 'Hanning (-31.5 dB)']
            ]), 'Оконная функция общего FFT-водопада') +
         soft_sdr_field('id-soft-sdr-SOFT_WF_FFT_THREADS', 'FFTW Worker Threads',
            soft_sdr_input('SOFT_WF_FFT_THREADS', '3', 'number'), 'Потоки FFTW для глубоких зумов (1..6)') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_DCBLOCK', 'DC Spike Removal',
            soft_sdr_select('SOFT_IQ_DCBLOCK', [['1', 'On'], ['0', 'Off']]), 'Убирает центральную несущую Zero-IF') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_GAIN_DB', 'Software Gain Trim (dB)',
            soft_sdr_input('SOFT_IQ_GAIN_DB', '0', 'number'), 'Программный сдвиг уровня IQ') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_PREBUF_MS', 'Audio Pre-Buffer (ms)',
            soft_sdr_input('SOFT_IQ_PREBUF_MS', '80', 'number'), 'Буфер аудио 20..250 мс (80 мс оптимум)') +
      '</div>';

   var tcp_body =
      '<div class="ui-admin-control-fields">' +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_PORT', 'TCP Listen Port',
            soft_sdr_input('SOFT_IQ_PORT', '5000', 'number'), '0 = отключить TCP-сервер') +
         soft_sdr_field('id-soft-sdr-SOFT_IQ_FMT', 'Sample Format',
            soft_sdr_select('SOFT_IQ_FMT', [
               ['cf32', 'cf32 (complex float32)'],
               ['cs16', 'cs16 (complex int16)']
            ]), 'Формат сэмплов от GNU Radio / SoapySDR') +
      '</div>';

   var s =
      '<div id="id-soft-sdr-form" class="ui-admin-soft-sdr">' +
         admin_page_header('HARDWARE & SDR', 'SDR & Hardware',
            'Configure RX-888 MkII, SDRplay API v3, RTL-SDR, IQ source, frequency range, shared waterfall FFT and TCP stream.') +
         '<div class="ui-admin-section-grid">' +
            admin_section('Configuration & apply',
               'Save settings to opensdr.conf and restart the server when ready',
               actions_body, 'ui-admin-section-wide') +
            admin_section('IQ Source & Band',
               'Источник сигнала, центральная частота, полоса и слоты',
               source_body) +
            admin_section('RX-888 MkII (USB 3.0 Direct ADC 0–32 MHz)',
               '16-бит АЦП LTC2208, DAT-31 аттенюатор, AD8370 VGA, dither/rand и прошивка FX3',
               rx888_body, 'id-soft-sdr-sec-rx888 w3-hide') +
            admin_section('RTL-SDR (RTL2832U / Blog V3 & V4)',
               'Индекс устройства, усиление, Direct Sampling для КВ, PPM и Bias-T',
               rtlsdr_body, 'id-soft-sdr-sec-rtlsdr w3-hide') +
            admin_section('SDRplay API v3 (RSP1 / MSI.SDR)',
               'Усиление, фильтр IF, USB-режим и антенна',
               sdrplay_body, 'id-soft-sdr-sec-sdrplay w3-hide') +
            admin_section('Waterfall Engine & IQ DSP',
               'Общий по-зумовый FFT, оконная функция и буферизация',
               dsp_body) +
            admin_section('TCP IQ Stream (GNU Radio / SoapySDR)',
               'Приём сырого IQ потока по сети',
               tcp_body, 'id-soft-sdr-sec-tcp w3-hide') +
         '</div>' +
      '</div>';

   return w3_div('id-soft_sdr w3-hide ui-admin-soft-sdr-page', s);
}

function soft_sdr_focus()
{
   ext_send('ADM soft_sdr_get');
}

function soft_sdr_band_change()
{
   var el_band = w3_el('id-soft-sdr-SOFT_IQ_BAND');
   var el_cf = w3_el('id-soft-sdr-SOFT_IQ_CF');
   var el_dir = w3_el('id-soft-sdr-RTLSDR_DIRECT');
   if (!el_band || !el_cf) return;
   var b = String(el_band.value || 'auto').toLowerCase();
   var cur_cf = parseFloat(el_cf.value) || 0;
   if (b === 'vhf' && (cur_cf < 30000000 || cur_cf >= 300000000)) {
      el_cf.value = '145000000';
      if (el_dir) el_dir.value = '0';
   } else if (b === 'uhf' && cur_cf < 300000000) {
      el_cf.value = '433920000';
      if (el_dir) el_dir.value = '0';
   } else if (b === 'hf' && cur_cf >= 30000000) {
      el_cf.value = '8000000';
   }
   var st = w3_el('id-soft-sdr-status');
   if (st) st.innerHTML = 'Режим диапазона: <b>' + b.toUpperCase() + '</b> (CF=' + ((parseFloat(el_cf.value) || 0) / 1e6).toFixed(3) + ' MHz). Нажми <b>Save &amp; Restart</b>.';
}

function soft_sdr_rtl_offset(off_hz)
{
   var el = w3_el('id-soft-sdr-RTLSDR_OFFSET');
   if (el) el.value = String(off_hz);
   var el_dir = w3_el('id-soft-sdr-RTLSDR_DIRECT');
   if (el_dir && off_hz !== 0) el_dir.value = '0';
   var el_cf = w3_el('id-soft-sdr-SOFT_IQ_CF');
   var cf_hz = el_cf ? (parseFloat(el_cf.value) || 0) : 0;
   var tuner_mhz = (cf_hz - off_hz) / 1e6;
   var st = w3_el('id-soft-sdr-status');
   if (st) {
      if (off_hz === 0) st.innerHTML = 'Конвертер выключен (Offset = 0 Hz). Нажми <b>Save &amp; Restart</b>.';
      else st.innerHTML = 'Offset = <b>' + (off_hz / 1e6).toFixed(3) + ' MHz</b> → Тюнер RTL-SDR: <b>' + tuner_mhz.toFixed(3) + ' MHz</b> (RF ' + (cf_hz / 1e6).toFixed(3) + ' MHz). Нажми <b>Save &amp; Restart</b>.';
   }
}

function soft_sdr_preset(cf, sr, band, rtl_direct)
{
   var el_cf = w3_el('id-soft-sdr-SOFT_IQ_CF');
   var el_sr = w3_el('id-soft-sdr-SOFT_IQ_SR');
   var el_band = w3_el('id-soft-sdr-SOFT_IQ_BAND');
   var el_dir = w3_el('id-soft-sdr-RTLSDR_DIRECT');
   if (el_cf) el_cf.value = String(cf);
   if (el_sr) el_sr.value = String(sr);
   if (el_band && band) el_band.value = String(band);
   if (el_dir && rtl_direct !== undefined) el_dir.value = String(rtl_direct);
   var st = w3_el('id-soft-sdr-status');
   if (st) st.innerHTML = 'Пресет подставлен: ' + (band ? '<b>' + String(band).toUpperCase() + '</b> · ' : '') + 'CF=' + (cf / 1e6).toFixed(3) + ' MHz, SR=' + (sr / 1e3).toFixed(0) + ' kSPS. Нажми <b>Save &amp; Restart</b>.';
}

function soft_sdr_effective_src()
{
   var sel_el = w3_el('id-soft-sdr-SOFT_IQ_SRC');
   var sel = sel_el ? String(sel_el.value || 'auto').toLowerCase() : 'auto';
   if (sel && sel !== 'auto') return sel;
   var mode = String(soft_sdr_state.runtime_mode || '').toLowerCase();
   if (mode.indexOf('rx-888') >= 0 || mode.indexOf('rx888') >= 0) return 'rx888';
   if (mode.indexOf('sdrplay') >= 0) return 'sdrplay';
   if (mode.indexOf('rtl') >= 0) return 'rtlsdr';
   if (mode.indexOf('tcp') >= 0) return 'tcp';
   return 'synth';
}

function soft_sdr_update_visibility()
{
   var active = soft_sdr_effective_src();
   var form = document.getElementById('id-soft-sdr-form');
   if (!form) return;

   var sections = {
      rx888:   '.id-soft-sdr-sec-rx888',
      rtlsdr:  '.id-soft-sdr-sec-rtlsdr',
      sdrplay: '.id-soft-sdr-sec-sdrplay',
      tcp:     '.id-soft-sdr-sec-tcp'
   };
   Object.keys(sections).forEach(function(k) {
      var el = form.querySelector(sections[k]);
      if (!el) return;
      if (k === active) el.classList.remove('w3-hide');
      else el.classList.add('w3-hide');
   });

   // Hide Band/CF/SR fields when active input is direct-baseband RX-888 or Synthetic
   var show_cf_sr = (active === 'sdrplay' || active === 'rtlsdr' || active === 'tcp');
   ['id-soft-sdr-SOFT_IQ_BAND', 'id-soft-sdr-SOFT_IQ_CF', 'id-soft-sdr-SOFT_IQ_SR'].forEach(function(fid) {
      var inp = document.getElementById(fid);
      var field = inp ? inp.closest('.ui-admin-control-field') : null;
      if (field) {
         if (show_cf_sr) field.classList.remove('w3-hide');
         else field.classList.add('w3-hide');
      }
   });

   // Show only presets matching the active source
   var presets_wrap = document.getElementById('id-soft-sdr-presets');
   if (presets_wrap) {
      var btns = presets_wrap.querySelectorAll('[data-preset-for]');
      var visible_cnt = 0;
      for (var i = 0; i < btns.length; i++) {
         var match = (btns[i].getAttribute('data-preset-for') === active);
         if (match) {
            btns[i].classList.remove('w3-hide');
            visible_cnt++;
         } else {
            btns[i].classList.add('w3-hide');
         }
      }
      if (visible_cnt > 0) presets_wrap.classList.remove('w3-hide');
      else presets_wrap.classList.add('w3-hide');
   }
}

function soft_sdr_cfg_cb(data)
{
   soft_sdr_state.loaded = true;
   var rt = data.runtime || {};
   var cfg_map = data.cfg || {};
   soft_sdr_state.runtime_mode = String(rt.mode || '');

   var rt_el = w3_el('id-soft-sdr-runtime');
   if (rt_el) {
      var sr_str = rt.sr ? ((rt.sr >= 1000000) ? (rt.sr / 1e6).toFixed(2) + ' MSPS' : (rt.sr / 1e3).toFixed(0) + ' kSPS') : '?';
      var cf_str = rt.cf ? (rt.cf / 1e6).toFixed(3) + ' MHz' : '0–30.72 MHz';
      var sc_lo = (rt.scale_off_khz || 0) / 1000.0;
      var sc_span = (rt.span_khz || 30720) / 1000.0;
      var sc_hi = sc_lo + sc_span;
      var band_lbl = (sc_lo >= 300) ? 'UHF' : ((sc_lo >= 30) ? 'VHF' : 'HF');
      rt_el.innerHTML =
         'Active: <b>' + kiwi_clean_html(String(rt.mode || 'Unknown')) + '</b> · ' +
         'Band <b>' + band_lbl + ' (' + sc_lo.toFixed(2) + '–' + sc_hi.toFixed(2) + ' MHz)</b> · ' +
         'CF <b>' + cf_str + '</b> · SR <b>' + sr_str + '</b> · ' +
         'Slots <b>' + (rt.rx_chans || 0) + ' RX / ' + (rt.wf_chans || 0) + ' WF</b> · ' +
         'Shared FFT: <b>' + (rt.pyr ? 'ON' : 'OFF') + '</b>';
   }

   Object.keys(cfg_map).forEach(function(k) {
      var el = w3_el('id-soft-sdr-' + k);
      if (el) el.value = String(cfg_map[k]);
   });

   soft_sdr_update_visibility();
}

function soft_sdr_save(do_restart)
{
   var form = document.getElementById('id-soft-sdr-form');
   var nodes = form ? form.querySelectorAll('[data-soft-key]') : document.querySelectorAll('[data-soft-key]');
   var lines = [];
   for (var i = 0; i < nodes.length; i++) {
      var k = nodes[i].getAttribute('data-soft-key');
      var v = String(nodes[i].value || '').trim();
      lines.push(k + '=' + v);
   }
   var st = w3_el('id-soft-sdr-status');
   if (!lines.length) {
      if (st) st.innerHTML = '<span class="w3-text-red">Ошибка: не найдены поля настроек в DOM.</span>';
      return;
   }
   soft_sdr_state.pending_restart = !!do_restart;
   if (st) st.innerHTML = 'Сохранение <code>opensdr.conf</code> (' + lines.length + ' параметров)...';
   ext_send('ADM soft_sdr_save=' + encodeURIComponent(lines.join('\n')));
}

function soft_sdr_saved_cb(res)
{
   var st = w3_el('id-soft-sdr-status');
   if (res && res.ok) {
      if (soft_sdr_state.pending_restart) {
         soft_sdr_state.pending_restart = false;
         if (st) st.innerHTML = '<span class="w3-text-green">Сохранено! Перезапуск сервера...</span>';
         admin_restart_now_cb();
      } else {
         if (st) st.innerHTML = '<span class="w3-text-green">Сохранено в <code>opensdr.conf</code>!</span> Нажми <b>Save &amp; Restart</b> или Restart в шапке для применения.';
         w3_restart_cb();
         soft_sdr_focus();
      }
   } else {
      soft_sdr_state.pending_restart = false;
      if (st) st.innerHTML = '<span class="w3-text-red">Ошибка сохранения: ' + kiwi_clean_html(String((res && res.err) || 'unknown')) + '</span>';
   }
}

////////////////////////////////
// Admin 24/7 SNR Logger
////////////////////////////////

var snr_log_state = {
   cfg: { enabled: 0, freq_khz: 4625, label: 'UVB-76', bw_hz: 3000, interval_sec: 60, keep_days: 7, in_band: 0, cur_snr: 0, cur_sig: -120, cur_noise: -120, count: 0, last_ts: 0 },
   points: [],
   view_mode: 'daily',     // 'daily' | '6h' | '24h' | '7d'
   smooth_win: 0,          // 0 = raw (no averaging), or 3 / 7 / 15 / 30 pts
   metric: 'snr',          // 'snr' | 'sig'
   show_avg: true,
   show_today: true,
   show_yesterday: true,
   show_sun: true,
   timer: null,
   hover_x: -1
};

function snr_log_html()
{
   var cfg_body =
      '<div class="ui-admin-control-actions ui-soft-sdr-top-actions" style="margin-bottom:10px">' +
         '<div class="ui-admin-control-action">' +
            '<div class="ui-admin-control-action-buttons" style="flex-wrap:wrap;gap:6px">' +
               '<button type="button" class="w3-btn w3-green" onclick="snr_log_save()">Save &amp; Apply</button>' +
               '<button type="button" class="w3-btn w3-aqua" onclick="snr_log_sample_now()">Sample Now</button>' +
               '<button type="button" class="w3-btn ui-button" onclick="snr_log_fetch_data()">Refresh</button>' +
               '<button type="button" class="w3-btn ui-button" onclick="snr_log_export_png()">Save PNG</button>' +
               '<button type="button" class="w3-btn ui-button" onclick="snr_log_export_csv()">Export CSV</button>' +
               '<button type="button" class="w3-btn w3-red" onclick="snr_log_clear()">Clear Log</button>' +
            '</div>' +
            '<div id="id-snr-log-status" class="ui-admin-control-help" style="margin-top:6px">Настройки применяются мгновенно без перезапуска сервера.</div>' +
         '</div>' +
      '</div>' +
      '<div class="ui-admin-control-fields">' +
         soft_sdr_field('id-snr-log-enabled', 'Logger Enabled',
            '<select id="id-snr-log-enabled" class="w3-select ui-input"><option value="0">Disabled</option><option value="1">Enabled (24/7 background)</option></select>',
            'Работает в фоне на 0% лишней нагрузки (прямо из общего спектра FFT, без занятия RX-слота)') +
         soft_sdr_field('id-snr-log-label', 'Station Label',
            '<input id="id-snr-log-label" type="text" class="w3-input ui-input" value="UVB-76" placeholder="UVB-76">',
            'Подпись на графике (напр. UVB-76, RWM 9996, FT8 40m)') +
         soft_sdr_field('id-snr-log-freq_khz', 'Target Frequency (kHz)',
            '<input id="id-snr-log-freq_khz" type="number" step="0.1" class="w3-input ui-input" value="4625">',
            'Частота мониторинга в кГц (должна попадать в текущую полосу приёмника)') +
         soft_sdr_field('id-snr-log-bw_hz', 'Signal Bandwidth (Hz)',
            '<input id="id-snr-log-bw_hz" type="number" step="100" min="200" max="20000" class="w3-input ui-input" value="3000">',
            'Ширина окна сигнала для пика (200..20000 Гц; 3000 Гц для SSB/жужжалки)') +
         soft_sdr_field('id-snr-log-interval_sec', 'Log Interval',
            '<select id="id-snr-log-interval_sec" class="w3-select ui-input">' +
               '<option value="10">10 sec</option>' +
               '<option value="30">30 sec</option>' +
               '<option value="60" selected>1 min (recommended)</option>' +
               '<option value="300">5 min</option>' +
               '<option value="900">15 min</option>' +
            '</select>',
            'Период записи одной точки в историю (внутри интервала замеры 2 Гц усредняются)') +
         soft_sdr_field('id-snr-log-keep_days', 'History Retention',
            '<select id="id-snr-log-keep_days" class="w3-select ui-input">' +
               '<option value="1">1 day</option>' +
               '<option value="3">3 days</option>' +
               '<option value="7" selected>7 days</option>' +
               '<option value="14">14 days</option>' +
               '<option value="30">30 days</option>' +
            '</select>',
            'Глубина хранения CSV (config/snr_logger.csv) для расчёта среднего профиля') +
         soft_sdr_field('id-snr-log-location', 'City / Location (Sunrise/Sunset)',
            '<div style="display:flex;gap:6px">' +
               '<input id="id-snr-log-location" type="text" class="w3-input ui-input" value="" placeholder="Moscow / Yekaterinburg / London">' +
               '<button type="button" class="w3-btn ui-button" style="white-space:nowrap" onclick="snr_log_geocode_city()">Find</button>' +
            '</div>',
            'Населённый пункт для автоподбора координат рассвета/заката (кнопка Find)') +
         soft_sdr_field('id-snr-log-lat', 'Latitude / Longitude (°)',
            '<div style="display:flex;gap:6px">' +
               '<input id="id-snr-log-lat" type="number" step="0.0001" min="-90" max="90" class="w3-input ui-input" value="" placeholder="Lat (e.g. 55.7558)">' +
               '<input id="id-snr-log-lon" type="number" step="0.0001" min="-180" max="180" class="w3-input ui-input" value="" placeholder="Lon (e.g. 37.6173)">' +
            '</div>',
            'Координаты приёмника для точного расчёта Sunrise/Sunset (если пусто — берутся RX_GPS / RX_QRA из Webpage)') +
      '</div>';

   var chart_body =
      '<div style="display:flex;flex-wrap:wrap;align-items:center;gap:12px;margin-bottom:10px;font-size:12px">' +
         '<label style="display:inline-flex;align-items:center;gap:5px">View:' +
            '<select id="id-snr-log-view" class="w3-select ui-input" style="width:auto;padding:3px 8px" onchange="snr_log_opt_changed()">' +
               '<option value="daily" selected>Daily Profile (24h UTC)</option>' +
               '<option value="6h">Timeline (Last 6h)</option>' +
               '<option value="24h">Timeline (Last 24h)</option>' +
               '<option value="7d">Timeline (All / 7d)</option>' +
            '</select></label>' +
         '<label style="display:inline-flex;align-items:center;gap:5px">Averaging:' +
            '<select id="id-snr-log-smooth" class="w3-select ui-input" style="width:auto;padding:3px 8px" onchange="snr_log_opt_changed()">' +
               '<option value="0" selected>Off (Raw)</option>' +
               '<option value="3">Light (3 pts)</option>' +
               '<option value="7">Medium (7 pts)</option>' +
               '<option value="15">Smooth (15 pts)</option>' +
               '<option value="30">Heavy (30 pts)</option>' +
            '</select></label>' +
         '<label style="display:inline-flex;align-items:center;gap:5px">Metric:' +
            '<select id="id-snr-log-metric" class="w3-select ui-input" style="width:auto;padding:3px 8px" onchange="snr_log_opt_changed()">' +
               '<option value="snr" selected>SNR (dB)</option>' +
               '<option value="sig">Signal Level (dBm)</option>' +
            '</select></label>' +
         '<label style="display:inline-flex;align-items:center;gap:4px;cursor:pointer"><input id="id-snr-log-cb-avg" type="checkbox" checked onchange="snr_log_opt_changed()"> <span style="color:#8ab4f8">N-Day Avg</span></label>' +
         '<label style="display:inline-flex;align-items:center;gap:4px;cursor:pointer"><input id="id-snr-log-cb-today" type="checkbox" checked onchange="snr_log_opt_changed()"> <span style="color:#5ec98b">Today</span></label>' +
         '<label style="display:inline-flex;align-items:center;gap:4px;cursor:pointer"><input id="id-snr-log-cb-yest" type="checkbox" checked onchange="snr_log_opt_changed()"> <span style="color:#b5a75c">Yesterday</span></label>' +
         '<label style="display:inline-flex;align-items:center;gap:4px;cursor:pointer"><input id="id-snr-log-cb-sun" type="checkbox" checked onchange="snr_log_opt_changed()"> <span style="color:#d99b43">Sunrise/Sunset</span></label>' +
      '</div>' +
      '<div style="position:relative;background:#0a0f14;border:1px solid #1e2c3c;border-radius:8px;overflow:hidden">' +
         '<canvas id="id-snr-log-canvas" style="display:block;width:100%;height:460px;cursor:crosshair"></canvas>' +
         '<div id="id-snr-log-tooltip" style="display:none;position:absolute;pointer-events:none;background:rgba(12,18,26,0.94);border:1px solid #2b3e54;border-radius:6px;padding:6px 10px;font:11px ui-monospace,Consolas,monospace;color:#d6e2ee;line-height:1.5;z-index:5"></div>' +
      '</div>';

   var body =
      '<div class="ui-admin-section-grid">' +
         admin_section('SNR Daily Profile & History',
            'График SNR/уровня сигнала по суткам UTC (Today / Yesterday / N-Day Average) с опциональным сглаживанием.',
            chart_body, 'ui-admin-section-wide') +
         admin_section('Background SNR Logger Settings',
            'Задайте частоту и интервал: сервер будет автоматически писать историю в config/snr_logger.csv.',
            cfg_body, 'ui-admin-section-wide') +
      '</div>';

   var header =
      '<div class="ui-admin-page-header">' +
         '<div><h2>SNR Logger</h2><p id="id-snr-log-runtime">Loading SNR logger status...</p></div>' +
      '</div>';

   return w3_div('id-snr_log w3-hide ui-admin-page', header + body);
}

function snr_log_focus()
{
   ext_send('ADM snr_log_get');
   snr_log_fetch_data();
   var cv = w3_el('id-snr-log-canvas');
   if (cv && !cv._snr_bound) {
      cv._snr_bound = true;
      cv.addEventListener('mousemove', function(e) {
         var r = cv.getBoundingClientRect();
         snr_log_state.hover_x = e.clientX - r.left;
         snr_log_draw();
      });
      cv.addEventListener('mouseleave', function() {
         snr_log_state.hover_x = -1;
         var tt = w3_el('id-snr-log-tooltip');
         if (tt) tt.style.display = 'none';
         snr_log_draw();
      });
      window.addEventListener('resize', function() {
         if (w3_el('id-snr_log') && !w3_el('id-snr_log').classList.contains('w3-hide')) snr_log_draw();
      });
   }
   if (snr_log_state.timer) clearInterval(snr_log_state.timer);
   snr_log_state.timer = setInterval(function() {
      if (w3_el('id-snr_log') && !w3_el('id-snr_log').classList.contains('w3-hide')) {
         snr_log_fetch_data();
      }
   }, 30000);
}

function snr_log_blur()
{
   if (snr_log_state.timer) {
      clearInterval(snr_log_state.timer);
      snr_log_state.timer = null;
   }
}

function snr_log_opt_changed()
{
   var el;
   if ((el = w3_el('id-snr-log-view'))) snr_log_state.view_mode = el.value;
   if ((el = w3_el('id-snr-log-smooth'))) snr_log_state.smooth_win = parseInt(el.value, 10) || 0;
   if ((el = w3_el('id-snr-log-metric'))) snr_log_state.metric = el.value;
   if ((el = w3_el('id-snr-log-cb-avg'))) snr_log_state.show_avg = !!el.checked;
   if ((el = w3_el('id-snr-log-cb-today'))) snr_log_state.show_today = !!el.checked;
   if ((el = w3_el('id-snr-log-cb-yest'))) snr_log_state.show_yesterday = !!el.checked;
   if ((el = w3_el('id-snr-log-cb-sun'))) snr_log_state.show_sun = !!el.checked;
   snr_log_draw();
}

function snr_log_apply_cfg_ui(c)
{
   if (!c) return;
   snr_log_state.cfg = c;
   var setV = function(id, val) { var el = w3_el(id); if (el && document.activeElement !== el) el.value = String(val); };
   setV('id-snr-log-enabled', c.enabled ? 1 : 0);
   setV('id-snr-log-label', c.label || '');
   setV('id-snr-log-freq_khz', c.freq_khz);
   setV('id-snr-log-bw_hz', c.bw_hz);
   setV('id-snr-log-interval_sec', c.interval_sec);
   setV('id-snr-log-keep_days', c.keep_days);
   setV('id-snr-log-location', c.location || '');
   setV('id-snr-log-lat', (c.lat !== null && c.lat !== undefined) ? c.lat : '');
   setV('id-snr-log-lon', (c.lon !== null && c.lon !== undefined) ? c.lon : '');

   var rt = w3_el('id-snr-log-runtime');
   if (rt) {
      var st_badge = c.enabled
         ? (c.in_band ? '<b style="color:#5ec98b">RUNNING</b>' : '<b style="color:#e2b86b">OUT OF BAND (' + Number(c.scale_lo_khz || 0).toFixed(1) + '–' + Number(c.scale_hi_khz || 0).toFixed(1) + ' kHz)</b>')
         : '<b style="color:#8b9bb0">DISABLED</b>';
      var live = c.in_band
         ? (' · Live SNR <b>' + Number(c.cur_snr || 0).toFixed(1) + ' dB</b> (Sig ' + Number(c.cur_sig || -120).toFixed(1) + ' / NF ' + Number(c.cur_noise || -120).toFixed(1) + ' dBm)')
         : '';
      rt.innerHTML = 'Status: ' + st_badge + ' · Target <b>' + kiwi_clean_html(c.label || '') + ' ' + Number(c.freq_khz || 0).toFixed(1) + ' kHz</b>' + live + ' · Logged points: <b>' + (c.count || 0) + '</b>';
   }
}

function snr_log_cfg_cb(c)
{
   snr_log_apply_cfg_ui(c);
}

function snr_log_saved_cb(res)
{
   var st = w3_el('id-snr-log-status');
   if (res && res.ok) {
      if (st) {
         if (res.cleared) st.innerHTML = '<span class="w3-text-green">История SNR очищена.</span>';
         else if (res.sampled) st.innerHTML = '<span class="w3-text-green">Замер запрошен — обновляем график...</span>';
         else st.innerHTML = '<span class="w3-text-green">Настройки сохранены и применены!</span>';
      }
      setTimeout(snr_log_fetch_data, res.sampled ? 650 : 200);
   } else if (st) {
      st.innerHTML = '<span class="w3-text-red">Ошибка: ' + kiwi_clean_html(String((res && res.err) || 'unknown')) + '</span>';
   }
}

function snr_log_save()
{
   var pairs = [
      'enabled=' + (w3_el('id-snr-log-enabled') ? w3_el('id-snr-log-enabled').value : '0'),
      'label=' + (w3_el('id-snr-log-label') ? w3_el('id-snr-log-label').value : ''),
      'freq_khz=' + (w3_el('id-snr-log-freq_khz') ? w3_el('id-snr-log-freq_khz').value : '4625'),
      'bw_hz=' + (w3_el('id-snr-log-bw_hz') ? w3_el('id-snr-log-bw_hz').value : '3000'),
      'interval_sec=' + (w3_el('id-snr-log-interval_sec') ? w3_el('id-snr-log-interval_sec').value : '60'),
      'keep_days=' + (w3_el('id-snr-log-keep_days') ? w3_el('id-snr-log-keep_days').value : '7'),
      'location=' + (w3_el('id-snr-log-location') ? w3_el('id-snr-log-location').value : ''),
      'lat=' + (w3_el('id-snr-log-lat') ? w3_el('id-snr-log-lat').value : ''),
      'lon=' + (w3_el('id-snr-log-lon') ? w3_el('id-snr-log-lon').value : '')
   ];
   ext_send('ADM snr_log_save=' + encodeURIComponent(pairs.join('\n')));
}

function snr_log_geocode_city()
{
   var inp = w3_el('id-snr-log-location');
   var st = w3_el('id-snr-log-status');
   var q = inp ? String(inp.value || '').trim() : '';
   if (!q) {
      if (st) st.innerHTML = '<span class="w3-text-yellow">Введите название города (напр. Москва, Екатеринбург, London).</span>';
      return;
   }
   if (st) st.textContent = 'Ищем координаты для "' + q + '"...';
   fetch('https://geocoding-api.open-meteo.com/v1/search?name=' + encodeURIComponent(q) + '&count=1&language=ru&format=json')
      .then(function(r) { return r.json(); })
      .then(function(d) {
         if (d && d.results && d.results.length > 0) {
            var r0 = d.results[0];
            var latEl = w3_el('id-snr-log-lat');
            var lonEl = w3_el('id-snr-log-lon');
            if (latEl) latEl.value = Number(r0.latitude).toFixed(4);
            if (lonEl) lonEl.value = Number(r0.longitude).toFixed(4);
            if (inp) inp.value = r0.name + (r0.country_code ? (', ' + r0.country_code) : '');
            if (st) st.innerHTML = '<span class="w3-text-green">Найдено: ' + kiwi_clean_html(r0.name + (r0.country ? (', ' + r0.country) : '')) + ' (' + Number(r0.latitude).toFixed(4) + ', ' + Number(r0.longitude).toFixed(4) + '). Нажмите Save &amp; Apply.</span>';
            snr_log_state.cfg.lat = Number(r0.latitude);
            snr_log_state.cfg.lon = Number(r0.longitude);
            snr_log_state.cfg.location = inp ? inp.value : q;
            snr_log_draw();
         } else if (st) {
            st.innerHTML = '<span class="w3-text-red">Населённый пункт не найден. Введите Lat/Lon вручную.</span>';
         }
      })
      .catch(function() {
         if (st) st.innerHTML = '<span class="w3-text-red">Нет доступа к геокодеру — введите Lat и Lon вручную.</span>';
      });
}

function snr_log_resolve_latlon(c)
{
   if (c && c.lat !== null && c.lat !== undefined && c.lon !== null && c.lon !== undefined &&
       isFinite(Number(c.lat)) && isFinite(Number(c.lon)) &&
       Math.abs(Number(c.lat)) <= 90 && Math.abs(Number(c.lon)) <= 180) {
      return { lat: Number(c.lat), lon: Number(c.lon), src: c.location || (Number(c.lat).toFixed(2) + ', ' + Number(c.lon).toFixed(2)) };
   }
   if (typeof cfg !== 'undefined' && cfg && cfg.index_html_params) {
      var gps = cfg.index_html_params.RX_GPS || '';
      var m = String(gps).match(/(-?\d+(?:\.\d+)?)\s*[,;\s]\s*(-?\d+(?:\.\d+)?)/);
      if (m) {
         var la = parseFloat(m[1]), lo = parseFloat(m[2]);
         if (isFinite(la) && isFinite(lo) && Math.abs(la) <= 90 && Math.abs(lo) <= 180 && (la !== 0 || lo !== 0)) {
            return { lat: la, lon: lo, src: 'RX_GPS' };
         }
      }
      var qra = cfg.index_html_params.RX_QRA || '';
      var ll = snr_log_grid_to_latlon(qra);
      if (ll) return { lat: ll.lat, lon: ll.lon, src: qra };
   }
   return null;
}

function snr_log_sample_now()
{
   ext_send('ADM snr_log_sample');
}

function snr_log_clear()
{
   if (!confirm('Очистить всю историю SNR-логгера?')) return;
   ext_send('ADM snr_log_clear');
}

function snr_log_fetch_data()
{
   fetch('/snr_log?_=' + Date.now(), { cache: 'no-store' })
      .then(function(r) { return r.json(); })
      .then(function(data) {
         if (data && data.cfg) snr_log_apply_cfg_ui(data.cfg);
         snr_log_state.points = (data && Array.isArray(data.points)) ? data.points : [];
         snr_log_draw();
      })
      .catch(function(err) {
         console.log('snr_log_fetch_data error:', err);
      });
}

function snr_log_export_csv()
{
   window.open('/snr_log?csv=1&_=' + Date.now(), '_blank');
}

function snr_log_grid_to_latlon(grid)
{
   if (!grid || grid.length < 4) return null;
   var g = String(grid).trim().toUpperCase();
   var c0 = g.charCodeAt(0) - 65, c1 = g.charCodeAt(1) - 65;
   var d2 = parseInt(g[2], 10), d3 = parseInt(g[3], 10);
   if (c0 < 0 || c0 > 17 || c1 < 0 || c1 > 17 || isNaN(d2) || isNaN(d3)) return null;
   var lon = c0 * 20 - 180 + d2 * 2 + 1;
   var lat = c1 * 10 - 90 + d3 * 1 + 0.5;
   if (g.length >= 6) {
      var s4 = g.charCodeAt(4) - 65, s5 = g.charCodeAt(5) - 65;
      if (s4 >= 0 && s4 < 24 && s5 >= 0 && s5 < 24) {
         lon = c0 * 20 - 180 + d2 * 2 + (s4 + 0.5) / 12.0;
         lat = c1 * 10 - 90 + d3 * 1 + (s5 + 0.5) / 24.0;
      }
   }
   return { lat: lat, lon: lon };
}

function snr_log_calc_sun_utc(lat, lon, dateObj)
{
   // NOAA solar sunrise/sunset approximation in UTC hours [0..24]
   var start = new Date(Date.UTC(dateObj.getUTCFullYear(), 0, 0));
   var doy = Math.floor((dateObj - start) / 86400000);
   var rad = Math.PI / 180;
   var gamma = (2 * Math.PI / 365) * (doy - 1);
   var eqtime = 229.18 * (0.000075 + 0.001868 * Math.cos(gamma) - 0.032077 * Math.sin(gamma)
      - 0.014615 * Math.cos(2 * gamma) - 0.040849 * Math.sin(2 * gamma));
   var decl = 0.006918 - 0.399912 * Math.cos(gamma) + 0.070257 * Math.sin(gamma)
      - 0.006758 * Math.cos(2 * gamma) + 0.000907 * Math.sin(2 * gamma)
      - 0.002697 * Math.cos(3 * gamma) + 0.00148 * Math.sin(3 * gamma);
   var cosH = (Math.cos(90.833 * rad) / (Math.cos(lat * rad) * Math.cos(decl))) - Math.tan(lat * rad) * Math.tan(decl);
   if (cosH > 1 || cosH < -1) return null; // polar day/night
   var haDeg = Math.acos(cosH) / rad;
   var sunriseMin = (720 - 4 * (lon + haDeg) - eqtime + 1440) % 1440;
   var sunsetMin  = (720 - 4 * (lon - haDeg) - eqtime + 1440) % 1440;
   return { sunrise_h: sunriseMin / 60.0, sunset_h: sunsetMin / 60.0 };
}

function snr_log_smooth_arr(arr, win)
{
   if (!win || win <= 1) return arr.slice();
   var half = Math.floor(win / 2);
   var out = new Array(arr.length);
   for (var i = 0; i < arr.length; i++) {
      if (arr[i] === null || arr[i] === undefined) { out[i] = null; continue; }
      var s = 0, c = 0;
      for (var j = Math.max(0, i - half); j <= Math.min(arr.length - 1, i + half); j++) {
         if (arr[j] !== null && arr[j] !== undefined) { s += arr[j]; c++; }
      }
      out[i] = c ? (s / c) : null;
   }
   return out;
}

function snr_log_render_to_canvas(cv, cssW, cssH, dpr, interactive)
{
   cv.width = Math.round(cssW * dpr);
   cv.height = Math.round(cssH * dpr);
   var ct = cv.getContext('2d');
   ct.save();
   ct.scale(dpr, dpr);

   var c = snr_log_state.cfg || {};
   var pts = snr_log_state.points || [];
   var isSnr = (snr_log_state.metric === 'snr');
   var valIdx = isSnr ? 1 : 2;
   var mode = snr_log_state.view_mode;
   var smooth = snr_log_state.smooth_win;
   var iv = Math.max(10, c.interval_sec || 60);
   var keepD = Math.max(1, c.keep_days || 7);

   var padL = 54, padR = 44, padT = 76, padB = 54;
   var plotW = Math.max(100, cssW - padL - padR);
   var plotH = Math.max(80, cssH - padT - padB);

   // Deep dark scientific background (matching reference)
   ct.fillStyle = '#0a0f14';
   ct.fillRect(0, 0, cssW, cssH);

   var mono = '"Google Sans Code", ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace';
   var ivLbl = (iv >= 60) ? ((iv / 60) + ' min') : (iv + ' sec');
   var smLbl = smooth > 1 ? ('SMOOTH ' + smooth) : 'RAW';

   // Top title & subtitle
   ct.fillStyle = '#9ac0e8';
   ct.font = '700 17px ' + mono;
   ct.textAlign = 'left';
   ct.textBaseline = 'top';
   var mainTitle = (mode === 'daily')
      ? ('SNR PROFILE  •  ' + ivLbl + '  •  ' + keepD + ' DAYS UTC  •  ' + smLbl)
      : ('SNR TIMELINE (' + mode.toUpperCase() + ')  •  ' + ivLbl + '  •  ' + smLbl);
   ct.fillText(mainTitle, padL - 22, 16);

   ct.fillStyle = '#8b9eb3';
   ct.font = '600 12px ' + mono;
   var resolvedLoc = snr_log_resolve_latlon(c);
   var locTxt = resolvedLoc ? ('  •  ' + resolvedLoc.src) : '';
   var subTitle = ((c.label || 'TARGET').toUpperCase()) + ' (' + Number(c.freq_khz || 0).toFixed(1) + ' kHz, BW ' + (c.bw_hz || 3000) + ' Hz) ' + (isSnr ? 'SNR' : 'SIGNAL / NOISE') + locTxt;
   ct.fillText(subTitle, padL - 22, 40);

   // Y axis header label
   ct.fillStyle = '#5ec98b';
   ct.font = '600 11px ' + mono;
   ct.fillText(isSnr ? 'SNR dB' : 'SIG dBm', padL - 22, 58);

   // Legend (top right)
   var drawLegend = function(items) {
      var lx = cssW - padR;
      ct.font = '600 11px ' + mono;
      ct.textAlign = 'right';
      ct.textBaseline = 'middle';
      for (var i = items.length - 1; i >= 0; i--) {
         var it = items[i];
         var tw = ct.measureText(it.label).width;
         ct.fillStyle = it.textColor || '#9ab0c7';
         ct.fillText(it.label, lx, 44);
         lx -= tw + 6;
         ct.strokeStyle = it.color;
         ct.lineWidth = it.w || 2.2;
         ct.beginPath();
         ct.moveTo(lx - 18, 44);
         ct.lineTo(lx, 44);
         ct.stroke();
         lx -= 30;
      }
   };

   if (mode === 'daily') {
      var leg = [];
      if (snr_log_state.show_avg) leg.push({ label: keepD + '-DAY AVG', color: '#8ab4f8', w: 2.2 });
      if (snr_log_state.show_today) leg.push({ label: 'TODAY', color: '#5ec98b', w: 1.8 });
      if (snr_log_state.show_yesterday) leg.push({ label: 'YESTERDAY', color: '#9e9251', w: 1.4 });
      if (!isSnr) leg.push({ label: 'NOISE FLOOR', color: '#d99b43', w: 1.5 });
      drawLegend(leg);
   } else {
      var tleg = [{ label: isSnr ? 'SNR dB' : 'SIGNAL dBm', color: '#5ec98b', w: 1.8 }];
      if (!isSnr) tleg.push({ label: 'NOISE FLOOR', color: '#d99b43', w: 1.5 });
      drawLegend(tleg);
   }

   // Compute Y scale
   var yMin = isSnr ? 0 : -130;
   var yMax = isSnr ? 60 : -40;
   if (pts.length > 0) {
      var lo = 999, hi = -999;
      for (var i = 0; i < pts.length; i++) {
         var v = pts[i][valIdx];
         if (v < lo) lo = v;
         if (v > hi) hi = v;
         if (!isSnr && pts[i].length > 3) {
            var nv = pts[i][3];
            if (nv < lo) lo = nv;
            if (nv > hi) hi = nv;
         }
      }
      if (isSnr) {
         yMin = 0;
         yMax = Math.max(60, Math.ceil((hi + 5) / 10) * 10);
      } else {
         yMin = Math.floor((lo - 8) / 10) * 10;
         yMax = Math.ceil((hi + 8) / 10) * 10;
         if (yMax - yMin < 20) { yMin -= 10; yMax += 10; }
      }
   }
   var yRange = Math.max(1, yMax - yMin);
   var valToY = function(v) {
      var norm = (v - yMin) / yRange;
      return padT + plotH - Math.max(0, Math.min(1, norm)) * plotH;
   };

   // Horizontal grid (every 10 dB, minor every 5 dB)
   var yStep = (yRange > 90) ? 20 : 10;
   ct.font = '11px ' + mono;
   ct.textBaseline = 'middle';
   for (var yv = yMin; yv <= yMax; yv += yStep / 2) {
      var yy = Math.round(valToY(yv)) + 0.5;
      var isMajor = (Math.abs((yv - yMin) % yStep) < 0.001);
      ct.strokeStyle = isMajor ? '#182432' : '#101822';
      ct.lineWidth = 1;
      ct.beginPath();
      ct.moveTo(padL, yy);
      ct.lineTo(padL + plotW, yy);
      ct.stroke();
      if (isMajor) {
         ct.fillStyle = '#8b9eb3';
         ct.textAlign = 'right';
         ct.fillText(String(yv), padL - 10, yy);
      }
   }

   var nowDate = new Date();
   var nowSec = Math.floor(nowDate.getTime() / 1000);
   var todayStart = Math.floor(Date.UTC(nowDate.getUTCFullYear(), nowDate.getUTCMonth(), nowDate.getUTCDate()) / 1000);
   var yestStart = todayStart - 86400;

   var tooltipEl = interactive ? w3_el('id-snr-log-tooltip') : null;
   var hoverText = null;

   if (mode === 'daily') {
      // 24h UTC grid (every 1h minor, every 4h major label)
      for (var h = 0; h <= 24; h++) {
         var xx = Math.round(padL + (h / 24) * plotW) + 0.5;
         var maj = (h % 4 === 0);
         ct.strokeStyle = maj ? '#182432' : '#101822';
         ct.lineWidth = 1;
         ct.beginPath();
         ct.moveTo(xx, padT);
         ct.lineTo(xx, padT + plotH);
         ct.stroke();

         if (maj || h === 24) {
            ct.fillStyle = '#8b9eb3';
            ct.textAlign = 'center';
            ct.textBaseline = 'top';
            var hl = (h === 0) ? '0000z' : ((h === 24) ? '2359z' : ((h < 10 ? '0' : '') + h + 'z'));
            ct.fillText(hl, xx, padT + plotH + 10);
         }
      }

      // Sunrise / Sunset / NOW vertical dashed markers
      var drawVMarker = function(frac, color, label, alignRight) {
         if (frac < 0 || frac > 1) return;
         var mx = Math.round(padL + frac * plotW) + 0.5;
         ct.save();
         ct.strokeStyle = color;
         ct.lineWidth = 1.2;
         ct.setLineDash([4, 4]);
         ct.beginPath();
         ct.moveTo(mx, padT);
         ct.lineTo(mx, padT + plotH);
         ct.stroke();
         ct.restore();
         ct.fillStyle = color;
         ct.font = '600 10px ' + mono;
         ct.textAlign = alignRight ? 'right' : 'left';
         ct.textBaseline = 'top';
         ct.fillText(label, alignRight ? (mx - 5) : (mx + 5), padT + 8);
      };

      if (snr_log_state.show_sun) {
         var ll = snr_log_resolve_latlon(c);
         if (ll) {
            var sun = snr_log_calc_sun_utc(ll.lat, ll.lon, nowDate);
            if (sun) {
               var fmtH = function(h) {
                  var m = Math.round(h * 60) % 1440;
                  var hh = Math.floor(m / 60), mm = m % 60;
                  return (hh < 10 ? '0' : '') + hh + ':' + (mm < 10 ? '0' : '') + mm + 'z';
               };
               drawVMarker(sun.sunrise_h / 24.0, '#d99b43', 'SUNRISE ' + fmtH(sun.sunrise_h), (sun.sunrise_h / 24.0) > 0.85);
               drawVMarker(sun.sunset_h / 24.0, '#7aa2f7', 'SUNSET ' + fmtH(sun.sunset_h), (sun.sunset_h / 24.0) > 0.85);
            }
         }
      }
      var nowFrac = ((nowSec - todayStart) % 86400) / 86400.0;
      drawVMarker(nowFrac, '#9aa5b1', 'NOW', nowFrac > 0.88);

      // Bin points into daily slots (step = max(60, iv), up to 1440 slots/day)
      var slotSec = Math.max(60, iv);
      var nSlots = Math.round(86400 / slotSec);
      var todaySum = new Float64Array(nSlots), todayCnt = new Int32Array(nSlots);
      var yestSum  = new Float64Array(nSlots), yestCnt  = new Int32Array(nSlots);
      var allSum   = new Float64Array(nSlots), allCnt   = new Int32Array(nSlots);
      var nfSum    = new Float64Array(nSlots), nfCnt    = new Int32Array(nSlots);

      for (var i = 0; i < pts.length; i++) {
         var ts = pts[i][0], val = pts[i][valIdx];
         var secOfDay = ((ts % 86400) + 86400) % 86400;
         var sl = Math.min(nSlots - 1, Math.floor(secOfDay / slotSec));
         allSum[sl] += val; allCnt[sl]++;
         if (pts[i].length > 3) { nfSum[sl] += pts[i][3]; nfCnt[sl]++; }
         if (ts >= todayStart && ts < todayStart + 86400) {
            todaySum[sl] += val; todayCnt[sl]++;
         } else if (ts >= yestStart && ts < todayStart) {
            yestSum[sl] += val; yestCnt[sl]++;
         }
      }

      var toSeries = function(sumA, cntA) {
         var arr = new Array(nSlots);
         for (var i = 0; i < nSlots; i++) arr[i] = cntA[i] > 0 ? (sumA[i] / cntA[i]) : null;
         return arr;
      };

      var sToday = snr_log_smooth_arr(toSeries(todaySum, todayCnt), smooth);
      var sYest  = snr_log_smooth_arr(toSeries(yestSum, yestCnt), smooth);
      var sAvg   = snr_log_smooth_arr(toSeries(allSum, allCnt), Math.max(smooth, 7));
      var sNf    = snr_log_smooth_arr(toSeries(nfSum, nfCnt), Math.max(smooth, 5));

      var drawSeries = function(arr, color, width, dashed) {
         ct.save();
         ct.strokeStyle = color;
         ct.lineWidth = width;
         ct.lineJoin = 'round';
         if (dashed) ct.setLineDash([5, 3]);
         var open = false;
         var lastSlot = -999;
         ct.beginPath();
         for (var i = 0; i < nSlots; i++) {
            var v = arr[i];
            if (v === null) { open = false; continue; }
            var x = padL + ((i + 0.5) / nSlots) * plotW;
            var y = valToY(v);
            if (!open || (i - lastSlot) > 3) {
               ct.moveTo(x, y);
               open = true;
            } else {
               ct.lineTo(x, y);
            }
            lastSlot = i;
         }
         ct.stroke();
         ct.restore();
      };

      if (!isSnr)                       drawSeries(sNf, '#d99b43', 1.4, true);
      if (snr_log_state.show_yesterday) drawSeries(sYest, 'rgba(165, 148, 82, 0.72)', 1.2, false);
      if (snr_log_state.show_today)     drawSeries(sToday, '#66cc92', 1.6, false);
      if (snr_log_state.show_avg)       drawSeries(sAvg, '#8ab4f8', 2.2, false);

      // Interactive hover readout
      if (interactive && snr_log_state.hover_x >= padL && snr_log_state.hover_x <= padL + plotW) {
         var hf = (snr_log_state.hover_x - padL) / plotW;
         var hsl = Math.max(0, Math.min(nSlots - 1, Math.floor(hf * nSlots)));
         var hx = Math.round(padL + ((hsl + 0.5) / nSlots) * plotW) + 0.5;
         ct.strokeStyle = 'rgba(255,255,255,0.25)';
         ct.lineWidth = 1;
         ct.beginPath();
         ct.moveTo(hx, padT);
         ct.lineTo(hx, padT + plotH);
         ct.stroke();

         var mins = Math.floor((hsl * slotSec) / 60);
         var hh = Math.floor(mins / 60), mm = mins % 60;
         var tstr = (hh < 10 ? '0' : '') + hh + ':' + (mm < 10 ? '0' : '') + mm + ' UTC';
         var u = isSnr ? ' dB' : ' dBm';
         hoverText = '<b>' + tstr + '</b>' +
            (sToday[hsl] !== null ? ('<br><span style="color:#66cc92">Today: ' + sToday[hsl].toFixed(1) + u + '</span>') : '') +
            (sYest[hsl]  !== null ? ('<br><span style="color:#b5a75c">Yesterday: ' + sYest[hsl].toFixed(1) + u + '</span>') : '') +
            (sAvg[hsl]   !== null ? ('<br><span style="color:#8ab4f8">' + keepD + 'd Avg: ' + sAvg[hsl].toFixed(1) + u + '</span>') : '') +
            (sNf[hsl]    !== null ? ('<br><span style="color:#d99b43">Noise Floor: ' + sNf[hsl].toFixed(1) + ' dBm</span>') : '');
      }
   } else {
      // Continuous timeline: 6h / 24h / 7d
      var spanSec = (mode === '6h') ? 21600 : ((mode === '24h') ? 86400 : (keepD * 86400));
      var tEnd = nowSec;
      var tStart = tEnd - spanSec;
      var sub = [];
      for (var i = 0; i < pts.length; i++) {
         if (pts[i][0] >= tStart && pts[i][0] <= tEnd) sub.push(pts[i]);
      }

      // Vertical time grid (6 divisions)
      for (var g = 0; g <= 6; g++) {
         var gx = Math.round(padL + (g / 6) * plotW) + 0.5;
         ct.strokeStyle = '#182432';
         ct.lineWidth = 1;
         ct.beginPath();
         ct.moveTo(gx, padT);
         ct.lineTo(gx, padT + plotH);
         ct.stroke();
         var gd = new Date((tStart + (g / 6) * spanSec) * 1000);
         var pad2 = function(n) { return n < 10 ? ('0' + n) : String(n); };
         var gl = (spanSec > 86400)
            ? (pad2(gd.getUTCMonth() + 1) + '-' + pad2(gd.getUTCDate()) + ' ' + pad2(gd.getUTCHours()) + 'z')
            : (pad2(gd.getUTCHours()) + ':' + pad2(gd.getUTCMinutes()) + 'z');
         ct.fillStyle = '#8b9eb3';
         ct.textAlign = 'center';
         ct.textBaseline = 'top';
         ct.fillText(gl, gx, padT + plotH + 10);
      }

      if (sub.length > 0) {
         if (!isSnr) {
            var rawNf = sub.map(function(p) { return p.length > 3 ? p[3] : null; });
            var smNf = snr_log_smooth_arr(rawNf, smooth);
            ct.save();
            ct.strokeStyle = '#d99b43';
            ct.lineWidth = 1.4;
            ct.setLineDash([5, 3]);
            ct.beginPath();
            var nfOpen = false;
            for (var i = 0; i < sub.length; i++) {
               if (smNf[i] === null) { nfOpen = false; continue; }
               var x = padL + ((sub[i][0] - tStart) / spanSec) * plotW;
               var y = valToY(smNf[i]);
               if (!nfOpen || (i > 0 && (sub[i][0] - sub[i - 1][0]) > iv * 4)) { ct.moveTo(x, y); nfOpen = true; }
               else ct.lineTo(x, y);
            }
            ct.stroke();
            ct.restore();
         }

         var rawV = sub.map(function(p) { return p[valIdx]; });
         var smV = snr_log_smooth_arr(rawV, smooth);
         ct.strokeStyle = '#66cc92';
         ct.lineWidth = 1.6;
         ct.beginPath();
         for (var i = 0; i < sub.length; i++) {
            var x = padL + ((sub[i][0] - tStart) / spanSec) * plotW;
            var y = valToY(smV[i]);
            if (i === 0 || (sub[i][0] - sub[i - 1][0]) > iv * 4) ct.moveTo(x, y);
            else ct.lineTo(x, y);
         }
         ct.stroke();

         if (interactive && snr_log_state.hover_x >= padL && snr_log_state.hover_x <= padL + plotW) {
            var ht = tStart + ((snr_log_state.hover_x - padL) / plotW) * spanSec;
            var best = 0, bestD = 1e18;
            for (var i = 0; i < sub.length; i++) {
               var d = Math.abs(sub[i][0] - ht);
               if (d < bestD) { bestD = d; best = i; }
            }
            var hx = Math.round(padL + ((sub[best][0] - tStart) / spanSec) * plotW) + 0.5;
            ct.strokeStyle = 'rgba(255,255,255,0.25)';
            ct.beginPath(); ct.moveTo(hx, padT); ct.lineTo(hx, padT + plotH); ct.stroke();
            var dt = new Date(sub[best][0] * 1000).toISOString().replace('T', ' ').slice(0, 19) + ' UTC';
            hoverText = '<b>' + dt + '</b><br><span style="color:#66cc92">SNR: ' + sub[best][1].toFixed(1) + ' dB</span><br><span style="color:#8ab4f8">Sig: ' + sub[best][2].toFixed(1) + ' dBm</span>' +
               (sub[best].length > 3 ? ('<br><span style="color:#d99b43">NF: ' + sub[best][3].toFixed(1) + ' dBm</span>') : '');
         }
      }
   }

   // Empty state hint
   if (pts.length === 0) {
      ct.fillStyle = '#6f859b';
      ct.font = '13px ' + mono;
      ct.textAlign = 'center';
      ct.textBaseline = 'middle';
      ct.fillText(c.enabled ? 'Collecting first samples... (click "Sample Now" for an immediate point)' : 'Logger is disabled — set Logger Enabled and click "Save & Apply"', padL + plotW / 2, padT + plotH / 2);
   }

   // Footer metadata (like reference)
   var updStr = nowDate.toISOString().replace('T', ' ').slice(0, 19) + ' UTC';
   var rxName = (typeof cfg !== 'undefined' && cfg.rx_name) ? cfg.rx_name : 'OpenSDR';
   var rxQra  = (typeof cfg !== 'undefined' && cfg.index_html_params && cfg.index_html_params.RX_QRA) ? cfg.index_html_params.RX_QRA : '-';
   ct.fillStyle = '#6f859b';
   ct.font = '10px ' + mono;
   ct.textAlign = 'left';
   ct.textBaseline = 'bottom';
   ct.fillText('UPDATED: ' + updStr, padL - 22, cssH - 10);
   ct.textAlign = 'right';
   ct.fillText('RECEIVER: ' + rxName + '  •  QTH: ' + rxQra + '  •  POINTS: ' + pts.length, cssW - padR, cssH - 10);

   ct.restore();

   if (tooltipEl) {
      if (hoverText) {
         tooltipEl.innerHTML = hoverText;
         tooltipEl.style.display = 'block';
         var left = snr_log_state.hover_x + 14;
         if (left + 170 > cssW) left = snr_log_state.hover_x - 175;
         tooltipEl.style.left = Math.max(8, left) + 'px';
         tooltipEl.style.top = (padT + 14) + 'px';
      } else {
         tooltipEl.style.display = 'none';
      }
   }
}

function snr_log_draw()
{
   var cv = w3_el('id-snr-log-canvas');
   if (!cv) return;
   var rect = cv.getBoundingClientRect();
   var w = Math.max(480, Math.round(rect.width || 960));
   var h = 460;
   var dpr = Math.min(window.devicePixelRatio || 1, 2);
   snr_log_render_to_canvas(cv, w, h, dpr, true);
}

function snr_log_export_png()
{
   var off = document.createElement('canvas');
   snr_log_render_to_canvas(off, 1600, 760, 1.5, false);
   var a = document.createElement('a');
   var lbl = String((snr_log_state.cfg && snr_log_state.cfg.label) || 'snr').replace(/[^a-zA-Z0-9_-]+/g, '_');
   a.download = 'opensdr-snr-' + lbl + '-' + new Date().toISOString().slice(0, 10) + '.png';
   a.href = off.toDataURL('image/png');
   a.click();
}

////////////////////////////////
// Autorun Bot Logs (FT8 / FT4 / FST4W / WSPR)
////////////////////////////////

var bot_log_state = {
   data: null,
   proto: 'ALL',
   kind: 'ALL',
   band: 'ALL',
   search: '',
   uploaded_only: false,
   auto_refresh: true,
   timer: null,
   loading: false
};

function bot_log_esc(s)
{
   return String(s == null ? '' : s)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;');
}

function bot_log_fmt_ago(nowSec, tsSec)
{
   if (!tsSec || tsSec <= 0) return '—';
   var d = Math.max(0, Math.floor((nowSec || Math.floor(Date.now() / 1000)) - tsSec));
   if (d < 60) return d + 's ago';
   if (d < 3600) return Math.floor(d / 60) + 'm ' + (d % 60) + 's ago';
   var h = Math.floor(d / 3600);
   var m = Math.floor((d % 3600) / 60);
   if (h < 48) return h + 'h ' + m + 'm';
   return Math.floor(h / 24) + 'd ' + (h % 24) + 'h';
}

function bot_log_fmt_dur(nowSec, startSec)
{
   if (!startSec || startSec <= 0) return '—';
   var d = Math.max(0, Math.floor((nowSec || Math.floor(Date.now() / 1000)) - startSec));
   var h = Math.floor(d / 3600);
   var m = Math.floor((d % 3600) / 60);
   var s = d % 60;
   if (h >= 24) return Math.floor(h / 24) + 'd ' + (h % 24) + 'h';
   if (h > 0) return h + 'h ' + m + 'm';
   if (m > 0) return m + 'm ' + s + 's';
   return s + 's';
}

function bot_log_proto_cls(proto)
{
   var p = String(proto || '').toUpperCase();
   if (p === 'FT8') return 'is-ft8';
   if (p === 'FT4') return 'is-ft4';
   if (p === 'FST4W') return 'is-fst4w';
   if (p === 'WSPR' || p === 'IWBP') return 'is-wspr';
   return 'is-sys';
}

function bot_log_snr_cls(snr)
{
   if (snr >= -5) return 'is-strong';
   if (snr >= -12) return 'is-good';
   if (snr >= -18) return 'is-weak';
   return 'is-deep';
}

function bot_log_html()
{
   var kpis =
      '<div class="ui-botlog-kpi-grid">' +
         '<div class="ui-botlog-kpi">' +
            '<div class="ui-botlog-kpi-label">Active Bots</div>' +
            '<div class="ui-botlog-kpi-value" id="id-botlog-kpi-bots"><span class="ui-botlog-dot is-off"></span><span>0 / 0</span></div>' +
            '<div class="ui-botlog-kpi-sub" id="id-botlog-kpi-bots-sub">Waiting for status...</div>' +
         '</div>' +
         '<div class="ui-botlog-kpi">' +
            '<div class="ui-botlog-kpi-label">Decoded Spots</div>' +
            '<div class="ui-botlog-kpi-value" id="id-botlog-kpi-spots">0</div>' +
            '<div class="ui-botlog-kpi-sub" id="id-botlog-kpi-spots-sub">1h: 0 · 24h: 0</div>' +
         '</div>' +
         '<div class="ui-botlog-kpi">' +
            '<div class="ui-botlog-kpi-label">Unique Calls &amp; Uploads</div>' +
            '<div class="ui-botlog-kpi-value" id="id-botlog-kpi-unique">0</div>' +
            '<div class="ui-botlog-kpi-sub" id="id-botlog-kpi-uploads-sub">0 uploaded to PSKR / WSPRnet</div>' +
         '</div>' +
         '<div class="ui-botlog-kpi">' +
            '<div class="ui-botlog-kpi-label">Best DX</div>' +
            '<div class="ui-botlog-kpi-value" id="id-botlog-kpi-dx">—</div>' +
            '<div class="ui-botlog-kpi-sub" id="id-botlog-kpi-dx-sub">No distance records yet</div>' +
         '</div>' +
      '</div>';

   var bots_body =
      '<div class="ui-botlog-toolbar">' +
         '<div class="ui-botlog-filters">' +
            '<button type="button" class="w3-btn ui-button" onclick="bot_log_fetch(true)">Refresh</button>' +
            '<label style="display:inline-flex;align-items:center;gap:5px;font-size:12px;color:#b8c8d8;cursor:pointer;padding:0 4px">' +
               '<input id="id-botlog-auto" type="checkbox" checked onchange="bot_log_toggle_auto(this.checked)"> Auto 3s' +
            '</label>' +
            '<button type="button" class="w3-btn ui-button" onclick="bot_log_export_csv()">Export CSV</button>' +
            '<button type="button" class="w3-btn w3-aqua" onclick="bot_log_restart(\'ft8\')">Restart FT8/FT4</button>' +
            '<button type="button" class="w3-btn w3-aqua" onclick="bot_log_restart(\'wspr\')">Restart WSPR</button>' +
            '<button type="button" class="w3-btn w3-red" onclick="bot_log_clear()">Clear Log</button>' +
         '</div>' +
         '<div id="id-botlog-action-msg" class="ui-admin-control-help" style="margin:0"></div>' +
      '</div>' +
      '<div id="id-botlog-bots-list" class="ui-botlog-bots-grid"></div>';

   var table_body =
      '<div class="ui-botlog-toolbar">' +
         '<div class="ui-botlog-filters">' +
            '<div class="ui-botlog-pills" id="id-botlog-proto-pills">' +
               '<button type="button" class="ui-botlog-pill is-active" data-proto="ALL" onclick="bot_log_set_proto(\'ALL\')">All</button>' +
               '<button type="button" class="ui-botlog-pill" data-proto="FT8" onclick="bot_log_set_proto(\'FT8\')">FT8</button>' +
               '<button type="button" class="ui-botlog-pill" data-proto="FT4" onclick="bot_log_set_proto(\'FT4\')">FT4</button>' +
               '<button type="button" class="ui-botlog-pill" data-proto="FST4W" onclick="bot_log_set_proto(\'FST4W\')">FST4W</button>' +
               '<button type="button" class="ui-botlog-pill" data-proto="WSPR" onclick="bot_log_set_proto(\'WSPR\')">WSPR</button>' +
            '</div>' +
            '<div class="ui-botlog-pills" id="id-botlog-kind-pills">' +
               '<button type="button" class="ui-botlog-pill is-active" data-kind="ALL" onclick="bot_log_set_kind(\'ALL\')">All</button>' +
               '<button type="button" class="ui-botlog-pill" data-kind="spot" onclick="bot_log_set_kind(\'spot\')">Spots</button>' +
               '<button type="button" class="ui-botlog-pill" data-kind="upload" onclick="bot_log_set_kind(\'upload\')">Uploads</button>' +
               '<button type="button" class="ui-botlog-pill" data-kind="system" onclick="bot_log_set_kind(\'system\')">System</button>' +
            '</div>' +
            '<select id="id-botlog-band" class="w3-select ui-input" style="width:auto;padding:4px 8px;font-size:12px" onchange="bot_log_set_band(this.value)">' +
               '<option value="ALL">All bands</option>' +
            '</select>' +
            '<input id="id-botlog-search" type="text" class="w3-input ui-input ui-botlog-search" placeholder="Search callsign, grid, message..." oninput="bot_log_set_search(this.value)">' +
            '<label style="display:inline-flex;align-items:center;gap:5px;font-size:12px;color:#b8c8d8;cursor:pointer">' +
               '<input id="id-botlog-up-only" type="checkbox" onchange="bot_log_set_uploaded(this.checked)"> Uploaded only' +
            '</label>' +
         '</div>' +
         '<div id="id-botlog-count" style="font-size:12px;color:#8fa3b8" class="ui-botlog-mono">0 entries</div>' +
      '</div>' +
      '<div class="ui-botlog-table-wrap">' +
         '<table class="ui-botlog-table">' +
            '<thead><tr>' +
               '<th>UTC</th>' +
               '<th>Mode</th>' +
               '<th>Band</th>' +
               '<th>Freq (kHz)</th>' +
               '<th>SNR</th>' +
               '<th>dT</th>' +
               '<th>Callsign</th>' +
               '<th>Grid</th>' +
               '<th>DX</th>' +
               '<th>Message / Event</th>' +
               '<th>Report</th>' +
            '</tr></thead>' +
            '<tbody id="id-botlog-tbody"><tr class="ui-botlog-empty-row"><td colspan="11">Loading bot logs...</td></tr></tbody>' +
         '</table>' +
      '</div>';

   var body =
      kpis +
      '<div class="ui-admin-section-grid">' +
         admin_section('Active Autorun Bots',
            'Статус фоновых декодеров FT8, FT4, FST4W и WSPR/IWBP и управление перезапуском.',
            bots_body, 'ui-admin-section-wide') +
         admin_section('Decoded Spots &amp; Bot Activity Log',
            'История декодов и системных событий авторан-ботов (сохраняется в config/autorun_log.jsonl, до 2000 записей).',
            table_body, 'ui-admin-section-wide') +
      '</div>';

   var header =
      '<div class="ui-admin-page-header">' +
         '<div><h2>Autorun Bot Logs</h2><p id="id-botlog-subtitle">Loading reporter configuration...</p></div>' +
      '</div>';

   return w3_div('id-bot_log w3-hide ui-admin-page', header + body);
}

function bot_log_focus()
{
   bot_log_fetch(true);
   bot_log_restart_timer();
}

function bot_log_blur()
{
   if (bot_log_state.timer) {
      clearInterval(bot_log_state.timer);
      bot_log_state.timer = null;
   }
}

function bot_log_restart_timer()
{
   if (bot_log_state.timer) {
      clearInterval(bot_log_state.timer);
      bot_log_state.timer = null;
   }
   if (!bot_log_state.auto_refresh) return;
   bot_log_state.timer = setInterval(function() {
      var el = w3_el('id-bot_log');
      if (el && !el.classList.contains('w3-hide')) {
         bot_log_fetch(false);
      }
   }, 3000);
}

function bot_log_toggle_auto(on)
{
   bot_log_state.auto_refresh = !!on;
   bot_log_restart_timer();
}

function bot_log_set_proto(p)
{
   bot_log_state.proto = p;
   var wrap = w3_el('id-botlog-proto-pills');
   if (wrap) {
      var btns = wrap.querySelectorAll('button[data-proto]');
      for (var i = 0; i < btns.length; i++) {
         btns[i].classList.toggle('is-active', btns[i].getAttribute('data-proto') === p);
      }
   }
   bot_log_render_table();
}

function bot_log_set_kind(k)
{
   bot_log_state.kind = k;
   var wrap = w3_el('id-botlog-kind-pills');
   if (wrap) {
      var btns = wrap.querySelectorAll('button[data-kind]');
      for (var i = 0; i < btns.length; i++) {
         btns[i].classList.toggle('is-active', btns[i].getAttribute('data-kind') === k);
      }
   }
   bot_log_render_table();
}

function bot_log_set_band(b)
{
   bot_log_state.band = b || 'ALL';
   bot_log_render_table();
}

function bot_log_set_search(q)
{
   bot_log_state.search = String(q || '').trim().toLowerCase();
   bot_log_render_table();
}

function bot_log_set_uploaded(on)
{
   bot_log_state.uploaded_only = !!on;
   bot_log_render_table();
}

function bot_log_open_ext_config()
{
   w3_click_nav('extensions', 'admin_nav');
}

function bot_log_export_csv()
{
   window.open('/bot_log?csv=1&_=' + Date.now(), '_blank');
}

function bot_log_restart(which)
{
   var msgEl = w3_el('id-botlog-action-msg');
   if (which === 'ft8') {
      if (msgEl) msgEl.textContent = 'Restarting FT8/FT4/FST4W autorun bots...';
      ext_send('ADM bot_restart_ft8');
   } else if (which === 'wspr') {
      if (msgEl) msgEl.textContent = 'Restarting WSPR autorun bots...';
      ext_send('ADM bot_restart_wspr');
   }
   setTimeout(function() { bot_log_fetch(true); }, 3500);
}

function bot_log_clear()
{
   if (!confirm('Clear all stored autorun bot logs (config/autorun_log.jsonl)?')) return;
   ext_send('ADM bot_log_clear');
}

function bot_log_ack_cb(o)
{
   var msgEl = w3_el('id-botlog-action-msg');
   if (msgEl && o && o.action) {
      if (o.action === 'cleared') msgEl.textContent = 'Bot log cleared.';
      else if (o.action === 'ft8_restarted') msgEl.textContent = 'FT8/FT4/FST4W bots restarted.';
      else if (o.action === 'wspr_restarted') msgEl.textContent = 'WSPR bots restarted.';
   }
   bot_log_fetch(true);
}

function bot_log_fetch(force)
{
   if (bot_log_state.loading && !force) return;
   bot_log_state.loading = true;
   fetch('/bot_log?limit=1000&_=' + Date.now(), { cache: 'no-store' })
      .then(function(r) { return r.json(); })
      .then(function(data) {
         bot_log_state.loading = false;
         bot_log_state.data = data || {};
         bot_log_render();
      })
      .catch(function(err) {
         bot_log_state.loading = false;
         console.log('bot_log_fetch error:', err);
      });
}

function bot_log_render()
{
   var d = bot_log_state.data || {};
   var rep = d.reporter || {};
   var bots = Array.isArray(d.bots) ? d.bots : [];
   var st = d.stats || {};
   var nowSec = d.server_utc || Math.floor(Date.now() / 1000);

   var subParts = [];
   if (rep.ft8_call) subParts.push('FT8/FT4: ' + rep.ft8_call + (rep.ft8_grid ? ' (' + rep.ft8_grid + ')' : ''));
   else subParts.push('FT8/FT4 reporter not set');
   if (rep.wspr_call) subParts.push('WSPR: ' + rep.wspr_call + (rep.wspr_grid ? ' (' + rep.wspr_grid + ')' : ''));
   var utcStr = new Date(nowSec * 1000).toISOString().replace('T', ' ').slice(0, 19) + ' UTC';
   subParts.push('Updated ' + utcStr);
   w3_innerHTML('id-botlog-subtitle', bot_log_esc(subParts.join('  ·  ')));

   var totalCfg = (+rep.ft8_configured || 0) + (+rep.wspr_configured || 0);
   var dotCls = bots.length > 0 ? 'is-on' : (totalCfg > 0 ? 'is-warn' : 'is-off');
   w3_innerHTML('id-botlog-kpi-bots',
      '<span class="ui-botlog-dot ' + dotCls + '"></span><span>' + bots.length + ' / ' + totalCfg + '</span>');
   var protoSummary = [];
   var bp = st.by_proto || {};
   ['FT8', 'FT4', 'FST4W', 'WSPR', 'IWBP'].forEach(function(k) {
      if (bp[k]) protoSummary.push(k + ': ' + bp[k]);
   });
   w3_innerHTML('id-botlog-kpi-bots-sub',
      protoSummary.length ? bot_log_esc(protoSummary.join(' · ')) : (totalCfg > 0 ? 'Configured bots idle / waiting' : 'No autorun bots enabled'));

   w3_innerHTML('id-botlog-kpi-spots', String(st.total_spots || 0));
   w3_innerHTML('id-botlog-kpi-spots-sub',
      'Last 1h: ' + (st.spots_1h || 0) + '  ·  Last 24h: ' + (st.spots_24h || 0));

   w3_innerHTML('id-botlog-kpi-unique', String(st.unique_calls || 0));
   w3_innerHTML('id-botlog-kpi-uploads-sub',
      (st.total_uploads || 0) + ' uploaded to PSKReporter / WSPRnet');

   if (st.best_dx_km > 0) {
      w3_innerHTML('id-botlog-kpi-dx', Number(st.best_dx_km).toLocaleString() + ' km');
      w3_innerHTML('id-botlog-kpi-dx-sub',
         bot_log_esc((st.best_dx_call || '—') + ' · ' + (st.best_dx_band || '') + ' ' + (st.best_dx_proto || '')));
   } else {
      w3_innerHTML('id-botlog-kpi-dx', '—');
      w3_innerHTML('id-botlog-kpi-dx-sub', 'No distance records yet');
   }

   var protoWrap = w3_el('id-botlog-proto-pills');
   if (protoWrap) {
      var mapCount = {
         ALL: st.total_entries || 0,
         FT8: bp.FT8 || 0,
         FT4: bp.FT4 || 0,
         FST4W: bp.FST4W || 0,
         WSPR: (bp.WSPR || 0) + (bp.IWBP || 0)
      };
      var pbtns = protoWrap.querySelectorAll('button[data-proto]');
      for (var i = 0; i < pbtns.length; i++) {
         var key = pbtns[i].getAttribute('data-proto');
         var cnt = mapCount[key] || 0;
         pbtns[i].textContent = (key === 'ALL' ? 'All' : key) + (cnt > 0 ? ' (' + cnt + ')' : '');
      }
   }

   var bandSel = w3_el('id-botlog-band');
   if (bandSel) {
      var bands = Array.isArray(st.bands) ? st.bands : [];
      var curBand = bot_log_state.band;
      var opts = '<option value="ALL">All bands</option>';
      for (var b = 0; b < bands.length; b++) {
         var bn = bands[b];
         opts += '<option value="' + bot_log_esc(bn) + '"' + (bn === curBand ? ' selected' : '') + '>' + bot_log_esc(bn) + '</option>';
      }
      bandSel.innerHTML = opts;
      if (curBand !== 'ALL' && bands.indexOf(curBand) === -1) {
         bot_log_state.band = 'ALL';
         bandSel.value = 'ALL';
      }
   }

   var botsEl = w3_el('id-botlog-bots-list');
   if (botsEl) {
      if (bots.length === 0) {
         botsEl.className = '';
         botsEl.innerHTML =
            '<div class="ui-botlog-bot-empty">' +
               '<span>Нет активных авторан-ботов. Настройте позывной/QTH-локатор и слоты автозапуска во вкладке <strong>Extensions → FT8 / WSPR</strong>.</span>' +
               '<button type="button" class="w3-btn ui-button" onclick="bot_log_open_ext_config()">Open Extensions Config</button>' +
            '</div>';
      } else {
         botsEl.className = 'ui-botlog-bots-grid';
         var bh = '';
         for (var k = 0; k < bots.length; k++) {
            var bot = bots[k];
            bh +=
               '<div class="ui-botlog-bot-card">' +
                  '<div class="ui-botlog-bot-head">' +
                     '<div class="ui-botlog-bot-title">' +
                        '<span class="ui-botlog-dot is-on"></span>' +
                        '<span class="ui-botlog-badge ' + bot_log_proto_cls(bot.proto) + '">' + bot_log_esc(bot.proto) + '</span>' +
                        '<span>' + bot_log_esc(bot.name || (bot.proto + '-' + bot.band)) + '</span>' +
                     '</div>' +
                     '<span class="ui-botlog-badge is-sys">RX' + bot.rx_chan + '</span>' +
                  '</div>' +
                  '<div class="ui-botlog-bot-meta">' +
                     '<span>' + Number(bot.dial_khz || 0).toFixed(2) + ' kHz</span>' +
                     '<span>' + (bot.preempt ? 'Preemptible' : 'Dedicated') + '</span>' +
                     '<span>Up ' + bot_log_fmt_dur(nowSec, bot.started_ts) + '</span>' +
                  '</div>' +
                  '<div class="ui-botlog-bot-meta">' +
                     '<span style="color:#6ee7b7">Decoded: <strong>' + (bot.decoded || 0) + '</strong></span>' +
                     '<span style="color:#7cc4fa">Uploaded: <strong>' + (bot.uploaded || 0) + '</strong></span>' +
                     '<span>Last: ' + bot_log_fmt_ago(nowSec, bot.last_spot_ts) + '</span>' +
                  '</div>' +
               '</div>';
         }
         botsEl.innerHTML = bh;
      }
   }

   bot_log_render_table();
}

function bot_log_render_table()
{
   var d = bot_log_state.data || {};
   var all = Array.isArray(d.entries) ? d.entries : [];
   var fProto = bot_log_state.proto;
   var fKind = bot_log_state.kind;
   var fBand = bot_log_state.band;
   var fSearch = bot_log_state.search;
   var fUp = bot_log_state.uploaded_only;

   var rows = [];
   for (var i = 0; i < all.length; i++) {
      var e = all[i];
      if (fProto !== 'ALL') {
         if (fProto === 'WSPR') {
            if (e.proto !== 'WSPR' && e.proto !== 'IWBP') continue;
         } else if (e.proto !== fProto) {
            continue;
         }
      }
      if (fKind !== 'ALL') {
         if (fKind === 'system') {
            if (e.kind !== 'system' && e.kind !== 'error') continue;
         } else if (e.kind !== fKind) {
            continue;
         }
      }
      if (fBand !== 'ALL' && e.band !== fBand) continue;
      if (fUp && !e.uploaded) continue;
      if (fSearch) {
         var hay = ((e.call || '') + ' ' + (e.call_to || '') + ' ' + (e.grid || '') + ' ' + (e.msg || '') + ' ' + (e.band || '') + ' ' + (e.proto || '')).toLowerCase();
         if (hay.indexOf(fSearch) === -1) continue;
      }
      rows.push(e);
      if (rows.length >= 400) break;
   }

   w3_innerHTML('id-botlog-count', 'Showing ' + rows.length + ' of ' + all.length + ' entries');

   var tbody = w3_el('id-botlog-tbody');
   if (!tbody) return;

   if (rows.length === 0) {
      tbody.innerHTML = '<tr class="ui-botlog-empty-row"><td colspan="11">No log entries match current filters.</td></tr>';
      return;
   }

   var html = '';
   for (var r = 0; r < rows.length; r++) {
      var item = rows[r];
      var utcFull = String(item.utc || '');
      var utcTime = utcFull.length >= 19 ? utcFull.slice(11, 19) : utcFull;
      var utcDate = utcFull.length >= 10 ? utcFull.slice(0, 10) : '';

      if (item.kind !== 'spot') {
         var rowCls = item.kind === 'error' ? 'is-error' : (item.kind === 'upload' ? 'is-upload' : 'is-system');
         var kBadge = item.kind === 'error'
            ? '<span class="ui-botlog-badge is-err">ERR</span>'
            : (item.kind === 'upload'
               ? '<span class="ui-botlog-badge is-up">UPLOAD</span>'
               : '<span class="ui-botlog-badge is-sys">SYS</span>');
         html +=
            '<tr class="' + rowCls + '">' +
               '<td class="ui-botlog-mono" title="' + bot_log_esc(utcFull) + '">' + bot_log_esc(utcTime) +
                  (utcDate ? ' <span style="color:#64748b;font-size:10.5px">' + bot_log_esc(utcDate.slice(5)) + '</span>' : '') + '</td>' +
               '<td>' + kBadge + ' <span class="ui-botlog-badge ' + bot_log_proto_cls(item.proto) + '">' + bot_log_esc(item.proto || 'BOT') + '</span></td>' +
               '<td class="ui-botlog-mono">' + bot_log_esc(item.band || '—') + '</td>' +
               '<td class="ui-botlog-mono">' + (item.dial_khz > 0 ? Number(item.dial_khz).toFixed(2) : '—') + '</td>' +
               '<td colspan="6" class="ui-botlog-msg">' + bot_log_esc(item.msg || '') + '</td>' +
               '<td class="ui-botlog-mono" style="color:#8fa3b8">' + (item.rx_chan >= 0 ? 'RX' + item.rx_chan : '—') + '</td>' +
            '</tr>';
         continue;
      }

      var snrNum = Number(item.snr || 0);
      var snrStr = (snrNum >= 0 ? '+' : '') + snrNum.toFixed(1);
      var dtNum = Number(item.dt || 0);
      var dtStr = (dtNum >= 0 ? '+' : '') + dtNum.toFixed(2);
      var dtStyle = Math.abs(dtNum) > 1.5 ? 'color:#fbbf24;font-weight:700' : 'color:#9cb0c5';

      var callHtml = '—';
      if (item.call) {
         callHtml = '<a class="ui-botlog-call" href="https://www.qrz.com/db/' + encodeURIComponent(item.call) + '" target="_blank" rel="noopener">' + bot_log_esc(item.call) + '</a>';
         if (item.call_to && item.call_to !== 'CQ') {
            callHtml += ' <span style="color:#64748b;font-size:11px">→ ' + bot_log_esc(item.call_to) + '</span>';
         }
      }

      var gridHtml = '—';
      if (item.grid) {
         gridHtml = '<a class="ui-botlog-grid" href="https://www.levinecentral.com/ham/grid_square.php?Grid=' + encodeURIComponent(item.grid) + '" target="_blank" rel="noopener">' + bot_log_esc(item.grid) + '</a>';
      }

      var dxHtml = item.km > 0 ? (Number(item.km).toLocaleString() + ' km') : '—';
      var repBadge = item.uploaded
         ? '<span class="ui-botlog-badge is-up">✓ ' + ((item.proto === 'WSPR' || item.proto === 'IWBP') ? 'WSPR' : 'PSKR') + '</span>'
         : '<span style="color:#64748b">—</span>';

      html +=
         '<tr>' +
            '<td class="ui-botlog-mono" title="' + bot_log_esc(utcFull) + '">' + bot_log_esc(utcTime) +
               (utcDate ? ' <span style="color:#64748b;font-size:10.5px">' + bot_log_esc(utcDate.slice(5)) + '</span>' : '') + '</td>' +
            '<td><span class="ui-botlog-badge ' + bot_log_proto_cls(item.proto) + '">' + bot_log_esc(item.proto) + '</span></td>' +
            '<td class="ui-botlog-mono">' + bot_log_esc(item.band || '—') + '</td>' +
            '<td class="ui-botlog-mono">' + Number(item.freq_khz || 0).toFixed(3) + '</td>' +
            '<td><span class="ui-botlog-snr ' + bot_log_snr_cls(snrNum) + '">' + snrStr + '</span></td>' +
            '<td class="ui-botlog-mono" style="' + dtStyle + '">' + dtStr + '</td>' +
            '<td>' + callHtml + '</td>' +
            '<td>' + gridHtml + '</td>' +
            '<td class="ui-botlog-mono">' + dxHtml + '</td>' +
            '<td class="ui-botlog-msg">' + bot_log_esc(item.msg || '') + '</td>' +
            '<td>' + repBadge + '</td>' +
         '</tr>';
   }

   tbody.innerHTML = html;
}

function admin_draw(sdr_mode)
{
	var ael = w3_el("id-admin");
	var ci = 0;
	
	var s = '';
	s +=
      w3_nav(admin_colors[ci++ % admin_colors.length], 'Status', 'status', 'admin_nav') +
      w3_nav(admin_colors[ci++ % admin_colors.length], 'SDR', 'soft_sdr', 'admin_nav') +
      (sdr_mode? w3_nav(admin_colors[ci++ % admin_colors.length], 'Usage', 'usage', 'admin_nav') : '') +
      (sdr_mode? w3_nav(admin_colors[ci++ % admin_colors.length], 'SNR Log', 'snr_log', 'admin_nav') : '') +
      (sdr_mode? w3_nav(admin_colors[ci++ % admin_colors.length], 'Bot Logs', 'bot_log', 'admin_nav') : '') +
      w3_nav(admin_colors[ci++ % admin_colors.length], 'Control', 'control', 'admin_nav');
	if (sdr_mode)
	   s +=
         //w3_nav(admin_colors[ci++], 'Channels', 'channels', 'admin_nav') +
         w3_nav(admin_colors[ci++ % admin_colors.length], 'Config', 'config', 'admin_nav') +
         w3_nav(admin_colors[ci++ % admin_colors.length], 'Webpage', 'webpage', 'admin_nav') +
         w3_nav(admin_colors[ci++ % admin_colors.length], 'DX', 'dx', 'admin_nav');
   s += 
      w3_nav(admin_colors[ci++ % admin_colors.length], 'Update', 'update', 'admin_nav') +
      w3_nav(admin_colors[ci++ % admin_colors.length], 'Network', 'network', 'admin_nav') +
      w3_nav(admin_colors[ci++ % admin_colors.length], 'Log', 'log', 'admin_nav') +
      (sdr_mode? w3_nav(admin_colors[ci++ % admin_colors.length], 'Extensions', 'extensions', 'admin_nav') : '') +
      w3_nav(admin_colors[ci++ % admin_colors.length], 'Security', 'security', 'admin_nav');

	ael.innerHTML =
		w3_div('id-admin-header-container',
			'<header class="ui-admin-titlebar"><div><span>OpenSDR</span><h1>Administration</h1></div>' +
			   '<div class="ui-admin-titlebar-actions">' +
			      '<div class="ui-admin-titlebar-status">Receiver configuration</div>' +
			      '<div id="id-admin-theme-actions"></div>' +
			   '</div></header>' +
			w3_navbar('ui-admin-nav', s) +
	
			w3_divs('id-confirm w3-hide ui-admin-notice/w3-valign',
				'<header class="id-confirm-msg w3-show-inline-block ui-status ui-status-danger"></header>' +
				w3_div('w3-show-inline-block', w3_button('w3-green w3-margin-L-16', 'Confirm', 'control_confirm_cb')) +
				w3_div('w3-show-inline-block', w3_button('w3-yellow w3-margin-L-16', 'Cancel', 'control_confirm_cancel_cb'))
			) +
			
			w3_divs('id-restart w3-hide ui-admin-notice/w3-valign',
				'<header class="w3-show-inline-block ui-status ui-status-danger"><h5>Restart required for changes to take effect</h5></header>' +
				w3_div('w3-show-inline-block', w3_button('w3-green w3-margin-L-16', 'OpenSDR server restart', 'admin_restart_now_cb')) +
				w3_div('w3-show-inline-block', w3_button('w3-yellow w3-margin-L-16', 'Cancel', 'admin_restart_cancel_cb'))
			) +
			
			w3_divs('id-reboot w3-hide ui-admin-notice/w3-valign',
				'<header class="w3-show-inline-block ui-status ui-status-danger"><h5>Reboot required for changes to take effect</h5></header>' +
				w3_div('w3-show-inline-block', w3_button('w3-green w3-margin-L-16', 'OpenSDR reboot', 'admin_reboot_now_cb')) +
				w3_div('w3-show-inline-block', w3_button('w3-yellow w3-margin-L-16', 'Cancel', 'admin_reboot_cancel_cb'))
			) +
			
			w3_div('id-build-restart w3-valign w3-hide ui-admin-notice',
				'<header class="ui-status ui-status-warning"><h5>Server will restart after build</h5></header>'
			) +

			w3_div('id-build-reboot w3-valign w3-hide ui-admin-notice',
				'<header class="ui-status ui-status-danger"><h5>OpenSDR will reboot after build</h5></header>'
			) +

			w3_div('id-admin-closed w3-valign w3-hide ui-admin-notice',
				'<header class="ui-status ui-status-danger"><h5>Warning: Admin connection closed</h5></header>'
			)
		);
	modern_ui_mount('id-admin-theme-actions');
	
	if (sdr_mode)
	   s = status_html() + soft_sdr_html() + usage_html() + snr_log_html() + bot_log_html();
	else
	   s = status_html() + soft_sdr_html();

	s +=
		control_html();

	if (sdr_mode)
	   s +=
         //channels_html() +
		   config_html() +
         webpage_html() +
         dx_html();

   s +=
		update_html() +
		network_html() +
		log_html() +
		(sdr_mode? extensions_html() : '') +
		security_html();

	ael.innerHTML += s;
	ael.classList.add('ui-admin-shell');
	[
	   'status', 'soft_sdr', 'usage', 'snr_log', 'bot_log', 'control', 'config', 'webpage', 'dx',
	   'update', 'network', 'log', 'extensions', 'security'
	].forEach(function(id) {
	   var section = w3_el(id);
	   if (!section) return;
	   section.classList.add('ui-admin-page');
	   section.setAttribute('role', 'tabpanel');
	   section.setAttribute('aria-labelledby', 'id-nav-'+ id);
	});
	log_setup();
	stats_init();

	if (sdr_mode) {
	   users_init( { admin:1 } );
	}

	w3_show_block('id-admin');
	var nav_def = 'status';
	
	admin.init = true;
	var init_nav = kiwi_toggle(toggle_e.FROM_COOKIE | toggle_e.SET, nav_def, nav_def, 'last_admin_navbar');
	if (!w3_el(init_nav)) init_nav = nav_def;
	w3_click_nav(init_nav, 'admin_nav');
	admin.init = false;
	
	setTimeout(function() { setInterval(status_periodic, 5000); }, 1000);
}

function admin_nav_focus(id, cb_arg)
{
   //console.log('admin_nav_focus id='+ id);
   admin.current_tab_name = id;
   w3_click_nav(id, id);
   writeCookie('last_admin_navbar', id);
}

function admin_nav_blur(id, cb_arg)
{
   //console.log('admin_nav_blur id='+ id);
   w3_call(id +'_blur');
}

function admin_close()
{
   // don't show message if reload countdown running
   kiwi_clearTimeout(admin.keepalive_timeoout);
   if (kiwi.no_reopen_retry) {
	      w3_hide('id-kiwi-msg-container');      // in case password entry panel is being shown
         w3_show_block('id-kiwi-container');
         wait_then_reload_page(0, 'Server has closed connection.');
   } else
   if (isUndefined(adm.admin_keepalive) || adm.admin_keepalive == true) {
      if (!admin.reload_rem && !admin.long_running) {
	      w3_hide('id-kiwi-msg-container');      // in case password entry panel is being shown
         w3_show_block('id-kiwi-container');
         //kiwi_show_msg('Server has closed connection.');
         //if (dbgUs) console.log('admin close'); else
            wait_then_reload_page(10, 'Server has closed connection. Will retry.');
      }
   } else {
      //console.log('ignoring admin keepalive (websocket close)');
      w3_show_block('id-admin-closed');
      w3_scrollTop('id-kiwi-container');
   }
}

function admin_update_start()
{
	ext_send_after_cfg_save("SET admin_update");
	admin.update_interval = setInterval(function() {ext_send("SET admin_update");}, 5000);
}

function admin_update_stop()
{
	kiwi_clearInterval(admin.update_interval);
}

function admin_update(p)
{
	var json = decodeURIComponent(p);
   var obj = kiwi_JSON_parse('admin_update', json);
	if (obj) admin.reg_status = obj;
}

// Process replies to our messages sent via ext_send('SET ...')
// As opposed to admin_recv() below that processes unsolicited messages sent from C code.

var gps = null;

function admin_msg(param)
{
   //console.log('admin_msg: '+ param[0]);
   switch (param[0]) {

		case "gps_update_cb":
			// workaround for size limit
         s = param[1].split(',');
         for (i = 0; i < s.length; i++) s[i] = decodeURIComponent(s[i]);
         gps = kiwi_JSON_parse('gps_update_cb', s.join(','));
         w3_call('gps_update_admin_cb');
			break;

      case "gps_POS_data_cb":
         _gps.POS_data = kiwi_JSON_parse('gps_POS_data_cb', decodeURIComponent(param[1]));
         break;

      case "gps_az_el_history_cb":
         var gps_az_el = kiwi_JSON_parse('gps_az_el_history_cb', decodeURIComponent(param[1]));
         if (gps_az_el) w3_call('gps_az_el_history_cb', gps_az_el);
         break;

      case "release_list_cb":
         update_release_list_cb(kiwi_JSON_parse('release_list_cb', decodeURIComponent(param[1])));
         break;

		case "dx_size":
			dx_size(param[1]);
			break;
		
		case "admin_mkr":
			var mkr = param[1];
			var obj = kiwi_JSON_parse('admin_mkr', mkr);
			if (obj) dx_render(obj);
			break;
		
		case "mkr_search_pos":
		   dx_search_pos_cb(param[1]);
		   break;

		case "keepalive":
         //console.log('ADMIN keepalive');
		   kiwi_clearTimeout(admin.keepalive_timeoout);
		   if (adm.admin_keepalive) {
		      //console.log('admin keepalive');
            admin.keepalive_rx_time = Date.now();
            admin.keepalive_timeoout = setTimeout(function() {
         
               // in case the timeout somehow didn't get cancelled (which shouldn't happen)
               var diff = Date.now() - admin.keepalive_rx_time;
               if (diff > 75000)
                  admin_close();
            }, 90000);
         } else {
            //console.log('ignoring admin keepalive (server)');
         }
		   break;

		default:
		   return false;
   }
   
   return true;
}

var log_msg_idx, log_msg_not_shown = 0;
var admin_sdr_mode = 1;

// after calling admin_main(), server will download cfg and adm state to us, then send 'init' message
function admin_recv(data)
{
	var stringData = arrayBufferToString(data);
	var params = stringData.substring(4).split(" ");

	//console.log('admin_recv: '+ stringData);

	for (var i=0; i < params.length; i++) {
		var param = params[i].split("=");

		//console.log('admin_recv: '+ param[0]);
		switch (param[0]) {     // #msg-proc

			case "admin_sdr_mode":
				admin_sdr_mode = (+param[1])? 1:0;
				break;
			
			case "proxy_url":
			   var s = kiwi_remove_protocol(decodeURIComponent(param[1])).split(':');
			   admin.proxy_host = s[0];
			   admin.proxy_port = s[1];
			   console.log('PROXY '+ admin.proxy_host +':'+ admin.proxy_port);
			   break;

            case "init":
		      // rx_chan == rx_chans for admin connections (e.g. 4 when ch = 0..3 for user connections)
				rx_chans = rx_chan = +param[1];
				//console.log("ADMIN init rx_chans="+rx_chans);
            admin_draw(admin_sdr_mode);
            ext_send('SET extint_load_extension_configs');
				break;

			case "gps_info":
				var func = admin_sdr.ext_cur_nav +'_gps_info_cb';
				var param = decodeURIComponent(param[1]);
				//console.log('gps_info: func='+ func +' param='+ param);
				w3_call(func, param);
				break;

			case "ext_call":
			   // assumes that '=' is a safe delimiter to split func/param
				var ext_call = decodeURIComponent(param[1]).split('=');
				var ext_func = ext_call[0];
				var ext_param = (ext_call.length > 1)? ext_call[1] : null;
				//console.log('ext_call: func='+ ext_func +' param='+ ext_param);
				w3_call(ext_func, ext_param);
				break;

			case "admin_update":
				admin_update(param[1]);
				break;

			case "usage_summary":
			   usage_summary_cb(kiwi_JSON_parse('usage_summary', decodeURIComponent(param[1])) || {});
			   break;

			case "usage_heatmap":
			   usage_heatmap_cb(kiwi_JSON_parse('usage_heatmap', decodeURIComponent(param[1])) || {});
			   break;

			case "usage_month":
			   usage_month_cb(kiwi_JSON_parse('usage_month', decodeURIComponent(param[1])) || {});
			   break;

			case "usage_geo":
			   usage_geo_cb(kiwi_JSON_parse('usage_geo', decodeURIComponent(param[1])) || {});
			   break;

			case "usage_day":
			   usage_day_cb(kiwi_JSON_parse('usage_day', decodeURIComponent(param[1])) || {});
			   break;

			case "usage_hour":
			   usage_hour_cb(kiwi_JSON_parse('usage_hour', decodeURIComponent(param[1])) || {});
			   break;

			case "usage_recent":
			   usage_recent_cb(kiwi_JSON_parse('usage_recent', decodeURIComponent(param[1])) || {});
			   break;

			case "usage_enabled":
			   var usageEnabled = w3_el('id-usage-enabled');
			   if (usageEnabled) usageEnabled.checked = !!+param[1];
			   usage_refresh();
			   break;

			case "usage_delete":
			   var usageDelete = kiwi_JSON_parse('usage_delete', decodeURIComponent(param[1])) || {};
			   w3_innerHTML('id-usage-status', usageDelete.ok?
			      'Usage reports deleted and visitor key reset.' : 'Usage data deletion failed.');
			   usage_refresh();
			   break;

			case "usage_test_stress":
			   break;

			case "auto_nat":
				var p = +param[1];
				//console.log('auto_nat='+ p);
				var el = w3_el('id-net-auto-nat-msg');
				var msg, color, type = 'add';
				
				switch (p) {
					case 0: break;
					case 1: msg = 'succeeded'; color = 'w3-green'; break;
					case 2: msg = 'no device found'; color = 'w3-orange'; break;
					case 3: msg = 'rule already exists'; color = 'w3-yellow'; break;
					case 4: msg = 'command failed'; color = 'w3-red'; break;
					case 5: msg = 'pending'; color = 'w3-yellow'; break;
					case 6: msg = 'pending'; color = 'w3-yellow'; type = 'delete'; break;
					case 7: msg = 'succeeded'; color = 'w3-green'; type = 'delete'; break;
					default: break;
				}
				
				if (p && el) {
					el.innerHTML = '<header class="w3-container"><h5>Automatic '+ type +' of NAT rule on firewall / router: '+ msg +'</h5></header>';
					w3_remove_then_add(el, network.auto_nat_color, color);
					network.auto_nat_color = color;
					w3_show_block(el);
				}
				break;

			case "log_msg_not_shown":
				log_msg_not_shown = parseInt(param[1]);
				if (log_msg_not_shown) {
					var el = w3_el('id-log-not-shown');
					el.innerHTML = '---- '+ log_msg_not_shown.toString() +' lines not shown ----\n'
				}
				break;

			case "log_msg_idx":
				log_msg_idx = parseInt(param[1]);
				break;

			case "log_msg_save":
				var el = w3_el('id-log-'+ log_msg_idx);
				if (!el) break;
				var el2 = w3_el('id-log-msg');
				var wasScrolledDown = w3_isScrolledDown(el2);
				var s = kiwi_decodeURIComponent('log_msg_save', param[1]).replace(/</g, '&lt;').replace(/>/g, '&gt;');
				el.innerHTML = s;

				// only jump to bottom of updated list if it was already sitting at the bottom
				w3_scrollDown(el2, wasScrolledDown);
				break;

			case "log_update":
				log_update(param[1]);
				break;

			case "microSD_done":
				sd_backup_write_done(parseFloat(param[1]));
				break;

			case "DUC_status":
				connect_DUC_status_cb(parseFloat(param[1]));
				break;

			case "rev_status":
				connect_rev_status_cb(parseFloat(param[1]));
				break;

			case "check_port_status":
				network_check_port_status_cb(parseInt(param[1]));
				break;
				
			case "console_c2w":
		      // kiwi_output_msg() does decodeURIComponent()
		      admin.console.s = param[1];
		      //console.log('console_c2w:');
		      //console.log(admin.console);
				kiwi_output_msg('id-console-msgs', 'id-console-msg', admin.console);
				break;

			case "console_done":
			   console.log('## console_done');
				break;

			case "network_ip_blacklist_status":
			   p = decodeURIComponent(param[1]).split(',')
				network_ip_blacklist_status(parseInt(p[0]), p[1]);
				break;
				
			case "network_ip_blacklist_enabled":
            if (!network.ip_address_error)
               w3_innerHTML('id-ip-blacklist-status', 'updated');
				break;
			
			case "ant_switch_nch":
			   //console.log('ant_switch_nch='+ param[1]);
			   w3_call('ant_switch_config_html2', +param[1]);
			   break;

			case "soft_sdr_cfg":
			   soft_sdr_cfg_cb(kiwi_JSON_parse('soft_sdr_cfg', decodeURIComponent(param[1])) || {});
			   break;

			case "soft_sdr_saved":
			   soft_sdr_saved_cb(kiwi_JSON_parse('soft_sdr_saved', decodeURIComponent(param[1])) || {});
			   break;

			case "snr_log_cfg":
			   snr_log_cfg_cb(kiwi_JSON_parse('snr_log_cfg', decodeURIComponent(param[1])) || {});
			   break;

			case "snr_log_saved":
			   snr_log_saved_cb(kiwi_JSON_parse('snr_log_saved', decodeURIComponent(param[1])) || {});
			   break;

			case "bot_log_ack":
			   bot_log_ack_cb(kiwi_JSON_parse('bot_log_ack', decodeURIComponent(param[1])) || {});
			   break;
				
			default:
				console.log('ADMIN UNKNOWN: '+ param[0] +'='+ param[1]);
		}
	}
}

// callback when a control has w3-restart property
function w3_restart_cb()
{
	w3_show_block('id-restart');
	w3_scrollTop('id-kiwi-container');
}

// callback when a control has w3-reboot property
function w3_reboot_cb()
{
	w3_show_block('id-reboot');
	w3_scrollTop('id-kiwi-container');
}

function admin_restart_now_cb()
{
	ext_send('SET restart');
	wait_then_reload_page(10, 'Restarting OpenSDR server');
}

function admin_restart_cancel_cb()
{
	w3_hide('id-restart');
	w3_call(admin.current_tab_name +'_restart_cancel_cb');
}

function admin_reboot_now_cb()
{
	ext_send('SET reboot');
	wait_then_reload_page(45, 'Rebooting OpenSDR');
}

function admin_reboot_cancel_cb()
{
	w3_hide('id-reboot');
}

function admin_int_cb(path, val, first)
{
	//console.log('admin_int_cb '+ path +'='+ val +' first='+ first);
	val = parseInt(val);
	if (isNaN(val)) {
	   // put old value back
	   val = ext_get_cfg_param(path);
	} else {
      // if first time don't save, otherwise always save
      var save = isArg(first)? (first? false : true) : true;
	   ext_set_cfg_param(path, val, save);
	}
   w3_set_value(path, val);   // remove any fractional part from field
}

// limit precision using callback spec: 'admin_float_cb|prec'
function admin_float_cb(path, val, first, cb_a)
{
   var prec = -1;    // default to no precision limiting applied
	//console.log('admin_float_cb '+ path +'='+ val +' cb_a.len='+ cb_a.length);
	if (cb_a && cb_a.length >= 2) {
	   prec = +(cb_a[1]);
	   if (isNaN(prec)) prec = -1;
	   //console.log('admin_float_cb prec='+ prec);
	}
	val = parseFloat(val);
	if (isNaN(val)) {
	   // put old value back
	   val = ext_get_cfg_param(path);
	} else {
	   if (prec != -1) {
         var s = val.toFixed(prec);    // NB: .toFixed() does rounding
         //console.log('admin_float_cb val('+ prec +')='+ s);
         val = +s;
      }
      // if first time don't save, otherwise always save
      var save = isArg(first)? (first? false : true) : true;
	   ext_set_cfg_param(path, val, save);
	}
   w3_set_value(path, val);   // remove any non-numeric part from field
}

function admin_bool_cb(path, val, first)
{
	// if first time don't save, otherwise always save
	var save = isArg(first)? (first? false : true) : true;
	//console.log('admin_bool_cb path='+ path +' val='+ val +' first='+ first +' save='+ save);
	ext_set_cfg_param(path, val? true:false, save);
}

function admin_set_decoded_value(path)
{
	var val = ext_get_cfg_param(path);
	//console.log('admin_set_decoded_value: path='+ path +' val='+ val);
	w3_set_decoded_value(path, val);
}

// translate radio button yes/no index to bool value
function admin_radio_YN_cb(path, idx, first)
{
	var val = +idx? 0:1;    // idx: 0 = 'yes', 1 = 'no'
   // first is used by direct callers to prevent a save
	var save = isArg(first)? (first? false : true) : true;
	//console.log('admin_radio_YN_cb path='+ path +' val='+ val +' first='+ first +' save='+ save);
   //if (path.includes('kiwisdr_com_register')) { console.log('admin_radio_YN_cb '+ path +' save='+ save); kiwi_trace(); }
	ext_set_cfg_param(path, val? true:false, save);
}

function admin_select_cb(path, idx, first)
{
	//console.log('admin_select_cb idx='+ idx +' path='+ path +' first='+ first);
	idx = +idx;
	if (idx != -1) {
      // if first time don't save, otherwise always save
      var save = isArg(first)? (first? false : true) : true;
		ext_set_cfg_param(path, idx, save);
	}
}

function admin_slider_cb(path, val, done, first)
{
   if (!done || first) return;
	//console.log('admin_slider_cb path='+ path +' val='+ val);
	val = +val;
   ext_set_cfg_param(path, val, EXT_SAVE);
}

function admin_preview_status_box(id, val)
{
	var s = kiwi_decodeURIComponent('admin_preview_status_box:'+ id, val);
	if (!s || s == '') s = '&nbsp;';
	return s;
}
