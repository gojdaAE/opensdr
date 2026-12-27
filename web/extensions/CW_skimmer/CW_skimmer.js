// OpenSDR Multi-Channel Adaptive CW Skimmer
// Full International Latin + Russian Cyrillic (GOST) Morse + Auto-Detection + Click-to-Tune

var cws = {
   ext_name: 'CW_skimmer',    // must match skimmer.cpp:cw_skimmer_ext.name
   first_time: true,
   height: 360,
   max_tokens: 140,

   test: 0,
   entries: [],               // [{ freq, wpm, tokens: [...], ts }]
   alphabet: 'auto',          // 'auto' | 'lat' | 'cyr'

   LAT_MAP: {
      '.-':'A', '-...':'B', '-.-.':'C', '-..':'D', '.':'E', '..-.':'F',
      '--.':'G', '....':'H', '..':'I', '.---':'J', '-.-':'K', '.-..':'L',
      '--':'M', '-.':'N', '---':'O', '.--.':'P', '--.-':'Q', '.-.':'R',
      '...':'S', '-':'T', '..-':'U', '...-':'V', '.--':'W', '-..-':'X',
      '-.--':'Y', '--..':'Z',
      '-----':'0', '.----':'1', '..---':'2', '...--':'3', '....-':'4',
      '.....':'5', '-....':'6', '--...':'7', '---..':'8', '----.':'9',
      '.-.-.-':'.', '--..--':',', '..--..':'?', '-..-.':'/', '-....-':'-',
      '-...-':'=', '---...':':', '.----.':"'", '.-..-.':'"', '.--.-.':'@',
      '-.-.--':'!', '-.--.':'(', '-.--.-':')', '-.-.-.':';', '..--.-':'_',
      '.-.-.':'<AR>', '.-...':'<AS>', '-.-.-':'<CT>', '...-.-':'<SK>',
      '...-.':'<SN>', '-...-.-':'<BK>', '........':'<HH>',
      '---.':'CH', '----':'SH', '..--':'YU', '..-..':'É', '.-.-':'Ä', '--.--':'Ъ'
   },

   CYR_MAP: {
      '.-':'А', '-...':'Б', '.--':'В', '--.':'Г', '-..':'Д', '.':'Е',
      '...-':'Ж', '--..':'З', '..':'И', '.---':'Й', '-.-':'К', '.-..':'Л',
      '--':'М', '-.':'Н', '---':'О', '.--.':'П', '.-.':'Р', '...':'С',
      '-':'Т', '..-':'У', '..-.':'Ф', '....':'Х', '-.-.':'Ц', '---.':'Ч',
      '----':'Ш', '--.-':'Щ', '--.--':'Ъ', '-.--':'Ы', '-..-':'Ь',
      '..-..':'Э', '..--':'Ю', '.-.-':'Я',
      '-----':'0', '.----':'1', '..---':'2', '...--':'3', '....-':'4',
      '.....':'5', '-....':'6', '--...':'7', '---..':'8', '----.':'9',
      '.-.-.-':'.', '--..--':',', '..--..':'?', '-..-.':'/', '-....-':'-',
      '-...-':'=', '---...':':', '.----.':"'", '.-..-.':'"', '.--.-.':'@',
      '-.-.--':'!', '-.--.':'(', '-.--.-':')', '-.-.-.':';', '..--.-':'_',
      '.-.-.':'<AR>', '.-...':'<AS>', '-.-.-':'<CT>', '...-.-':'<SK>',
      '...-.':'<SN>', '-...-.-':'<BK>', '........':'<HH>'
   },

   CYR_ONLY: { '---.':5, '----':5, '..--':5, '..-..':4, '--.--':5, '.-.-':3 },

   RU_WORDS: {
      'ЗДР':1,'ПРИВЕТ':1,'СПАСИБО':1,'ПОКА':1,'ДОБРЫЙ':1,'ВЕЧЕР':1,'ДЕНЬ':1,'УТРО':1,
      'РАПОРТ':1,'СЛЫШУ':1,'ХОРОШО':1,'ОЧЕНЬ':1,'МЕНЯ':1,'ВАС':1,'ЗОВЕТ':1,'ВСЕМ':1,
      'ТУТ':1,'ЗДЕСЬ':1,'ГОРОД':1,'МОСКВА':1,'РОССИЯ':1,'ПОГОДА':1,'ПЕРЕДАЮ':1,'ПРИЕМ':1,
      'СВЯЗЬ':1,'РАБОТА':1,'ГРУППА':1,'ДЛЯ':1,'КАК':1,'ЧТО':1,'ЭТО':1,'ИМЯ':1,'ДОРОГОЙ':1,'ДРУГ':1
   },

   LAT_WORDS: {
      'CQ':1,'DE':1,'TEST':1,'RST':1,'QTH':1,'QSL':1,'QRM':1,'QRN':1,'QSB':1,'QRZ':1,
      'PSE':1,'TNX':1,'TKS':1,'TU':1,'OM':1,'NAME':1,'RIG':1,'ANT':1,'PWR':1,'WX':1,
      'FB':1,'HR':1,'UR':1,'MY':1,'THE':1,'AND':1,'FOR':1,'YOU':1,'BK':1,'KN':1,'SK':1
   }
};

