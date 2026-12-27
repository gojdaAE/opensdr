// OpenSDR Modern Adaptive CW Decoder (Latin + Cyrillic + Auto-Detection)

var cw = {
   ext_name: 'CW_decoder',    // must match cw_decoder.cpp:cw_decoder_ext.name
   first_time: true,
   pboff: -1,
   test: 0,

   // Settings
   alphabet: 'auto',          // 'auto' | 'lat' | 'cyr'
   detected_script: 'lat',    // current auto-detected script ('lat' | 'cyr')
   is_auto_wpm: true,
   auto_wpm: 20,
   fixed_wpm: 20,
   is_auto_thresh: true,
   threshold_dB: 55,
   live_th_dB: 75,
   afc: true,
   show_morse: false,

   // Live telemetry
   pitch_hz: 700,
   snr_db: 0,
   key_down: 0,

   // Scope ring buffer
   scope_max: 420,
   scope_buf: [],
   scope_raf: 0,

   // Decoded token history for instant on-the-fly script re-rendering
   tokens: [],
   max_tokens: 6000,
   log_txt: '',
   log_mins: 0,
   log_interval: null,

   // International Latin Morse table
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
      // Cyrillic-exclusive codes shown meaningfully if forced to Latin
      '---.':'CH', '----':'SH', '..--':'YU', '..-..':'É', '.-.-':'Ä', '--.--':'Ъ'
   },

   // Russian / Cyrillic Morse table (GOST / ITU-R M.1677)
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

   // Codes that uniquely identify Russian/Cyrillic CW (not standard English letters)
   CYR_ONLY: { '---.':5, '----':5, '..--':5, '..-..':4, '--.--':5, '.-.-':3 },

   // High-frequency Russian CW words (for auto-detection even without Ч/Ш/Ю/Я/Э/Ъ)
   RU_WORDS: {
      'ЗДР':1,'ПРИВЕТ':1,'СПАСИБО':1,'ПОКА':1,'ДОБРЫЙ':1,'ВЕЧЕР':1,'ДЕНЬ':1,'УТРО':1,
      'РАПОРТ':1,'СЛЫШУ':1,'ХОРОШО':1,'ОЧЕНЬ':1,'МЕНЯ':1,'ВАС':1,'ЗОВЕТ':1,'ВСЕМ':1,
      'ТУТ':1,'ЗДЕСЬ':1,'ГОРОД':1,'МОСКВА':1,'РОССИЯ':1,'ПОГОДА':1,'ТЕПЛО':1,'ХОЛОДНО':1,
      'ПЕРЕДАЮ':1,'ПРИЕМ':1,'СВЯЗЬ':1,'РАБОТА':1,'РАБОТАЮ':1,'ГРУППА':1,'ДЛЯ':1,'КАК':1,
      'ЧТО':1,'ЭТО':1,'ИМЯ':1,'ЗОВУТ':1,'ДОРОГОЙ':1,'ДРУГ':1,'КОЛЛЕГА':1,'УСПЕХОВ':1,
      'ЗДОРОВЬЯ':1,'ВСТРЕЧИ':1,'БЛАГОДАРЮ':1,'ПОНЯЛ':1,'ПРИНЯЛ':1,'ДАЮ':1,'МОЙ':1,
      'ВАШ':1,'НАШ':1,'КТО':1,'ГДЕ':1,'КОГДА':1,'ТОЖЕ':1,'ОПЕРАТОР':1,'СТАНЦИЯ':1,
      'АНТЕННА':1,'МОЩНОСТЬ':1,'ТРАНСИВЕР':1,'ПОЗЫВНОЙ':1,'КОНЕЦ':1,'СЛУШАЮ':1,
      'ПОЖАЛУЙСТА':1,'ИЗВИНИТЕ':1,'НОМЕР':1,'КОНТРОЛЬ':1,'СЕТЬ':1,'СЛУЖБА':1,
      'ДОКЛАД':1,'ЗАПРОС':1,'ОТВЕТ':1,'ПРОВЕРКА':1,'СЛЫШИМОСТЬ':1,'ДАЛЕЕ':1,'СЛЕД':1,
      'ОБЛАСТЬ':1,'КРАЙ':1,'РАЙОН':1,'ПИТЕР':1,'СПБ':1,'УРАЛ':1,'СИБИРЬ':1,'ВОЛГА':1,
      'ПЯТЬ':1,'ДЕВЯТЬ':1,'НОЛЬ':1,'ОДИН':1,'ДВА':1,'ТРИ':1,'ЧЕТЫРЕ':1,'ШЕСТЬ':1
   },

   // High-frequency International / English ham CW words
   LAT_WORDS: {
      'CQ':1,'DE':1,'TEST':1,'RST':1,'QTH':1,'QSL':1,'QRM':1,'QRN':1,'QSB':1,'QSY':1,
      'QRZ':1,'QSO':1,'QRT':1,'QRP':1,'PSE':1,'TNX':1,'TKS':1,'TU':1,'OM':1,'YL':1,
      'NAME':1,'RIG':1,'ANT':1,'PWR':1,'WX':1,'TEMP':1,'FB':1,'FER':1,'HR':1,'UR':1,
      'MY':1,'IS':1,'THE':1,'AND':1,'FOR':1,'YOU':1,'FROM':1,'HERE':1,'GOOD':1,'HELLO':1,
      'CALL':1,'BK':1,'KN':1,'AR':1,'SK':1,'ES':1,'DR':1,'SRI':1,'AGN':1,'INFO':1,
      'LOC':1,'GRID':1,'WAIT':1,'OVER':1,'BEST':1,'WISHES':1,'SOLID':1,'COPY':1,'BEACON':1
   }
};

