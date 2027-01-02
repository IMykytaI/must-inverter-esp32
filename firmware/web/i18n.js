(() => {
  const STORAGE_KEY = 'must_lang';
  let currentLang = localStorage.getItem(STORAGE_KEY) || 'uk';
  let dict = {};
  let loadedLang = '';
  let loadPromise = null;
  const listeners = [];

  function t(key, vars) {
    let s = Object.prototype.hasOwnProperty.call(dict, key) ? dict[key] : key;
    if (vars && typeof s === 'string') {
      for (const [k, v] of Object.entries(vars)) {
        s = s.replaceAll('{' + k + '}', String(v));
      }
    }
    return s;
  }

  function apply(root = document) {
    document.documentElement.lang = currentLang;
    root.querySelectorAll('[data-i18n]').forEach(el => {
      const k = el.dataset.i18n;
      if (k && Object.prototype.hasOwnProperty.call(dict, k)) el.textContent = dict[k];
    });
    root.querySelectorAll('[data-i18n-html]').forEach(el => {
      const k = el.dataset.i18nHtml;
      if (k && Object.prototype.hasOwnProperty.call(dict, k)) el.innerHTML = dict[k];
    });
    root.querySelectorAll('[data-i18n-placeholder]').forEach(el => {
      const k = el.dataset.i18nPlaceholder;
      if (k && Object.prototype.hasOwnProperty.call(dict, k)) el.placeholder = dict[k];
    });
    root.querySelectorAll('[data-i18n-title]').forEach(el => {
      const k = el.dataset.i18nTitle;
      if (k && Object.prototype.hasOwnProperty.call(dict, k)) el.title = dict[k];
    });
  }

  async function load(lang) {
    const code = (lang && /^[a-z]{2,3}$/.test(lang)) ? lang : 'uk';
    if (code === loadedLang && Object.keys(dict).length > 0) return true;
    currentLang = code;
    localStorage.setItem(STORAGE_KEY, code);
    try {
      let r = await fetch(`/i18n/${code}.json`, { cache: 'no-cache' });
      if (!r.ok && code !== 'en') {
        r = await fetch('/i18n/en.json', { cache: 'no-cache' });
      }
      if (!r.ok) return false;
      dict = await r.json();
      loadedLang = code;
      apply();
      listeners.forEach(fn => { try { fn(code); } catch (_) {} });
      return true;
    } catch (_) {
      return false;
    }
  }

  function sync(serverLang) {
    if (!serverLang || serverLang === loadedLang) return;
    load(serverLang);
  }

  function onChange(fn) {
    if (typeof fn === 'function') listeners.push(fn);
  }

  function fmtDur(sec) {
    const m = Math.floor((sec || 0) / 60);
    if (m < 1) return t('dur.lt1');
    const h = Math.floor(m / 60);
    const rm = m % 60;
    return h > 0 ? t('dur.hm', { h, m: rm }) : t('dur.m', { m: rm });
  }

  function fmtDurMin(min) {
    const m = Math.round(min || 0);
    if (m <= 0) return '—';
    const h = Math.floor(m / 60);
    const rm = m % 60;
    return h > 0 ? t('dur.hm', { h, m: rm }) : t('dur.m', { m: rm });
  }

  loadPromise = load(currentLang);
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', () => apply());
  }

  window.I18N = {
    get lang() { return currentLang; },
    get ready() { return loadPromise; },
    t,
    apply,
    load,
    sync,
    onChange,
    fmtDur,
    fmtDurMin
  };
})();