function CW_skimmer_main()
{
   ext_switch_to_client(cws.ext_name, cws.first_time, cw_skimmer_recv);
   if (!cws.first_time)
      cw_skimmer_controls_setup();
   cws.first_time = false;
}

function cw_skimmer_recv(data)
{
   var firstChars = arrayBufferToStringLen(data, 3);
   if (firstChars == "DAT") return;

   var stringData = arrayBufferToString(data);
   var params = stringData.substring(4).split(" ");

   for (var i = 0; i < params.length; i++) {
      var eq = params[i].indexOf("=");
      var key = (eq >= 0) ? params[i].substring(0, eq) : params[i];
      var val = (eq >= 0) ? params[i].substring(eq + 1) : '';
      switch (key) {
         case "ready":
            cw_skimmer_controls_setup();
            break;

         case "cw_tok":
            cws_push_token(val);
            break;

         case "bar_pct":
            if (cws.test) {
               var pct = w3_clamp(parseInt(val, 10) || 0, 0, 100);
               var el = w3_el('id-cw-bar');
               if (el) el.style.width = pct + '%';
            }
            break;

         case "test_done":
            if (cws.test) {
               cws.test = false;
               w3_colors('id-cw-test', '', 'w3-red', cws.test);
               w3_show_hide('id-cw-bar-container', cws.test);
            }
            break;

         default:
            break;
      }
   }
}

function cws_esc(s)
{
   return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
}

function cws_is_callsign(latWord)
{
   return /^[A-Z0-9]{1,3}[0-9][A-Z]{1,4}(\/[A-Z0-9]{1,3})?$/.test(latWord) && /[A-Z]/.test(latWord);
}

function cws_decode_entry(tokens)
{
   var mode = cws.alphabet;
   var groups = [], cur = [];
   for (var i = 0; i < tokens.length; i++) {
      if (tokens[i] === '_') {
         if (cur.length) { groups.push(cur); cur = []; }
         groups.push(null);
      } else cur.push(tokens[i]);
   }
   if (cur.length) groups.push(cur);

   var activeScript = 'lat', cyrM = 0, latM = 0;
   var out = '';
   for (var g = 0; g < groups.length; g++) {
      var grp = groups[g];
      if (!grp) { out += ' '; continue; }

      var useCyr = (mode === 'cyr');
      if (mode === 'auto') {
         var cs = 0, ls = 0, lstr = '', cstr = '';
         for (var k = 0; k < grp.length; k++) {
            var p = grp[k];
            if (cws.CYR_ONLY[p] && (p !== '.-.-' || grp.length >= 2)) cs += cws.CYR_ONLY[p];
            var lc = cws.LAT_MAP[p], cc = cws.CYR_MAP[p];
            if (lc && lc.length === 1) lstr += lc;
            if (cc && cc.length === 1) cstr += cc;
         }
         if (cstr.length >= 2 && cws.RU_WORDS[cstr]) cs += 6;
         if (lstr.length >= 2 && cws.LAT_WORDS[lstr]) ls += 6;

         if (cs === 0 && lstr.length >= 3 && cws_is_callsign(lstr)) {
            useCyr = false;
         } else if (cs > 0 && cs >= ls) {
            cyrM = Math.min(8, cyrM + cs); latM = Math.max(0, latM - 2);
            activeScript = 'cyr'; useCyr = true;
         } else if (ls > 0 && ls > cs) {
            latM = Math.min(8, latM + ls); cyrM = Math.max(0, cyrM - 2);
            if (latM >= 4 && cyrM <= 1) activeScript = 'lat';
            useCyr = (activeScript === 'cyr' && ls < 4);
         } else {
            useCyr = (activeScript === 'cyr');
         }
      }
      var map = useCyr ? cws.CYR_MAP : cws.LAT_MAP;
      for (var k = 0; k < grp.length; k++) {
         out += map[grp[k]] || '?';
      }
   }
   return { text: out, script: (mode === 'auto') ? activeScript : mode };
}