function CW_decoder_main()
{
   ext_switch_to_client(cw.ext_name, cw.first_time, cw_decoder_recv);
   if (!cw.first_time)
      cw_decoder_controls_setup();
   cw.first_time = false;
}

function cw_decoder_recv(data)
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
            cw_decoder_controls_setup();
            break;

         case "cw_tok":
            cw_push_token(val);
            break;

         case "cw_stat":
            cw_handle_stat(val);
            break;

         case "cw_wpm":
            if (cw.is_auto_wpm) {
               cw.auto_wpm = +val || cw.auto_wpm;
               cw_update_hud();
            }
            break;

         case "cw_chars":
            // Legacy fallback if ever sent
            var decoded = kiwi_decodeURIComponent('CW', val);
            if (decoded) {
               cw.tokens.push({ raw_text: decoded });
               cw_render_console();
            }
            break;

         case "bar_pct":
            if (cw.test) {
               var pct = w3_clamp(parseInt(val, 10) || 0, 0, 100);
               var el = w3_el('id-cw-bar');
               if (el) el.style.width = pct + '%';
            }
            break;

         case "test_done":
            break;

         default:
            break;
      }
   }
}

function cw_esc_html(s)
{
   return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
}

function cw_is_callsign(latWord)
{
   // Matches standard amateur radio callsigns (e.g. UA3ABC, W1AW, DL1XYZ, R3AA, K1ABC/P)
   return /^[A-Z0-9]{1,3}[0-9][A-Z]{1,4}(\/[A-Z0-9]{1,3})?$/.test(latWord) && /[A-Z]/.test(latWord);
}

function cw_score_word(wordToks)
{
   var cyrScore = 0;
   var latScore = 0;
   var latStr = '';
   var cyrStr = '';

   for (var i = 0; i < wordToks.length; i++) {
      var t = wordToks[i].tok;
      if (cw.CYR_ONLY[t]) {
         // '.-.-' alone can be prosign; inside a word it's strongly Russian Я
         if (t !== '.-.-' || wordToks.length >= 2) cyrScore += cw.CYR_ONLY[t];
      }
      var lc = cw.LAT_MAP[t];
      var cc = cw.CYR_MAP[t];
      if (lc && lc.length === 1) latStr += lc;
      if (cc && cc.length === 1) cyrStr += cc;
   }

   if (cyrStr.length >= 2 && cw.RU_WORDS[cyrStr]) cyrScore += 6;
   if (latStr.length >= 2 && cw.LAT_WORDS[latStr]) latScore += 6;

   // Standard callsigns stay Latin even inside mixed QSOs (unless Cyrillic-only morse present)
   if (cyrScore === 0 && latStr.length >= 3 && cw_is_callsign(latStr)) {
      return { cyr: 0, lat: 4, isCall: true };
   }

   // Characteristic Russian CW bigrams when no hard dictionary match yet
   if (cyrScore === 0 && latScore === 0 && cyrStr.length >= 4) {
      var ruHits = (cyrStr.match(/ПР|СТ|ОВ|ЕН|РА|ПО|КО|РО|ТО|НО|НА|ЗА|ЗДР|ВСЕ|ЫЙ|ИЙ|Ь/g) || []).length;
      var enHits = (latStr.match(/TH|CH|SH|WH|QU|CK|ING|ION|THE|AND|FOR|YOU/g) || []).length;
      if (ruHits >= 2 && enHits === 0) cyrScore += 2;
      else if (enHits >= 2 && ruHits === 0) latScore += 2;
   }

   return { cyr: cyrScore, lat: latScore, isCall: false };
}

