// Copyright (c) 2016 John Seamons, ZL4VO/KF6VO
// Modernized OpenSDR S-meter / SNR Logger UI

var S_meter = {
   ext_name:      'S_meter',     // NB: must match S_meter.cpp:S_meter_ext.name
   first_time:    true,
   stop_start_state: 0,
   update_interval:  null,

   averaging:     true,
   timestamp:     true,
   show_adc_ovfl: true,
   have_adc_ovfl: 0,

   maxdb_init:    -30,
   mindb_init:    -130,
   maxdb:         -30,
   mindb:         -130,

   speed_i:       13,
   speed_max:     13,
   speed_pow2:    1,

   range_s:       [ 'manual', 'auto' ],
   range_i:       1,
   range_MANUAL:  0,
   range_AUTO:    1,

   metric_s:      [ 'dBm', 'SNR (dB)' ],
   metric_i:      0,

   marker_sec:    [ 1, 5, 10, 15, 30, 60, 5*60, 10*60, 15*60, 30*60, 60*60 ],
   marker_s:      [ '1 sec', '5 sec', '10 sec', '15 sec', '30 sec', '1 min', '5 min', '10 min', '15 min', '30 min', '1 hr' ],
   marker_i:      2,
   marker_v:      10,

   tstamp_tz:     0,
   tstamp_tz_s:   [ 'UTC', 'local' ],

   sm_last_freq:  null,
   sm_last_mode:  null,
   last_plot:     -120,

   // Ring buffer for lossless HiDPI redraw, in-passband Spec RF SNR, and CSV/PNG export
   samples:       [],
   max_samples:   1200,
   accum_sum:     0,
   accum_cnt:     0,
   accum_snr_sum: 0,
   accum_min_sum: 0,
   accum_max_sum: 0,
   accum_pb_cnt:  0,
   ema_val:       null,
   ema_snr:       null,
   pending_event: null,
   floor_dbm:     -120,
   pb_min_dbm:    null,
   pb_max_dbm:    null,
   canvas_w:      1024,
   canvas_h:      210,
   hdr_h:         30,

   xendx:         0
};

S_meter.maxdb = S_meter.maxdb_init;
S_meter.mindb = S_meter.mindb_init;

function S_meter_main()
{
   ext_switch_to_client(S_meter.ext_name, S_meter.first_time, S_meter_recv);
   if (!S_meter.first_time)
      S_meter_controls_setup();
   S_meter.first_time = false;
}

function S_meter_dbm_to_sunit(dbm)
{
   // HF IARU S-unit standard: S9 = -73 dBm, 6 dB per S-unit
   if (dbm >= -73) {
      var over = Math.round(dbm + 73);
      return over > 0 ? ('S9+' + over) : 'S9';
   }
   var s = Math.max(0, Math.round(9 + (dbm + 73) / 6));
   return 'S' + s;
}

function S_meter_fmt_time(ts_ms, is_utc)
{
   var d = new Date(ts_ms);
   var pad = function(n) { return n < 10 ? ('0' + n) : String(n); };
   if (is_utc) {
      return pad(d.getUTCHours()) + ':' + pad(d.getUTCMinutes()) + ':' + pad(d.getUTCSeconds()) + 'z';
   }
   return pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds());
}

function S_meter_recv(data)
{
   var firstChars = arrayBufferToStringLen(data, 3);
   if (firstChars == "DAT") return;

   var stringData = arrayBufferToString(data);
   var params = stringData.substring(4).split(" ");

   for (var i = 0; i < params.length; i++) {
      var param = params[i].split("=");
      switch (param[0]) {
         case "ready":
            S_meter_controls_setup();
            break;

         case "smeter":
            if (S_meter.stop_start_state == 0) {
               var v = parseFloat(param[1]);
               if (!isNaN(v)) {
                  S_meter.last_plot = v;
                  S_meter_push_sample(v);
               }
            }
            break;

         default:
            break;
      }
   }
}