function cws_tune_row(freq_kHz)
{
   ext_tune(freq_kHz, 'cw', ext_zoom.CUR);
}

function cws_render_table()
{
   var now = Date.now();
   var body = '';
   for (var j = 0; j < cws.entries.length; j++) {
      var ent = cws.entries[j];
      var cutoff = Math.max(12000, 4000 * ent.tokens.length);
      if (now - ent.ts >= cutoff) {
         cws.entries.splice(j--, 1);
         continue;
      }
      var f = (ent.freq / 1000.0) + freq_car_Hz / 1e3;
      var dec = cws_decode_entry(ent.tokens);
      var tag = (dec.script === 'cyr') ? '<span style="color:var(--ui-success);font-size:10px;margin-right:6px;font-weight:700;">РУС</span>' : '';
      body +=
         '<tr class="cl-cws-row' + (j & 1 ? ' cl-cws-row-alt' : '') + '" ' +
            'onclick="cws_tune_row(' + f.toFixed(2) + ')" title="Click to tune to ' + f.toFixed(2) + ' kHz">' +
            '<td class="cl-cws-cell-freq">' + f.toFixed(2) + '</td>' +
            '<td class="cl-cws-cell-wpm">' + (ent.wpm || 0) + '</td>' +
            '<td class="cl-cws-cell-text">' + tag + cws_esc(dec.text) + '</td>' +
         '</tr>';
   }
   w3_innerHTML('id-cws-table', body);
}

function cws_push_token(val)
{
   var parts = val.split(',');
   if (parts.length < 3) return;
   var freq = parseInt(parts[0], 10);
   var wpm = parseInt(parts[1], 10) || 20;
   var tok = parts[2];
   if (!freq || !tok) return;

   var now = Date.now();
   // Merge into existing channel within +/- 65 Hz
   var idx = -1;
   for (var i = 0; i < cws.entries.length; i++) {
      if (Math.abs(cws.entries[i].freq - freq) <= 65) { idx = i; break; }
   }
   if (idx < 0) {
      if (tok === '_') return;
      cws.entries.push({ freq: freq, wpm: wpm, tokens: [tok], ts: now });
      cws.entries.sort(function(a, b) { return a.freq - b.freq; });
   } else {
      var ent = cws.entries[idx];
      if (tok === '_' && (ent.tokens.length === 0 || ent.tokens[ent.tokens.length - 1] === '_')) return;
      ent.tokens.push(tok);
      if (ent.tokens.length > cws.max_tokens) ent.tokens.shift();
      ent.freq = Math.round(0.75 * ent.freq + 0.25 * freq);
      ent.wpm = wpm;
      ent.ts = now;
   }
   cws_render_table();
}

function cws_set_lang(mode)
{
   cws.alphabet = mode;
   ['auto', 'lat', 'cyr'].forEach(function(m) {
      var b = w3_el('id-cws-' + m);
      if (b) b.classList.toggle('is-active', m === mode);
   });
   cws_render_table();
}