function cw_decode_tokens()
{
   var html = '';
   var plain = '';
   var mode = cw.alphabet; // 'auto' | 'lat' | 'cyr'

   // Group tokens into words separated by '_'
   var groups = [];
   var cur = [];
   for (var i = 0; i < cw.tokens.length; i++) {
      var item = cw.tokens[i];
      if (item.raw_text !== undefined) {
         if (cur.length) { groups.push({ type: 'word', toks: cur }); cur = []; }
         groups.push({ type: 'raw', text: item.raw_text });
      } else if (item.tok === '_') {
         if (cur.length) { groups.push({ type: 'word', toks: cur }); cur = []; }
         groups.push({ type: 'space' });
      } else {
         cur.push(item);
      }
   }
   if (cur.length) groups.push({ type: 'word', toks: cur });

   // Auto-detection rolling state across the conversation
   var activeScript = 'lat';
   var cyrMomentum = 0;
   var latMomentum = 0;

   for (var g = 0; g < groups.length; g++) {
      var grp = groups[g];
      if (grp.type === 'space') {
         html += ' ';
         plain += ' ';
         continue;
      }
      if (grp.type === 'raw') {
         html += cw_esc_html(grp.text);
         plain += grp.text;
         continue;
      }

      var useCyr = (mode === 'cyr');
      if (mode === 'auto') {
         var sc = cw_score_word(grp.toks);
         if (sc.cyr > 0 && sc.cyr >= sc.lat) {
            cyrMomentum = Math.min(8, cyrMomentum + sc.cyr);
            latMomentum = Math.max(0, latMomentum - 2);
            activeScript = 'cyr';
            useCyr = true;
         } else if (sc.isCall) {
            // Keep amateur callsigns in Latin without killing Russian QSO momentum
            useCyr = false;
         } else if (sc.lat > 0 && sc.lat > sc.cyr) {
            latMomentum = Math.min(8, latMomentum + sc.lat);
            cyrMomentum = Math.max(0, cyrMomentum - 2);
            if (latMomentum >= 4 && cyrMomentum <= 1) activeScript = 'lat';
            useCyr = (activeScript === 'cyr' && sc.lat < 4);
         } else {
            useCyr = (activeScript === 'cyr');
         }
      }

      var map = useCyr ? cw.CYR_MAP : cw.LAT_MAP;
      for (var k = 0; k < grp.toks.length; k++) {
         var pat = grp.toks[k].tok;
         var ch = map[pat];
         if (ch) {
            html += cw_esc_html(ch);
            plain += ch;
            if (cw.show_morse) {
               html += '<span class="cl-cw-morse-hint">(' + cw_esc_html(pat) + ')</span>';
            }
         } else {
            html += '<span class="cl-cw-unk" title="' + cw_esc_html(pat) + '">?' +
               (cw.show_morse ? '[' + cw_esc_html(pat) + ']' : '') + '</span>';
            plain += '?';
         }
      }
   }

   cw.detected_script = (mode === 'auto') ? activeScript : mode;
   cw.log_txt = plain;
   return html;
}

function cw_push_token(tok)
{
   if (!tok) return;
   // Collapse consecutive spaces
   if (tok === '_') {
      if (cw.tokens.length === 0 || cw.tokens[cw.tokens.length - 1].tok === '_') return;
   }
   cw.tokens.push({ tok: tok });
   if (cw.tokens.length > cw.max_tokens) {
      cw.tokens.splice(0, cw.tokens.length - cw.max_tokens);
   }
   cw_render_console();
   cw_update_hud();
}

function cw_render_console()
{
   var box = w3_el('id-cw-console-msg');
   if (!box) return;
   var atBottom = (box.scrollHeight - box.scrollTop - box.clientHeight) < 28;
   box.innerHTML = cw_decode_tokens();
   if (atBottom) box.scrollTop = box.scrollHeight;
}

function cw_handle_stat(val)
{
   var a = val.split(',');
   if (a.length < 7) return;
   var wpm = +a[0];
   var pitch = +a[1];
   var snr = +a[2];
   var sig = +a[3];
   var th = +a[4];
   var key = +a[5];
   var noi = +a[6];

   if (cw.is_auto_wpm && wpm > 0) cw.auto_wpm = wpm;
   if (pitch > 0) cw.pitch_hz = pitch;
   cw.snr_db = snr;
   cw.key_down = key;
   cw.live_th_dB = th;
   if (cw.is_auto_thresh) {
      var thInp = w3_el('id-cw-thresh-inp');
      if (thInp) thInp.value = Math.round(th);
   }

   cw.scope_buf.push({ sig: sig, th: th, key: key, noi: noi });
   if (cw.scope_buf.length > cw.scope_max) cw.scope_buf.shift();

   cw_update_hud();
   if (!cw.scope_raf) {
      cw.scope_raf = requestAnimationFrame(cw_draw_scope);
   }
}