function S_meter_push_sample(dbm)
{
   S_meter.accum_sum += dbm;
   S_meter.accum_cnt++;

   var now = Date.now();
   var spb = (typeof owrx !== 'undefined' && owrx.spec_pb && (now - owrx.spec_pb.ts) < 2500 && isFinite(owrx.spec_pb.snr_db))
      ? owrx.spec_pb : null;
   if (spb) {
      S_meter.accum_snr_sum += spb.snr_db;
      S_meter.accum_min_sum += spb.min_dbm;
      S_meter.accum_max_sum += spb.max_dbm;
      S_meter.accum_pb_cnt++;
   }

   var ovfl = (S_meter.show_adc_ovfl && S_meter.have_adc_ovfl);
   if (ovfl && !S_meter.pending_event) {
      S_meter.pending_event = { color: '#ef5350', label: 'OVFL' };
   }

   if (S_meter.accum_cnt < S_meter.speed_pow2) return;

   var val = S_meter.accum_sum / S_meter.accum_cnt;
   var pbMin = null, pbMax = null, snrVal = null;
   if (S_meter.accum_pb_cnt > 0) {
      pbMin = S_meter.accum_min_sum / S_meter.accum_pb_cnt;
      pbMax = S_meter.accum_max_sum / S_meter.accum_pb_cnt;
      snrVal = Math.max(0, S_meter.accum_snr_sum / S_meter.accum_pb_cnt);
      S_meter.floor_dbm = pbMin;
      S_meter.pb_min_dbm = pbMin;
      S_meter.pb_max_dbm = pbMax;
   }
   S_meter.accum_sum = 0;
   S_meter.accum_cnt = 0;
   S_meter.accum_snr_sum = 0;
   S_meter.accum_min_sum = 0;
   S_meter.accum_max_sum = 0;
   S_meter.accum_pb_cnt = 0;

   // Fallback floor only if Spec RF waterfall data hasn't arrived yet
   if (snrVal === null) {
      if (S_meter.samples.length >= 8 && (S_meter.samples.length % 4 === 0 || S_meter.samples.length < 32)) {
         var vals = S_meter.samples.map(function(s) { return s.dbm; }).sort(function(a, b) { return a - b; });
         S_meter.floor_dbm = vals[Math.floor(vals.length * 0.10)];
      } else if (S_meter.samples.length < 8) {
         S_meter.floor_dbm = Math.min(S_meter.floor_dbm, val);
      }
      snrVal = Math.max(0, val - S_meter.floor_dbm);
   }

   // Exponential moving average for smooth trend overlay
   var alpha = 0.14;
   S_meter.ema_val = (S_meter.ema_val === null) ? val : (S_meter.ema_val * (1 - alpha) + val * alpha);
   S_meter.ema_snr = (S_meter.ema_snr === null) ? snrVal : (S_meter.ema_snr * (1 - alpha) + snrVal * alpha);

   var pt = {
      ts: now,
      dbm: val,
      ema: S_meter.ema_val,
      snr: snrVal,
      ema_snr: S_meter.ema_snr,
      nf: (pbMin !== null) ? pbMin : S_meter.floor_dbm,
      pb_min: pbMin,
      pb_max: pbMax,
      ev: S_meter.pending_event
   };
   S_meter.pending_event = null;

   S_meter.samples.push(pt);
   if (S_meter.samples.length > S_meter.max_samples) {
      S_meter.samples.shift();
   }

   S_meter_redraw();
}

