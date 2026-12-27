// Copyright (c) 2026 OpenSDR contributors

var modern_ui = {
   storage_key: 'web888_ui_theme',
   themes: [
      { id:'midnight',  label:'Midnight',       scheme:'dark'  },
      { id:'oled',      label:'Obsidian OLED',  scheme:'dark'  },
      { id:'phosphor',  label:'Phosphor Green', scheme:'dark'  },
      { id:'ember',     label:'Ember',          scheme:'dark'  },
      { id:'nord',      label:'Nord',           scheme:'dark'  },
      { id:'dracula',   label:'Dracula',        scheme:'dark'  },
      { id:'synthwave', label:'Synthwave',      scheme:'dark'  },
      { id:'cloud',     label:'Cloud',          scheme:'light' },
      { id:'daylight',  label:'Daylight',       scheme:'light' },
      { id:'classic',   label:'Classic',        scheme:'light' }
   ]
};

function modern_ui_theme_entry(theme)
{
   for (var i = 0; i < modern_ui.themes.length; i++) {
      if (modern_ui.themes[i].id == theme) return modern_ui.themes[i];
   }
   return null;
}

function modern_ui_theme_valid(theme)
{
   return modern_ui_theme_entry(theme) !== null;
}

function modern_ui_stored_theme()
{
   var theme = (typeof kiwi_storeGet == 'function')?
      kiwi_storeGet(modern_ui.storage_key, 'midnight') :
      (window.localStorage ? (localStorage.getItem(modern_ui.storage_key) || 'midnight') : 'midnight');
   return modern_ui_theme_valid(theme)? theme : 'midnight';
}

function modern_ui_set_theme(theme, persist)
{
   var entry = modern_ui_theme_entry(theme) || modern_ui.themes[0];
   theme = entry.id;
   var scheme = entry.scheme || 'dark';
   document.documentElement.setAttribute('data-ui-theme', theme);
   document.documentElement.setAttribute('data-ui-scheme', scheme);
   var classic = theme == 'classic';
   document.documentElement.classList.toggle('ui-modern', !classic);
   document.documentElement.classList.toggle('ui-classic', classic);
   if (document.body) {
      document.body.classList.toggle('ui-modern', !classic);
      document.body.classList.toggle('ui-classic', classic);
   }

   if (persist != false) {
      if (typeof kiwi_storeSet == 'function') kiwi_storeSet(modern_ui.storage_key, theme);
      else if (window.localStorage) localStorage.setItem(modern_ui.storage_key, theme);
   }

   var select = document.getElementById('id-ui-theme-select');
   if (select && select.value != theme) select.value = theme;
   if (typeof mk_bands_scale == 'function' && typeof band_ctx != 'undefined' && band_ctx) {
      try { mk_bands_scale(); } catch (e) {}
   }
   if (typeof smeter_init == 'function' && typeof sMeter_ctx != 'undefined' && sMeter_ctx) {
      try { smeter_init(owrx.force_no_agc_thresh_smeter); } catch (e) {}
   }
   if (typeof S_meter_redraw == 'function' && typeof S_meter != 'undefined' && S_meter.data_canvas) {
      try { S_meter_redraw(); } catch (e) {}
   }
   return theme;
}

function modern_ui_theme_cb(value)
{
   modern_ui_set_theme(value, true);
}

function modern_ui_mount(target_id)
{
   modern_ui_set_theme(modern_ui_stored_theme(), false);
   var mount = target_id? document.getElementById(target_id) : document.querySelector('[data-ui-theme-mount]');
   if (!mount) return;

   var picker = document.querySelector('.ui-theme-picker');
   if (picker) {
      mount.appendChild(picker);
      var existingSel = document.getElementById('id-ui-theme-select');
      if (existingSel) existingSel.value = modern_ui_stored_theme();
      return;
   }

   var options = '';
   modern_ui.themes.forEach(function(theme) {
      options += '<option value="'+ theme.id +'">'+ theme.label +'</option>';
   });
   mount.innerHTML =
      '<label class="ui-theme-picker" title="Color theme">' +
         '<span class="ui-theme-picker-label">Theme</span>' +
         '<select id="id-ui-theme-select" class="ui-theme-select" aria-label="Color theme" ' +
            'onchange="modern_ui_theme_cb(this.value)">'+ options +'</select>' +
      '</label>';
   modern_ui_set_theme(modern_ui_stored_theme(), false);
}

modern_ui_set_theme(modern_ui_stored_theme(), false);
document.addEventListener('DOMContentLoaded', function() {
   modern_ui_set_theme(modern_ui_stored_theme(), false);
   modern_ui_mount();
});