function cw_update_hud()
{
   var led = w3_el('id-cw-key-led');
   if (led) led.classList.toggle('is-on', !!cw.key_down);

   var wpmEl = w3_el('id-cw-hud-wpm');
   var curWpm = cw.is_auto_wpm ? cw.auto_wpm : cw.fixed_wpm;
   if (wpmEl) wpmEl.textContent = curWpm + ' WPM';

   var cardWpm = w3_el('id-cw-auto-wpm');
   if (cardWpm) cardWpm.textContent = curWpm + ' WPM';

   var pitchEl = w3_el('id-cw-hud-pitch');
   if (pitchEl) pitchEl.textContent = Math.round(cw.pitch_hz) + ' Hz' + (cw.afc ? ' AFC' : '');

   var snrEl = w3_el('id-cw-hud-snr');
   if (snrEl) snrEl.textContent = cw.snr_db.toFixed(1) + ' dB';

   var langEl = w3_el('id-cw-hud-lang');
   if (langEl) {
      var isCyr = (cw.alphabet === 'cyr') || (cw.alphabet === 'auto' && cw.detected_script === 'cyr');
      if (cw.alphabet === 'auto') {
         langEl.textContent = isCyr ? 'AUTO · РУС' : 'AUTO · LAT';
      } else {
         langEl.textContent = isCyr ? 'РУС (CYR)' : 'LAT';
      }
      langEl.classList.toggle('is-cyr', isCyr);
      langEl.classList.toggle('is-accent', !isCyr);
   }

   var tapeEl = w3_el('id-cw-hud-tape');
   if (tapeEl) {
      var start = Math.max(0, cw.tokens.length - 18);
      var parts = [];
      for (var i = start; i < cw.tokens.length; i++) {
         var tk = cw.tokens[i].tok;
         if (tk) parts.push(tk === '_' ? '/' : tk);
      }
      tapeEl.textContent = parts.join(' ');
   }
}

function cw_css_var(name, fallback)
{
   try {
      var v = getComputedStyle(document.documentElement).getPropertyValue(name).trim();
      return v || fallback;
   } catch (e) {
      return fallback;
   }
}

function cw_draw_scope()
{
   cw.scope_raf = 0;
   var cv = w3_el('id-cw-canvas');
   if (!cv) return;
   var rect = cv.getBoundingClientRect();
   var cssW = Math.max(200, Math.round(rect.width || 1044));
   var cssH = Math.max(60, Math.round(rect.height || 104));
   var dpr = Math.min(window.devicePixelRatio || 1, 2);
   if (cv.width !== Math.round(cssW * dpr) || cv.height !== Math.round(cssH * dpr)) {
      cv.width = Math.round(cssW * dpr);
      cv.height = Math.round(cssH * dpr);
   }

   var ctx = cv.getContext('2d');
   ctx.save();
   ctx.scale(dpr, dpr);

   var bg = cw_css_var('--ui-bg', '#090d12');
   var grid = cw_css_var('--ui-border', '#253140');
   var accent = cw_css_var('--ui-accent', '#58a6ff');
   var ok = cw_css_var('--ui-success', '#4ade80');
   var warn = cw_css_var('--ui-warning', '#e5b454');
   var muted = cw_css_var('--ui-text-muted', '#7b8fa3');

   var padR = 46;
   var plotW = cssW - padR;
   var ribbonH = 10;
   var plotH = cssH - ribbonH - 4;

   ctx.fillStyle = bg;
   ctx.fillRect(0, 0, cssW, cssH);

   // Dynamic vertical range around recent data (keeps waveform centered & crisp)
   var buf = cw.scope_buf;
   var lo = 15, hi = 90;
   if (buf.length > 4) {
      var minV = 100, maxV = 0;
      for (var i = 0; i < buf.length; i++) {
         var b = buf[i];
         if (b.noi < minV) minV = b.noi;
         if (b.sig < minV) minV = b.sig;
         if (b.sig > maxV) maxV = b.sig;
         if (b.th > maxV) maxV = b.th;
      }
      lo = Math.max(0, Math.floor((minV - 8) / 10) * 10);
      hi = Math.min(100, Math.ceil((maxV + 10) / 10) * 10);
      if (hi - lo < 30) {
         var mid = 0.5 * (lo + hi);
         lo = Math.max(0, Math.floor((mid - 15) / 10) * 10);
         hi = Math.min(100, lo + 30);
      }
   }

   var yOf = function(db) {
      var norm = (db - lo) / (hi - lo);
      return plotH - Math.max(0, Math.min(1, norm)) * (plotH - 8) - 4;
   };

   // Horizontal dB grid
   ctx.font = '10px "Google Sans Code", ui-monospace, Consolas, monospace';
   ctx.textBaseline = 'middle';
   for (var d = Math.ceil(lo / 10) * 10; d <= hi; d += 10) {
      var gy = Math.round(yOf(d)) + 0.5;
      ctx.strokeStyle = grid;
      ctx.globalAlpha = 0.45;
      ctx.beginPath();
      ctx.moveTo(0, gy);
      ctx.lineTo(plotW, gy);
      ctx.stroke();
      ctx.globalAlpha = 0.85;
      ctx.fillStyle = muted;
      ctx.fillText(d + ' dB', plotW + 6, gy);
   }
   ctx.globalAlpha = 1;

   // Plot history
   var n = buf.length;
   if (n > 1) {
      var dx = plotW / (cw.scope_max - 1);
      var x0 = plotW - (n - 1) * dx;

      // Key-down ribbon along bottom + subtle shaded bands
      for (var j = 0; j < n; j++) {
         if (buf[j].key) {
            var rx = x0 + j * dx;
            ctx.fillStyle = ok;
            ctx.globalAlpha = 0.10;
            ctx.fillRect(rx, 0, Math.ceil(dx) + 0.5, plotH);
            ctx.globalAlpha = 0.90;
            ctx.fillRect(rx, plotH + 3, Math.ceil(dx) + 0.5, ribbonH - 2);
         }
      }
      ctx.globalAlpha = 1;

      // Noise floor trace (subtle)
      ctx.strokeStyle = muted;
      ctx.globalAlpha = 0.45;
      ctx.lineWidth = 1;
      ctx.beginPath();
      for (var j = 0; j < n; j++) {
         var nx = x0 + j * dx;
         var ny = yOf(buf[j].noi);
         if (j === 0) ctx.moveTo(nx, ny);
         else ctx.lineTo(nx, ny);
      }
      ctx.stroke();

      // Threshold line (dashed amber/cyan)
      ctx.strokeStyle = cw.is_auto_thresh ? accent : warn;
      ctx.globalAlpha = 0.85;
      ctx.setLineDash([4, 3]);
      ctx.lineWidth = 1.25;
      ctx.beginPath();
      for (var j = 0; j < n; j++) {
         var tx = x0 + j * dx;
         var ty = yOf(buf[j].th);
         if (j === 0) ctx.moveTo(tx, ty);
         else ctx.lineTo(tx, ty);
      }
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.globalAlpha = 1;

      // Signal envelope curve (green when keyed, accent-soft when idle)
      ctx.lineWidth = 1.75;
      for (var j = 1; j < n; j++) {
         ctx.strokeStyle = buf[j].key ? ok : accent;
         ctx.beginPath();
         ctx.moveTo(x0 + (j - 1) * dx, yOf(buf[j - 1].sig));
         ctx.lineTo(x0 + j * dx, yOf(buf[j].sig));
         ctx.stroke();
      }
   }

   ctx.restore();
}