function S_meter_redraw()
{
   var cv = S_meter.data_canvas;
   if (!cv || !cv.ctx) return;

   var dpr = Math.min(window.devicePixelRatio || 1, 2);
   var cssW = S_meter.canvas_w;
   var cssH = S_meter.canvas_h;
   if (cv.width !== Math.round(cssW * dpr) || cv.height !== Math.round(cssH * dpr)) {
      cv.width = Math.round(cssW * dpr);
      cv.height = Math.round(cssH * dpr);
      cv.style.width = cssW + 'px';
      cv.style.height = cssH + 'px';
   }

   var ct = cv.ctx;
   ct.save();
   ct.scale(dpr, dpr);

   var padL = 12;
   var padR = 68;
   var padT = 14;
   var padB = S_meter.timestamp ? 24 : 10;
   var plotW = Math.max(60, cssW - padL - padR);
   var plotH = Math.max(40, cssH - padT - padB);

   var _cv = function(k, fb) {
      try { return getComputedStyle(document.documentElement).getPropertyValue(k).trim() || fb; }
      catch (e) { return fb; }
   };
   var cBg = _cv('--ui-bg', '#0a0f14');
   var cGrid = _cv('--ui-border', '#1e2c3c');
   var cMuted = _cv('--ui-text-muted', '#7e93a8');
   var cOk = _cv('--ui-success', '#5ec98b');
   var cAcc = _cv('--ui-accent', '#8ab4f8');
   var cWarn = _cv('--ui-warning', '#d99b43');

   // Background
   ct.fillStyle = cBg;
   ct.fillRect(0, 0, cssW, cssH);

   var samples = S_meter.samples;
   var isSnr = (S_meter.metric_i === 1);
   var floor = S_meter.floor_dbm;

   var getVal = function(s) { return isSnr ? (s.snr !== undefined ? s.snr : Math.max(0, s.dbm - floor)) : s.dbm; };
   var getAvg = function(s) { return isSnr ? (s.ema_snr !== undefined ? s.ema_snr : Math.max(0, s.ema - floor)) : s.ema; };

   // Determine Y range
   var yMin, yMax;
   if (isSnr) {
      if (S_meter.range_i === S_meter.range_AUTO && samples.length > 0) {
         var mx = 20;
         for (var i = 0; i < samples.length; i++) {
            var sv = getVal(samples[i]);
            if (sv > mx) mx = sv;
         }
         yMin = 0;
         yMax = Math.max(20, Math.ceil((mx + 6) / 10) * 10);
      } else {
         yMin = 0;
         yMax = Math.max(20, Math.round(S_meter.maxdb - S_meter.mindb));
      }
   } else {
      if (S_meter.range_i === S_meter.range_AUTO && samples.length > 0) {
         var lo = 999, hi = -999;
         for (var i = 0; i < samples.length; i++) {
            var dv = samples[i].dbm;
            if (dv < lo) lo = dv;
            if (dv > hi) hi = dv;
            var nfv = samples[i].nf;
            if (nfv !== undefined && nfv !== null && isFinite(nfv)) {
               if (nfv < lo) lo = nfv;
               if (nfv > hi) hi = nfv;
            }
         }
         yMin = Math.floor((lo - 8) / 10) * 10;
         yMax = Math.ceil((hi + 8) / 10) * 10;
         if (yMax - yMin < 20) { yMin -= 10; yMax += 10; }
      } else {
         yMin = S_meter.mindb;
         yMax = Math.max(S_meter.mindb + 10, S_meter.maxdb);
      }
   }

   var yRange = Math.max(1, yMax - yMin);
   var valToY = function(v) {
      var norm = (v - yMin) / yRange;
      return padT + plotH - Math.max(0, Math.min(1, norm)) * plotH;
   };

   // Horizontal grid & Y axis labels (right side)
   var step = (yRange > 80) ? 20 : 10;
   var firstTick = Math.ceil(yMin / step) * step;
   ct.font = '10px "Google Sans Code", ui-monospace, Consolas, monospace';
   ct.textBaseline = 'middle';
   ct.textAlign = 'left';

   for (var v = firstTick; v <= yMax; v += step) {
      var yy = Math.round(valToY(v)) + 0.5;
      ct.strokeStyle = cGrid;
      ct.globalAlpha = 0.45;
      ct.lineWidth = 1;
      ct.beginPath();
      ct.moveTo(padL, yy);
      ct.lineTo(padL + plotW, yy);
      ct.stroke();
      ct.globalAlpha = 1;

      ct.fillStyle = cMuted;
      var lbl = isSnr ? (v + ' dB') : (v + ' dBm');
      ct.fillText(lbl, padL + plotW + 6, yy);
   }

   // Subtle S9 reference line (-73 dBm) in dBm mode
   if (!isSnr && -73 > yMin && -73 < yMax) {
      var ys9 = Math.round(valToY(-73)) + 0.5;
      ct.save();
      ct.strokeStyle = cWarn;
      ct.globalAlpha = 0.45;
      ct.setLineDash([4, 4]);
      ct.beginPath();
      ct.moveTo(padL, ys9);
      ct.lineTo(padL + plotW, ys9);
      ct.stroke();
      ct.restore();
      ct.fillStyle = cWarn;
      ct.fillText('S9', padL + 4, ys9 - 7);
   }

   // Plot border
   ct.strokeStyle = cGrid;
   ct.lineWidth = 1;
   ct.strokeRect(padL + 0.5, padT + 0.5, plotW - 1, plotH - 1);

   // Render samples right-aligned (newest on right, scrolling left like original S_meter)
   var n = samples.length;
   if (n > 0) {
      var visCount = Math.min(n, plotW);
      var startIdx = n - visCount;
      var xOffset = padL + plotW - visCount;
      var markerSec = Math.max(1, S_meter.marker_v || 10);
      var lastBucket = -1;
      var lastLabelX = -999;

      // Time vertical grid & event markers
      for (var i = 0; i < visCount; i++) {
         var s = samples[startIdx + i];
         var x = xOffset + i + 0.5;
         var bucket = Math.floor((s.ts / 1000) / markerSec);
         if (lastBucket !== -1 && bucket !== lastBucket) {
            ct.strokeStyle = cGrid;
            ct.globalAlpha = 0.4;
            ct.lineWidth = 1;
            ct.beginPath();
            ct.moveTo(x, padT);
            ct.lineTo(x, padT + plotH);
            ct.stroke();
            ct.globalAlpha = 1;

            if (S_meter.timestamp && (x - lastLabelX) >= 74 && x < padL + plotW - 28) {
               ct.fillStyle = cMuted;
               ct.textAlign = 'center';
               ct.textBaseline = 'top';
               ct.fillText(S_meter_fmt_time(s.ts, S_meter.tstamp_tz === 0), x, padT + plotH + 6);
               lastLabelX = x;
            }
         }
         lastBucket = bucket;

         if (s.ev) {
            ct.save();
            ct.strokeStyle = s.ev.color;
            ct.lineWidth = 1.2;
            ct.setLineDash([3, 3]);
            ct.beginPath();
            ct.moveTo(x, padT);
            ct.lineTo(x, padT + plotH);
            ct.stroke();
            ct.restore();
            if (s.ev.label) {
               ct.fillStyle = s.ev.color;
               ct.textAlign = 'left';
               ct.textBaseline = 'top';
               ct.fillText(s.ev.label, Math.min(x + 3, padL + plotW - 34), padT + 3);
            }
         }
      }

      // Gradient fill under curve
      ct.save();
      ct.globalAlpha = 0.22;
      ct.beginPath();
      for (var i = 0; i < visCount; i++) {
         var x = xOffset + i;
         var y = valToY(getVal(samples[startIdx + i]));
         if (i === 0) ct.moveTo(x, y);
         else ct.lineTo(x, y);
      }
      ct.lineTo(xOffset + visCount - 1, padT + plotH);
      ct.lineTo(xOffset, padT + plotH);
      ct.closePath();
      ct.fillStyle = cOk;
      ct.fill();
      ct.restore();

      // Main raw curve (theme success color)
      ct.beginPath();
      for (var i = 0; i < visCount; i++) {
         var x = xOffset + i;
         var y = valToY(getVal(samples[startIdx + i]));
         if (i === 0) ct.moveTo(x, y);
         else ct.lineTo(x, y);
      }
      ct.strokeStyle = cOk;
      ct.globalAlpha = S_meter.averaging ? 0.55 : 1.0;
      ct.lineWidth = S_meter.averaging ? 1.1 : 1.5;
      ct.stroke();
      ct.globalAlpha = 1.0;

      // Optional smoothed average curve (theme accent color)
      if (S_meter.averaging && visCount > 2) {
         ct.beginPath();
         for (var i = 0; i < visCount; i++) {
            var x = xOffset + i;
            var y = valToY(getAvg(samples[startIdx + i]));
            if (i === 0) ct.moveTo(x, y);
            else ct.lineTo(x, y);
         }
         ct.strokeStyle = cAcc;
         ct.lineWidth = 1.9;
         ct.stroke();
      }

      // Separate Noise Floor line in dBm mode
      if (!isSnr && visCount > 1) {
         ct.save();
         ct.beginPath();
         var nfStarted = false;
         for (var i = 0; i < visCount; i++) {
            var nfv = samples[startIdx + i].nf;
            if (nfv === undefined || nfv === null || !isFinite(nfv)) { nfStarted = false; continue; }
            var x = xOffset + i;
            var y = valToY(nfv);
            if (!nfStarted) { ct.moveTo(x, y); nfStarted = true; }
            else ct.lineTo(x, y);
         }
         ct.strokeStyle = cWarn;
         ct.lineWidth = 1.5;
         ct.setLineDash([5, 3]);
         ct.stroke();
         ct.restore();

         // Compact legend pill in top-left of plot
         ct.save();
         ct.font = '600 9.5px "Google Sans Code", ui-monospace, Consolas, monospace';
         ct.textBaseline = 'top';
         ct.textAlign = 'left';
         var lx = padL + 6, ly = padT + 4;
         ct.fillStyle = cOk; ct.fillRect(lx, ly + 4, 10, 2);
         ct.fillStyle = cMuted; ct.fillText('SIG', lx + 13, ly);
         lx += 42;
         if (S_meter.averaging) {
            ct.fillStyle = cAcc; ct.fillRect(lx, ly + 4, 10, 2);
            ct.fillStyle = cMuted; ct.fillText('AVG', lx + 13, ly);
            lx += 42;
         }
         ct.fillStyle = cWarn; ct.fillRect(lx, ly + 4, 10, 2);
         ct.fillStyle = cWarn; ct.fillText('NOISE FLOOR', lx + 13, ly);
         ct.restore();
      }

      // Update live header readout
      var latest = samples[n - 1];
      var mn = 999, mx = -999, sm = 0;
      for (var i = startIdx; i < n; i++) {
         var vv = getVal(samples[i]);
         if (vv < mn) mn = vv;
         if (vv > mx) mx = vv;
         sm += vv;
      }
      var avg = sm / visCount;
      var snrNow = (latest.snr !== undefined) ? latest.snr : Math.max(0, latest.dbm - floor);
      var f_rf = ((ext_get_freq() / 1e3) + (kiwi.freq_offset_kHz || 0)).toFixed(2);
      var m_str = String(ext_get_mode() || '').toUpperCase();

      var titleEl = w3_el('id-S_meter-hdr-title');
      if (titleEl) {
         titleEl.textContent = 'S-METER • ' + f_rf + ' kHz ' + m_str + ' • ' + (isSnr ? 'PASSBAND SNR dB' : 'dBm');
      }
      var statsEl = w3_el('id-S_meter-hdr-stats');
      if (statsEl) {
         var unit = isSnr ? ' dB' : ' dBm';
         var pbTxt = (latest.pb_min !== null && latest.pb_max !== null)
            ? ('SIG ' + latest.pb_max.toFixed(1) + ' · NF ' + latest.pb_min.toFixed(1) + ' dBm · ')
            : '';
         statsEl.innerHTML =
            '<span class="cl-sm-stat-now">' + latest.dbm.toFixed(1) + ' dBm (' + S_meter_dbm_to_sunit(latest.dbm) + ')</span>' +
            '<span class="cl-sm-stat-snr">SNR ' + snrNow.toFixed(1) + ' dB</span>' +
            '<span class="cl-sm-stat-dim">' + pbTxt + 'MIN ' + mn.toFixed(1) + ' · AVG ' + avg.toFixed(1) + ' · MAX ' + mx.toFixed(1) + unit + '</span>';
      }
   }

   ct.restore();
}

