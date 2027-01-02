// Prosophor 项目介绍网站 —— 主题切换 / 复制命令 / 滚动出现
(function () {
  'use strict';

  // ---------- 主题切换（默认跟随系统，可手动覆盖） ----------
  var root = document.documentElement;
  var themeBtn = document.getElementById('themeBtn');

  function isDark() {
    var t = root.dataset.theme;
    if (t === 'dark') return true;
    if (t === 'light') return false;
    return !window.matchMedia('(prefers-color-scheme: light)').matches;
  }
  function paintTheme() {
    if (themeBtn) themeBtn.textContent = isDark() ? '☀' : '☾';
  }
  if (themeBtn) {
    themeBtn.addEventListener('click', function () {
      var next = isDark() ? 'light' : 'dark';
      root.dataset.theme = next;
      try { localStorage.setItem('prosophor-site-theme', next); } catch (e) {}
      paintTheme();
    });
  }
  paintTheme();

  // ---------- 复制命令 ----------
  document.querySelectorAll('.copy').forEach(function (btn) {
    btn.addEventListener('click', function () {
      var text;
      if (btn.dataset.copy) {
        var el = document.getElementById(btn.dataset.copy);
        text = el ? el.textContent : '';
      } else {
        var code = btn.parentElement && btn.parentElement.querySelector('code');
        text = code ? code.textContent : '';
      }
      if (!text) return;
      var done = function () {
        var old = btn.textContent;
        btn.textContent = '已复制';
        btn.classList.add('ok');
        setTimeout(function () { btn.textContent = old; btn.classList.remove('ok'); }, 1200);
      };
      if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(text).then(done, function () {});
      } else {
        var ta = document.createElement('textarea');
        ta.value = text;
        document.body.appendChild(ta);
        ta.select();
        try { document.execCommand('copy'); done(); } catch (e) {}
        document.body.removeChild(ta);
      }
    });
  });

  // ---------- 滚动出现 ----------
  var els = document.querySelectorAll('.reveal');
  if ('IntersectionObserver' in window) {
    var io = new IntersectionObserver(function (entries) {
      entries.forEach(function (en) {
        if (en.isIntersecting) {
          en.target.classList.add('in');
          io.unobserve(en.target);
        }
      });
    }, { rootMargin: '0px 0px -8% 0px', threshold: 0.05 });
    els.forEach(function (el) { io.observe(el); });
  } else {
    els.forEach(function (el) { el.classList.add('in'); });
  }
})();