function cw_decoder_controls_setup()
{
   var p = ext_param();
   var do_test = false, do_help = false;
   if (p) {
      p = p.split(',');
      p.forEach(function(a, i) {
         var r;
         if (i === 0 && isNumber(a)) {
            cw.pboff_locked = +a;
         } else if ((r = w3_ext_param('wpm', a)).match && isNumber(r.num)) {
            cw.is_auto_wpm = false;
            cw.fixed_wpm = w3_clamp(r.num, 5, 65);
         } else if (w3_ext_param('cyr', a).match || w3_ext_param('ru', a).match) {
            cw.alphabet = 'cyr';
         } else if (w3_ext_param('lat', a).match) {
            cw.alphabet = 'lat';
         } else if (w3_ext_param('test', a).match) {
            do_test = true;
         } else if (w3_ext_param('help', a).match) {
            do_help = true;
         }
      });
   }

   var data_html =
      time_display_html('cw') +
      '<div id="id-cw-data">' +
         '<div class="cl-cw-hud">' +
            '<div class="cl-cw-hud-left">' +
               '<span id="id-cw-key-led" class="cl-cw-key-led" title="Key state"></span>' +
               '<span class="cl-cw-pill"><strong id="id-cw-hud-wpm">20 WPM</strong></span>' +
               '<span class="cl-cw-pill">Pitch <strong id="id-cw-hud-pitch">700 Hz AFC</strong></span>' +
               '<span class="cl-cw-pill">SNR <strong id="id-cw-hud-snr">0.0 dB</strong></span>' +
               '<span id="id-cw-hud-lang" class="cl-cw-pill is-accent">AUTO · LAT</span>' +
            '</div>' +
            '<div class="cl-cw-hud-right">' +
               '<span id="id-cw-hud-tape" class="cl-cw-tape" title="Recent Morse code elements"></span>' +
            '</div>' +
         '</div>' +
         '<div class="cl-cw-scope-wrap">' +
            '<canvas id="id-cw-canvas"></canvas>' +
         '</div>' +
         '<div class="cl-cw-console-wrap">' +
            '<div id="id-cw-console-msg"></div>' +
         '</div>' +
      '</div>';

   var controls_html =
      '<div id="id-cw-controls">' +
         '<div class="cl-cw-ctrl-hdr">' +
            '<div class="cl-cw-ctrl-title">CW Decoder</div>' +
         '</div>' +

         '<div class="cl-cw-lang-bar">' +
            '<span class="cl-cw-card-label">Alphabet</span>' +
            '<div class="cl-cw-seg" role="group" aria-label="Morse alphabet">' +
               '<button id="id-cw-lang-auto" type="button" class="cl-cw-seg-btn' + (cw.alphabet === 'auto' ? ' is-active' : '') + '" onclick="cw_set_alphabet(\'auto\')" title="Automatic Cyrillic / Latin detection">Auto</button>' +
               '<button id="id-cw-lang-lat" type="button" class="cl-cw-seg-btn' + (cw.alphabet === 'lat' ? ' is-active' : '') + '" onclick="cw_set_alphabet(\'lat\')" title="International Latin Morse">LAT</button>' +
               '<button id="id-cw-lang-cyr" type="button" class="cl-cw-seg-btn' + (cw.alphabet === 'cyr' ? ' is-active' : '') + '" onclick="cw_set_alphabet(\'cyr\')" title="Russian Cyrillic Morse (Кириллица)">РУС</button>' +
            '</div>' +
         '</div>' +

         '<div class="cl-cw-cards">' +
            '<div class="cl-cw-card">' +
               '<div class="cl-cw-card-top">' +
                  '<span class="cl-cw-card-label">Speed (WPM)</span>' +
                  '<label class="cl-cw-check"><input id="id-cw-auto-wpm-cb" type="checkbox"' + (cw.is_auto_wpm ? ' checked' : '') + ' onchange="cw_decoder_auto_wpm_cb(this.checked)"> Auto</label>' +
               '</div>' +
               '<div class="cl-cw-card-body">' +
                  '<span id="id-cw-auto-wpm" class="cl-cw-big-num"' + (cw.is_auto_wpm ? '' : ' style="display:none"') + '>' + cw.auto_wpm + ' WPM</span>' +
                  '<input id="id-cw-fixed-wpm-inp" class="cl-cw-num-input" type="number" min="5" max="65" value="' + cw.fixed_wpm + '"' + (cw.is_auto_wpm ? ' style="display:none"' : '') + ' onchange="cw_decoder_wpm_cb(this.value)">' +
                  '<button type="button" class="cl-cw-btn" style="margin-left:auto;padding:3px 8px;border-radius:6px;border:1px solid var(--ui-border);background:var(--ui-surface-2);color:var(--ui-text-soft);cursor:pointer;font-size:11px;" onclick="cw_reset_cb()" title="Reset WPM and noise trackers">Reset</button>' +
               '</div>' +
            '</div>' +

            '<div class="cl-cw-card">' +
               '<div class="cl-cw-card-top">' +
                  '<span class="cl-cw-card-label">Threshold (dB)</span>' +
                  '<label class="cl-cw-check"><input id="id-cw-auto-th-cb" type="checkbox"' + (cw.is_auto_thresh ? ' checked' : '') + ' onchange="cw_decoder_auto_thresh_cb(this.checked)"> Auto</label>' +
               '</div>' +
               '<div class="cl-cw-card-body">' +
                  '<input id="id-cw-thresh-inp" class="cl-cw-num-input" type="number" min="5" max="98" step="1" value="' + cw.threshold_dB + '"' + (cw.is_auto_thresh ? ' disabled' : '') + ' onchange="cw_decoder_threshold_cb(this.value)">' +
                  '<label class="cl-cw-check" style="margin-left:auto;" title="Automatic Pitch Tracking inside passband"><input id="id-cw-afc-cb" type="checkbox"' + (cw.afc ? ' checked' : '') + ' onchange="cw_afc_cb(this.checked)"> AFC</label>' +
               '</div>' +
            '</div>' +
         '</div>' +

         '<div class="cl-cw-actions">' +
            '<button id="id-cw-morse-btn" type="button" class="cl-cw-btn' + (cw.show_morse ? ' is-on' : '') + '" onclick="cw_toggle_morse_cb()" title="Show raw dots and dashes inline">.- Morse</button>' +
            '<button type="button" class="cl-cw-btn" onclick="cw_copy_cb()" title="Copy decoded text">Copy</button>' +
            '<button type="button" class="cl-cw-btn" onclick="cw_clear_button_cb()" title="Clear console">Clear</button>' +
            '<button type="button" class="cl-cw-btn" onclick="cw_log_cb()" title="Download decoded text as .txt">Save</button>' +
            '<button id="id-cw-test" type="button" class="cl-cw-btn" onclick="cw_test_cb()" title="Play built-in 12 kHz CW test sample">Test</button>' +
            '<div id="id-cw-bar-container" class="cl-cw-bar-wrap" style="display:none"><div id="id-cw-bar" class="cl-cw-bar-fill"></div></div>' +
         '</div>' +
      '</div>';

   ext_panel_show(controls_html, data_html, null);
   time_display_setup('cw');

   ext_set_data_height(312);
   ext_set_controls_width_height(430, 224);

   if (ext_nom_sample_rate() != 12000) {
      var tb = w3_el('id-cw-test');
      if (tb) tb.disabled = true;
   }

   cw.scope_buf = [];
   cw.tokens = [];
   cw.detected_script = (cw.alphabet === 'cyr') ? 'cyr' : 'lat';

   ext_send('SET cw_start=0');
   ext_send('SET cw_afc=' + (cw.afc ? 1 : 0));
   ext_send('SET cw_auto_thresh=' + (cw.is_auto_thresh ? 1 : 0));
   ext_send('SET cw_threshold=' + Math.round(cw.threshold_dB));
   if (!cw.is_auto_wpm) ext_send('SET cw_wpm=' + cw.fixed_wpm + ',0');

   cw.pboff = -1;
   CW_decoder_environment_changed();
   cw_update_hud();
   cw_draw_scope();

   if (do_test) cw_test_cb();
   if (do_help) extint_help_click();
}