function S_meter_controls_setup()
{
   var data_html =
      time_display_html('S_meter') +
      w3_div('id-S_meter-data|left:150px; width:1044px; height:242px; position:relative;',
         '<div class="cl-sm-hdr">' +
            '<span id="id-S_meter-hdr-title" class="cl-sm-title">S-METER / SNR LOGGER</span>' +
            '<span id="id-S_meter-hdr-stats" class="cl-sm-stats"><span class="cl-sm-stat-dim">Waiting for samples...</span></span>' +
         '</div>' +
         '<canvas id="id-S_meter-data-canvas" width="1024" height="210" style="display:block;"></canvas>'
      );

   var controls_html =
      w3_div('id-S_meter-controls w3-text-white',
         w3_divs('/w3-tspace-8',
            w3_div('id-S_meter-info w3-medium w3-text-aqua', '<b>S-meter / SNR graph</b>'),
            w3_inline('w3-halign-space-between/',
               w3_select_get_param('w3-text-red w3-update', 'Mode', '', 'S_meter.metric_i', S_meter.metric_s, 'S_meter_metric_cb', S_meter.metric_i),
               w3_select('w3-text-red w3-update', 'Range', '', 'S_meter.range_i', S_meter.range_i, S_meter.range_s, 'S_meter_range_select_cb'),
               w3_select_get_param('w3-text-red w3-update', 'Marker', '', 'S_meter.marker_i', S_meter.marker_s, 'S_meter_marker_select_cb', S_meter.marker_i)
            ),
            w3_div('id-S_meter-scale-sliders',
               w3_slider_get_param('w3-update', 'Scale max', 'S_meter.maxdb', -160, 0, 10, 'S_meter_maxdb_cb', 0, S_meter.maxdb),
               w3_slider_get_param('w3-update', 'Scale min', 'S_meter.mindb', -160, 0, 10, 'S_meter_mindb_cb', 0, S_meter.mindb)
            ),
            w3_slider_get_param('w3-update', 'Speed', 'S_meter.speed_i', 1, S_meter.speed_max, 1, 'S_meter_speed_cb', 0, S_meter.speed_i),
            w3_inline('w3-halign-space-between/',
               w3_button('w3-padding-smaller w3-update', 'Stop', 'S_meter_stop_start_cb'),
               w3_button('w3-padding-smaller w3-update', 'Mark', 'S_meter_mark_cb'),
               w3_button('w3-padding-smaller w3-update', 'Clear', 'S_meter_clear_cb'),
               w3_button('w3-padding-smaller w3-aqua', 'PNG', 'S_meter_save_png_cb'),
               w3_button('w3-padding-smaller w3-css-yellow', 'CSV', 'S_meter_save_csv_cb')
            ),
            w3_inline_percent('w3-halign-space-between/',
               w3_checkbox_get_param('w3-update/w3-label-inline', 'Averaging', 'S_meter.averaging', 'S_meter_averaging_cb', S_meter.averaging), 50,
               w3_checkbox_get_param('w3-update/w3-label-inline', 'Timestamp', 'S_meter.timestamp', 'S_meter_timestamp_cb', S_meter.timestamp)
            ),
            w3_inline_percent('w3-halign-space-between/',
               w3_checkbox_get_param('w3-update/w3-label-inline', 'ADC ovfl', 'S_meter.show_adc_ovfl', 'w3_bool_cb', S_meter.show_adc_ovfl), 50,
               w3_select_get_param('w3-text-red w3-update', '', '', 'S_meter.tstamp_tz', S_meter.tstamp_tz_s, 'S_meter_UTC_cb', S_meter.tstamp_tz)
            )
         )
      );

   ext_panel_show(controls_html, data_html, null);
   time_display_setup('S_meter');
   ext_set_data_height(250);

   S_meter.data = w3_el('id-S_meter-data');
   S_meter.data_canvas = w3_el('id-S_meter-data-canvas');
   S_meter.data_canvas.ctx = S_meter.data_canvas.getContext('2d');

   S_meter_auto_man();
   S_meter_environment_changed({ resize: 1 });
   S_meter_redraw();

   ext_send('SET run=1');

   S_meter.update_interval = setInterval(function() { S_meter_update(0); }, 1000);
   S_meter_update(1);
}