function cw_skimmer_controls_setup()
{
   var do_test = false, do_help = false;
   var p = ext_param();
   if (p) {
      p = p.split(',');
      p.forEach(function(a) {
         if (w3_ext_param('cyr', a).match || w3_ext_param('ru', a).match) cws.alphabet = 'cyr';
         else if (w3_ext_param('lat', a).match) cws.alphabet = 'lat';
         else if (w3_ext_param('test', a).match) do_test = true;
         else if (w3_ext_param('help', a).match) do_help = true;
      });
   }

   var data_html =
      time_display_html('cw') +
      '<div id="id-cws-data" style="height:' + px(cws.height) + ';">' +
         '<div id="id-cw-skimmer-msg" class="w3-text-output w3-scroll-down">' +
            '<table>' +
               '<thead><tr>' +
                  '<th class="cl-cws-freq">Freq (kHz)</th>' +
                  '<th class="cl-cws-wpm">WPM</th>' +
                  '<th class="cl-cws-text">Decoded CW (click row to tune)</th>' +
               '</tr></thead>' +
               '<tbody id="id-cws-table"></tbody>' +
            '</table>' +
         '</div>' +
      '</div>';

   var controls_html =
      w3_div('id-cw-controls w3-text-white',
         w3_divs('',
            '<div style="display:flex;align-items:center;justify-content:space-between;gap:10px;padding-right:78px;padding-bottom:6px;border-bottom:1px solid var(--ui-border);">' +
               '<div><b style="color:var(--ui-accent);font-size:14px;">CW Skimmer</b> <span style="font-size:11px;color:var(--ui-text-muted);margin-left:6px;">12-ch Adaptive · LAT/РУС</span></div>' +
            '</div>' +
            '<div style="display:flex;align-items:center;justify-content:space-between;gap:8px;margin-top:8px;">' +
               '<div class="cl-cws-seg">' +
                  '<button id="id-cws-auto" type="button" class="cl-cws-seg-btn' + (cws.alphabet === 'auto' ? ' is-active' : '') + '" onclick="cws_set_lang(\'auto\')">Auto</button>' +
                  '<button id="id-cws-lat" type="button" class="cl-cws-seg-btn' + (cws.alphabet === 'lat' ? ' is-active' : '') + '" onclick="cws_set_lang(\'lat\')">LAT</button>' +
                  '<button id="id-cws-cyr" type="button" class="cl-cws-seg-btn' + (cws.alphabet === 'cyr' ? ' is-active' : '') + '" onclick="cws_set_lang(\'cyr\')">РУС</button>' +
               '</div>' +
               '<div style="display:flex;align-items:center;gap:6px;">' +
                  w3_button('w3-padding-smaller', 'Clear', 'cws_clear_button_cb', 0) +
                  w3_button('id-cw-test w3-padding-smaller w3-green', 'Test', 'cws_test_cb', 0) +
                  w3_div('id-cw-bar-container w3-progress-container w3-round-large w3-white w3-hide|width:68px; height:10px',
                     w3_div('id-cw-bar w3-progressbar w3-round-large w3-light-green|width:0%', '&nbsp;')
                  ) +
               '</div>' +
            '</div>'
         )
      );

   ext_panel_show(controls_html, data_html, null);
   time_display_setup('cw');

   ext_set_data_height(cws.height + 6);
   ext_set_controls_width_height(390, 114);

   if (ext_nom_sample_rate() != 12000)
      w3_add('id-cw-test', 'w3-disabled');

   ext_send('SET cws_start');

   cws_clear_button_cb();
   if (do_test) cws_test_cb();
   if (do_help) extint_help_click();
}

function cws_clear_button_cb(path, idx, first)
{
   if (first) return;
   cws.entries = [];
   w3_innerHTML('id-cws-table', '');
}

function cws_test_cb()
{
   cws.test = cws.test ? 0 : 1;
   w3_colors('id-cw-test', '', 'w3-red', cws.test);
   w3_el('id-cw-bar').style.width = '0%';
   w3_show_hide('id-cw-bar-container', cws.test);
   ext_send('SET cws_test=' + cws.test);
}

function CW_skimmer_blur()
{
   ext_set_data_height();
   ext_send('SET cws_stop');
}

function CW_skimmer_config_html()
{
   var s = w3_div('', '(no configuration options)');
   ext_config_html(cws, 'cws', 'CW skimmer', 'CW skimmer configuration', s);
}

function CW_skimmer_help(show)
{
   if (show) {
      var s =
         w3_text('w3-medium w3-bold w3-text-aqua', 'OpenSDR CW Skimmer') +
         w3_div('w3-margin-T-8 w3-scroll-y|height:90%',
            w3_div('w3-margin-R-8',
               'Automatically finds and decodes up to 12 CW stations simultaneously across the active passband.<br><br>' +
               'Supports full International Latin and Russian Cyrillic (GOST) Morse code with instant <x1>Auto</x1> / <x1>LAT</x1> / <x1>РУС</x1> switching. Click any row to tune directly to that station.'
            )
         );
      confirmation_show_content(s, 600, 320);
      w3_el('id-confirmation-container').style.height = '100%';
   }
   return true;
}