function CW_decoder_environment_changed(changed)
{
   var pboff = Math.abs(ext_get_passband_center_freq() - ext_get_carrier_freq());
   var pb = (typeof ext_get_passband == 'function') ? ext_get_passband() : { low: 200, high: 1200 };
   var pb_lo = 180, pb_hi = 3200;
   if (pb && isNumber(pb.low) && isNumber(pb.high)) {
      if (pb.low >= 0 && pb.high >= 0) {
         pb_lo = Math.min(pb.low, pb.high);
         pb_hi = Math.max(pb.low, pb.high);
      } else if (pb.low <= 0 && pb.high <= 0) {
         pb_lo = Math.min(Math.abs(pb.low), Math.abs(pb.high));
         pb_hi = Math.max(Math.abs(pb.low), Math.abs(pb.high));
      } else {
         pb_lo = 180;
         pb_hi = Math.max(Math.abs(pb.low), Math.abs(pb.high));
      }
   }
   pb_lo = Math.max(150, Math.round(pb_lo));
   pb_hi = Math.max(pb_lo + 80, Math.min(4600, Math.round(pb_hi)));
   var key = pb_lo + ':' + pb_hi + ':' + Math.round(pboff);
   if (cw.pb_key !== key) {
      var first_and_locked = (cw.pboff === -1 && cw.pboff_locked);
      var pbo = first_and_locked ? cw.pboff_locked : pboff;
      if (first_and_locked || !cw.pboff_locked) {
         ext_send('SET cw_pb=' + pb_lo + ',' + pb_hi + ',' + Math.round(pbo));
      }
      cw.pboff = pboff;
      cw.pb_key = key;
   }
   if (changed && changed.resize) cw_draw_scope();
}