function S_meter_auto_man()
{
   var showSliders = (S_meter.range_i == S_meter.range_MANUAL && S_meter.metric_i == 0);
   w3_show_hide('id-S_meter-scale-sliders', showSliders);
   ext_set_controls_width_height(285, showSliders ? 335 : 245);
   S_meter_redraw();
}

function S_meter_environment_changed(changed)
{
   if (!changed.resize || !S_meter.data || !S_meter.data_canvas) return;

   var el = w3_el('id-S_meter-data');
   var fullW = 1024;
   var left = (window.innerWidth - fullW - time_display_width()) / 2;
   w3_show_hide('S_meter-time-display', left > 0);

   var w;
   if (left > 0) {
      w = fullW;
      el.style.left = px(left);
   } else {
      left = (window.innerWidth - fullW) / 2;
      if (left > 0) {
         w = fullW;
         el.style.left = px(left);
      } else {
         var border = 14;
         w = Math.max(320, window.innerWidth - border * 2);
         el.style.left = px(border);
      }
   }

   S_meter.canvas_w = w;
   S_meter.data.style.width = px(w);
   S_meter_redraw();
}

function S_meter_metric_cb(path, idx, first)
{
   S_meter.metric_i = +idx;
   S_meter_auto_man();
}

function S_meter_range_select_cb(path, idx, first)
{
   S_meter.range_i = +idx;
   S_meter_auto_man();
}