function cw_set_alphabet(mode)
{
   cw.alphabet = mode;
   ['auto', 'lat', 'cyr'].forEach(function(m) {
      var btn = w3_el('id-cw-lang-' + m);
      if (btn) btn.classList.toggle('is-active', m === mode);
   });
   // Instantly re-render the ENTIRE already-received text buffer on the fly!
   cw_render_console();
   cw_update_hud();
}

function cw_toggle_morse_cb()
{
   cw.show_morse = !cw.show_morse;
   var btn = w3_el('id-cw-morse-btn');
   if (btn) btn.classList.toggle('is-on', cw.show_morse);
   cw_render_console();
}

function cw_afc_cb(checked)
{
   cw.afc = !!checked;
   ext_send('SET cw_afc=' + (cw.afc ? 1 : 0));
   cw_update_hud();
}

function cw_reset_cb()
{
   ext_send('SET cw_reset');
   cw.scope_buf = [];
   cw_draw_scope();
}

function cw_clear_button_cb()
{
   cw.tokens = [];
   cw.log_txt = '';
   cw.detected_script = (cw.alphabet === 'cyr') ? 'cyr' : 'lat';
   var box = w3_el('id-cw-console-msg');
   if (box) box.innerHTML = '';
   cw_update_hud();
}

function cw_copy_cb()
{
   if (!cw.log_txt) return;
   if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(cw.log_txt).catch(function() {});
   }
}

function cw_log_cb()
{
   var txt = new Blob([cw.log_txt], { type: 'text/plain;charset=utf-8' });
   var a = document.createElement('a');
   a.style.display = 'none';
   a.href = window.URL.createObjectURL(txt);
   a.download = kiwi_timestamp_filename('CW.', '.log.txt');
   document.body.appendChild(a);
   a.click();
   window.URL.revokeObjectURL(a.href);
   document.body.removeChild(a);
}