function S_meter_maxdb_cb(path, val, complete, first)
{
   var maxdb = +val;
   maxdb = Math.max(S_meter.mindb, maxdb);
   if (isAdmin())
      w3_int_set_cfg_cb(path, maxdb.toString(), first);
   else {
      w3_num_cb(path, maxdb.toString());
      S_meter_auto_man();
   }
   w3_set_label('Scale max ' + maxdb.toString() + ' dBm', path);
}

function S_meter_mindb_cb(path, val, complete, first)
{
   var mindb = +val;
   mindb = Math.min(mindb, S_meter.maxdb);
   if (isAdmin())
      w3_int_set_cfg_cb(path, mindb.toString(), first);
   else {
      w3_num_cb(path, mindb.toString());
      S_meter_auto_man();
   }
   w3_set_label('Scale min ' + mindb.toString() + ' dBm', path);
}

function S_meter_speed_cb(path, val, complete, first)
{
   var val_i = +val;
   var speed_pow2 = Math.round(Math.pow(2, S_meter.speed_max - val_i));
   S_meter.speed_pow2 = Math.max(1, speed_pow2);
   if (isAdmin())
      w3_int_set_cfg_cb(path, val_i.toString(), first);
   else {
      w3_num_cb(path, val_i.toString());
   }
   w3_set_label('Speed 1' + ((speed_pow2 != 1) ? ('/' + speed_pow2.toString()) : ''), path);
}