function cw_decoder_auto_wpm_cb(checked)
{
   cw.is_auto_wpm = !!checked;
   var autoEl = w3_el('id-cw-auto-wpm');
   var fixEl = w3_el('id-cw-fixed-wpm-inp');
   if (autoEl) autoEl.style.display = cw.is_auto_wpm ? '' : 'none';
   if (fixEl) {
      fixEl.style.display = cw.is_auto_wpm ? 'none' : '';
      if (!cw.is_auto_wpm) {
         cw.fixed_wpm = w3_clamp(cw.auto_wpm || 20, 5, 65);
         fixEl.value = cw.fixed_wpm;
      }
   }
   ext_send('SET cw_wpm=' + (cw.is_auto_wpm ? 0 : cw.fixed_wpm) + ',0');
   cw_update_hud();
}

function cw_decoder_wpm_cb(val)
{
   var w = w3_clamp(parseInt(val, 10) || 20, 5, 65);
   cw.fixed_wpm = w;
   var fixEl = w3_el('id-cw-fixed-wpm-inp');
   if (fixEl) fixEl.value = w;
   if (!cw.is_auto_wpm) {
      ext_send('SET cw_wpm=' + w + ',0');
   }
   cw_update_hud();
}

function cw_decoder_auto_thresh_cb(checked)
{
   cw.is_auto_thresh = !!checked;
   var inp = w3_el('id-cw-thresh-inp');
   if (inp) inp.disabled = cw.is_auto_thresh;
   ext_send('SET cw_auto_thresh=' + (cw.is_auto_thresh ? 1 : 0));
   if (!cw.is_auto_thresh) {
      cw.threshold_dB = w3_clamp(Math.round(cw.live_th_dB || cw.threshold_dB), 5, 98);
      if (inp) inp.value = cw.threshold_dB;
      ext_send('SET cw_threshold=' + Math.round(cw.threshold_dB));
   }
}

function cw_decoder_threshold_cb(val)
{
   var db = w3_clamp(parseFloat(val) || 55, 5, 98);
   cw.threshold_dB = db;
   var inp = w3_el('id-cw-thresh-inp');
   if (inp) inp.value = Math.round(db);
   ext_send('SET cw_threshold=' + Math.round(db));
}

function cw_test_cb()
{
   cw.test = cw.test ? 0 : 1;
   var btn = w3_el('id-cw-test');
   if (btn) btn.classList.toggle('is-test-on', !!cw.test);
   var bar = w3_el('id-cw-bar');
   if (bar) bar.style.width = '0%';
   var wrap = w3_el('id-cw-bar-container');
   if (wrap) wrap.style.display = cw.test ? '' : 'none';
   ext_send('SET cw_test=' + cw.test);
}

function CW_decoder_blur()
{
   if (cw.scope_raf) {
      cancelAnimationFrame(cw.scope_raf);
      cw.scope_raf = 0;
   }
   ext_set_data_height();
   ext_send('SET cw_stop');
   kiwi_clearInterval(cw.log_interval);
}

function CW_decoder_config_html()
{
   ext_config_html(cw, 'cw', 'CW', 'CW decoder configuration');
}

function CW_decoder_help(show)
{
   if (show) {
      var s =
         w3_text('w3-medium w3-bold w3-text-aqua', 'OpenSDR Adaptive CW Decoder') +
         w3_div('w3-margin-T-8 w3-scroll-y|height:90%',
            w3_div('w3-margin-R-8',
               '<br><b>Algorithm:</b> Exact-frequency Hann-windowed matched filter with automatic passband pitch tracking (<b>AFC</b>), ' +
               'log-domain Schmitt hysteresis threshold, impulse glitch rejection, and instant-lock bimodal WPM tracking (5–65 WPM).<br><br>' +
               '<b>Alphabet (Auto / LAT / РУС):</b> Supports both International Latin and Russian Cyrillic (GOST) Morse code. ' +
               'Switching between <x1>Auto</x1>, <x1>LAT</x1>, and <x1>РУС</x1> re-decodes the entire received text buffer instantaneously on the fly. ' +
               'In <x1>Auto</x1> mode, Russian Cyrillic is detected automatically from Cyrillic-only Morse codes (Ч, Ш, Ю, Э, Я, Ъ) and Russian CW vocabulary, while preserving callsigns in Latin.<br><br>' +
               '<b>Tip:</b> Use <x1>CW</x1> or <x1>CWN</x1> mode. Keep <x1>AFC</x1> and <x1>Auto</x1> Threshold enabled for effortless hands-free copy even under QSB fading.<br><br>' +
               'URL parameters: ' + w3_text('|color:var(--ui-warning)', 'wpm:<i>num</i> &nbsp; cyr &nbsp; lat &nbsp; test')
            )
         );
      confirmation_show_content(s, 600, 360);
      w3_el('id-confirmation-container').style.height = '100%';
   }
   return true;
}