function S_meter_marker_select_cb(path, idx, first)
{
   idx = +idx;
   S_meter.marker_v = S_meter.marker_sec[idx] || 10;
   S_meter_redraw();
}

function S_meter_stop_start_cb(path, idx, first)
{
   S_meter.stop_start_state ^= 1;
   w3_button_text(path, S_meter.stop_start_state ? 'Start' : 'Stop');
}

function S_meter_mark_cb(path, idx, first)
{
   S_meter.pending_event = { color: '#e066ff', label: 'MARK' };
   if (S_meter.stop_start_state) S_meter_push_sample(S_meter.last_plot);
}

function S_meter_clear_cb(path, val)
{
   S_meter.samples = [];
   S_meter.ema_val = null;
   S_meter.ema_snr = null;
   S_meter.accum_sum = 0;
   S_meter.accum_cnt = 0;
   S_meter.accum_snr_sum = 0;
   S_meter.accum_min_sum = 0;
   S_meter.accum_max_sum = 0;
   S_meter.accum_pb_cnt = 0;
   S_meter.pb_min_dbm = null;
   S_meter.pb_max_dbm = null;
   S_meter_redraw();
   setTimeout(function() { w3_radio_unhighlight(path); }, w3_highlight_time);
}

function S_meter_save_png_cb()
{
   if (!S_meter.data_canvas) return;
   var a = document.createElement('a');
   a.download = 'opensdr-smeter-' + new Date().toISOString().replace(/[:.]/g, '-') + '.png';
   a.href = S_meter.data_canvas.toDataURL('image/png');
   a.click();
}

function S_meter_save_csv_cb()
{
   var rows = ['timestamp_utc,dbm,ema_dbm,snr_db,pb_min_dbm,pb_max_dbm'];
   var fl = S_meter.floor_dbm;
   S_meter.samples.forEach(function(s) {
      var snr = (s.snr !== undefined) ? s.snr : Math.max(0, s.dbm - fl);
      var pmn = (s.pb_min !== null && s.pb_min !== undefined) ? s.pb_min.toFixed(2) : '';
      var pmx = (s.pb_max !== null && s.pb_max !== undefined) ? s.pb_max.toFixed(2) : '';
      rows.push(new Date(s.ts).toISOString() + ',' + s.dbm.toFixed(2) + ',' + s.ema.toFixed(2) + ',' + snr.toFixed(2) + ',' + pmn + ',' + pmx);
   });
   var blob = new Blob([rows.join('\n') + '\n'], { type: 'text/csv;charset=utf-8;' });
   var a = document.createElement('a');
   a.download = 'opensdr-smeter-' + new Date().toISOString().replace(/[:.]/g, '-') + '.csv';
   a.href = URL.createObjectURL(blob);
   a.click();
   setTimeout(function() { URL.revokeObjectURL(a.href); }, 5000);
}

function S_meter_averaging_cb(path, checked, first)
{
   if (first) return;
   S_meter.averaging = !!checked;
   S_meter_redraw();
}

function S_meter_timestamp_cb(path, checked, first)
{
   if (first) return;
   S_meter.timestamp = !!checked;
   S_meter_redraw();
}

function S_meter_UTC_cb(path, idx, first)
{
   if (first) return;
   w3_num_cb(path, idx, first);
   S_meter.tstamp_tz = +idx;
   S_meter_redraw();
}

function S_meter_update(init)
{
   var freq = ext_get_freq();
   var mode = ext_get_mode();
   var freq_chg = (freq != S_meter.sm_last_freq);
   var mode_chg = (mode != S_meter.sm_last_mode);

   if (init || freq_chg || mode_chg) {
      if (!init) {
         if (freq_chg) S_meter.pending_event = { color: '#7ee787', label: ((freq / 1e3) + (kiwi.freq_offset_kHz || 0)).toFixed(1) };
         else if (mode_chg) S_meter.pending_event = { color: '#58a6ff', label: String(mode).toUpperCase() };
      }
      S_meter.sm_last_freq = freq;
      S_meter.sm_last_mode = mode;
   }
}

function S_meter_adc_ovfl(show)
{
   S_meter.have_adc_ovfl = show;
}

function S_meter_blur()
{
   ext_send('SET run=0');
   kiwi_clearInterval(S_meter.update_interval);
}

function S_meter_config_html()
{
   var s =
      w3_divs('w3-container',
         w3_text('w3-medium w3-bold w3-text-teal w3-margin-B-16', 'Defaults:'),
         w3_divs('w3-container w3-width-third/w3-tspace-8',
            w3_inline('w3-halign-space-between/',
               w3_select_get_param('w3-text-red', 'Range', '', 'S_meter.range_i', S_meter.range_s, 'w3_int_set_cfg_cb', S_meter.range_i),
               w3_select_get_param('w3-text-red', 'Marker rate', '', 'S_meter.marker_i', S_meter.marker_s, 'w3_int_set_cfg_cb', S_meter.marker_i)
            ),
            w3_div('id-S_meter-scale-sliders',
               w3_slider_get_param('', 'Scale max', 'S_meter.maxdb', -160, 0, 10, 'S_meter_maxdb_cb', 0, S_meter.maxdb),
               w3_slider_get_param('', 'Scale min', 'S_meter.mindb', -160, 0, 10, 'S_meter_mindb_cb', 0, S_meter.mindb)
            ),
            w3_slider_get_param('', 'Speed', 'S_meter.speed_i', 1, S_meter.speed_max, 1, 'S_meter_speed_cb', 0, S_meter.speed_i),
            w3_inline_percent('w3-halign-space-between/',
               w3_checkbox_get_param('/w3-label-inline', 'Averaging', 'S_meter.averaging', 'w3_bool_set_cfg_cb', S_meter.averaging), 50,
               w3_checkbox_get_param('/w3-label-inline', 'Timestamp', 'S_meter.timestamp', 'w3_bool_set_cfg_cb', S_meter.timestamp)
            ),
            w3_inline_percent('w3-halign-space-between/',
               w3_checkbox_get_param('/w3-label-inline', 'Show ADC<br>overflow', 'S_meter.show_adc_ovfl', 'w3_bool_set_cfg_cb', S_meter.show_adc_ovfl), 50,
               w3_select_get_param('w3-text-red', '', '', 'S_meter.tstamp_tz', S_meter.tstamp_tz_s, 'w3_int_set_cfg_cb', S_meter.tstamp_tz)
            )
         )
      );

   ext_config_html(S_meter, 'S_meter', 'S-meter', 'S-meter graph configuration', s);
}
