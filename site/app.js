(() => {
  'use strict';

  /* ---- Mobile Navigation Toggle ---- */
  const navToggle = document.getElementById('nav-toggle');
  const navLinks = document.getElementById('nav-links');
  if (navToggle && navLinks) {
    navToggle.addEventListener('click', () => {
      const open = navLinks.classList.toggle('open');
      navToggle.setAttribute('aria-expanded', open ? 'true' : 'false');
    });
    navLinks.querySelectorAll('a').forEach((link) => {
      link.addEventListener('click', () => {
        navLinks.classList.remove('open');
        navToggle.setAttribute('aria-expanded', 'false');
      });
    });
  }

  /* ---- Progressive Disclosure Info Popover (ⓘ) ---- */
  const popover = document.getElementById('info-popover');
  const popTitle = document.getElementById('info-pop-title');
  const popBody = document.getElementById('info-pop-body');
  let activeTrigger = null;
  let pinned = false;
  let hideTimer = null;

  function positionPopover(trigger) {
    if (!popover || !trigger) return;
    const rect = trigger.getBoundingClientRect();
    const pad = 12;
    const pw = popover.offsetWidth || 340;
    const ph = popover.offsetHeight || 120;

    let left = rect.left + rect.width / 2 - pw / 2;
    left = Math.max(pad, Math.min(window.innerWidth - pw - pad, left));

    let top = rect.bottom + 10;
    if (top + ph > window.innerHeight - pad && rect.top - ph - 10 >= pad) {
      top = rect.top - ph - 10;
    } else if (top + ph > window.innerHeight - pad) {
      top = Math.max(pad, window.innerHeight - ph - pad);
    }

    popover.style.left = `${Math.round(left)}px`;
    popover.style.top = `${Math.round(top)}px`;
  }

  function showPopover(trigger, isPin) {
    if (!popover || !popTitle || !popBody) return;
    clearTimeout(hideTimer);

    const content = trigger.parentElement?.querySelector('.info-content') ||
      trigger.closest('.card, .fx-item, .compat-card, .limit-item, .flash-check')?.querySelector('.info-content');
    const titleText = trigger.getAttribute('data-title') || 'Technical details';
    const bodyText = content ? content.innerHTML : (trigger.getAttribute('data-info') || '');
    if (!bodyText) return;

    if (activeTrigger && activeTrigger !== trigger) {
      activeTrigger.setAttribute('aria-expanded', 'false');
    }

    activeTrigger = trigger;
    pinned = Boolean(isPin);
    trigger.setAttribute('aria-expanded', 'true');
    popTitle.textContent = titleText;
    popBody.innerHTML = bodyText;
    popover.hidden = false;
    positionPopover(trigger);
  }

  function hidePopover(force) {
    if (!popover) return;
    if (pinned && !force) return;
    clearTimeout(hideTimer);
    if (activeTrigger) {
      activeTrigger.setAttribute('aria-expanded', 'false');
    }
    activeTrigger = null;
    pinned = false;
    popover.hidden = true;
  }

  function scheduleHide() {
    clearTimeout(hideTimer);
    hideTimer = setTimeout(() => hidePopover(false), 140);
  }

  document.querySelectorAll('.info-trigger').forEach((btn) => {
    btn.addEventListener('mouseenter', () => {
      if (!pinned) showPopover(btn, false);
    });
    btn.addEventListener('mouseleave', () => {
      if (!pinned) scheduleHide();
    });
    btn.addEventListener('focus', () => {
      if (!pinned) showPopover(btn, false);
    });
    btn.addEventListener('blur', () => {
      if (!pinned) scheduleHide();
    });
    btn.addEventListener('click', (e) => {
      e.preventDefault();
      e.stopPropagation();
      if (activeTrigger === btn && pinned) {
        hidePopover(true);
      } else {
        showPopover(btn, true);
      }
    });
  });

  if (popover) {
    popover.addEventListener('mouseenter', () => clearTimeout(hideTimer));
    popover.addEventListener('mouseleave', () => {
      if (!pinned) scheduleHide();
    });
  }

  document.addEventListener('click', (e) => {
    if (!activeTrigger || !popover || popover.hidden) return;
    if (!popover.contains(e.target) && !activeTrigger.contains(e.target)) {
      hidePopover(true);
    }
  });

  window.addEventListener('resize', () => {
    if (activeTrigger && popover && !popover.hidden) positionPopover(activeTrigger);
  });
  window.addEventListener('scroll', () => {
    if (activeTrigger && popover && !popover.hidden) positionPopover(activeTrigger);
  }, { passive: true });

  /* ---- Screenshot Lightbox ---- */
  const lightbox = document.getElementById('lightbox');
  const lbImg = document.getElementById('lb-img');
  const lbCaption = document.getElementById('lb-caption');
  const lbPrev = document.getElementById('lb-prev');
  const lbNext = document.getElementById('lb-next');
  const lbClose = document.getElementById('lb-close');
  const lbTriggers = Array.from(document.querySelectorAll('[data-lightbox]'));
  let lbIndex = 0;

  function openLightbox(idx) {
    if (!lightbox || !lbImg || !lbTriggers.length) return;
    lbIndex = (idx + lbTriggers.length) % lbTriggers.length;
    const item = lbTriggers[lbIndex];
    const src = item.getAttribute('data-src') || item.querySelector('img')?.getAttribute('src') || '';
    const alt = item.querySelector('img')?.getAttribute('alt') || '';
    const cap = item.getAttribute('data-caption') || alt;
    const isPixel = item.getAttribute('data-pixel') === 'true';

    lbImg.src = src;
    lbImg.alt = alt;
    lbImg.classList.toggle('pixel', isPixel);
    if (lbCaption) lbCaption.textContent = cap;
    lightbox.hidden = false;
    document.body.style.overflow = 'hidden';
    if (lbClose) lbClose.focus();
  }

  function closeLightbox() {
    if (!lightbox || lightbox.hidden) return;
    lightbox.hidden = true;
    document.body.style.overflow = '';
    const origin = lbTriggers[lbIndex];
    if (origin) origin.focus();
  }

  lbTriggers.forEach((btn, idx) => {
    btn.addEventListener('click', () => openLightbox(idx));
  });
  if (lbPrev) lbPrev.addEventListener('click', () => openLightbox(lbIndex - 1));
  if (lbNext) lbNext.addEventListener('click', () => openLightbox(lbIndex + 1));
  if (lbClose) lbClose.addEventListener('click', closeLightbox);
  if (lightbox) {
    lightbox.addEventListener('click', (e) => {
      if (e.target === lightbox || e.target.classList.contains('lb-frame')) closeLightbox();
    });
  }

  document.addEventListener('keydown', (e) => {
    if (e.key === 'Escape') {
      hidePopover(true);
      closeLightbox();
    } else if (lightbox && !lightbox.hidden) {
      if (e.key === 'ArrowLeft') openLightbox(lbIndex - 1);
      else if (e.key === 'ArrowRight') openLightbox(lbIndex + 1);
    }
  });

  /* ---- Flash & Download UI ---- */
  const F = window.Sum1Flasher;
  const flashUnsup = document.getElementById('flash-unsupported');
  const pkgInfoEl = document.getElementById('flash-pkg-info');
  const fileInput = document.getElementById('flash-file-input');
  const btnResetPkg = document.getElementById('btn-flash-reset');
  const btnDetect = document.getElementById('btn-flash-detect');
  const btnFlash = document.getElementById('btn-flash-start');
  const portWrap = document.getElementById('flash-port-wrap');
  const portSel = document.getElementById('flash-port-sel');
  const classicChk = document.getElementById('flash-classic');
  const statusEl = document.getElementById('flash-device-status');
  const progWrap = document.getElementById('flash-progress-wrap');
  const progFill = document.getElementById('flash-progress-fill');
  const progLabel = document.getElementById('flash-progress-label');
  const logEl = document.getElementById('flash-log');
  const dlTagEl = document.getElementById('dl-tag');
  const dlBtn = document.getElementById('btn-download-fwsc');
  const dlSizeEl = document.getElementById('dl-size');
  const dlShaEl = document.getElementById('dl-sha');
  const btnCopySha = document.getElementById('btn-copy-sha');

  let manifest = {
    version: '0.8.10',
    tag: 'v0.8.10',
    product: 'FM-1_8915',
    fwsc: 'firmware/sum1-latest.fwsc',
    filename: 'sum1-v0.8.10.fwsc',
    size: 616708,
    sha256: '082a8828fcaf601daa36f01527238dad229586ad7a9c303ba188d7ea8bb68630',
  };
  let customPkg = null; // { name, bytes, info }
  let midiAccess = null;
  let detectedDevice = null;
  let flashing = false;

  function fmtKiB(bytes) {
    return `${(bytes / 1024).toFixed(1)} KiB`;
  }

  function setStatus(msg, tone) {
    if (!statusEl) return;
    statusEl.textContent = msg;
    statusEl.classList.remove('ok', 'err');
    if (tone) statusEl.classList.add(tone);
  }

  function appendLog(line) {
    if (!logEl) return;
    logEl.hidden = false;
    logEl.textContent += `${line}\n`;
    logEl.scrollTop = logEl.scrollHeight;
  }

  function setProgress(pct, label) {
    if (!progWrap || !progFill || !progLabel) return;
    progWrap.hidden = false;
    const clamped = Math.max(0, Math.min(100, pct | 0));
    progFill.style.width = `${clamped}%`;
    progLabel.textContent = label || `${clamped}%`;
  }

  function refreshPackageUi() {
    if (pkgInfoEl) {
      if (customPkg) {
        pkgInfoEl.textContent = `${customPkg.name} · ${customPkg.info.product} · ${fmtKiB(customPkg.bytes.length)}`;
      } else {
        pkgInfoEl.textContent = `SUM-1 ${manifest.tag} · ${manifest.product} · ${fmtKiB(manifest.size)}`;
      }
    }
    if (btnResetPkg) btnResetPkg.hidden = !customPkg;
  }

  function applyManifestUi() {
    document.querySelectorAll('[data-site-tag]').forEach((el) => {
      el.textContent = manifest.tag;
    });
    document.querySelectorAll('[data-site-fwsc]').forEach((el) => {
      el.textContent = manifest.filename;
    });
    if (dlTagEl) dlTagEl.textContent = manifest.tag;
    if (dlBtn) {
      dlBtn.href = manifest.fwsc;
      dlBtn.download = manifest.filename;
      dlBtn.textContent = `Download ${manifest.filename}`;
    }
    if (dlSizeEl) dlSizeEl.textContent = fmtKiB(manifest.size);
    if (dlShaEl && manifest.sha256) {
      dlShaEl.textContent = `${manifest.sha256.slice(0, 8)}…${manifest.sha256.slice(-8)}`;
    }
    if (btnCopySha && manifest.sha256) {
      btnCopySha.setAttribute('data-sha', manifest.sha256);
    }
    refreshPackageUi();
  }

  if (typeof location !== 'undefined' && /^https?:/.test(location.protocol)) {
    fetch('firmware/latest.json', { cache: 'no-cache' })
      .then((r) => (r.ok ? r.json() : null))
      .then((data) => {
        if (data && data.fwsc) {
          manifest = Object.assign(manifest, data);
          applyManifestUi();
        }
      })
      .catch(() => {});
  }
  applyManifestUi();

  const webMidiSupported = Boolean(F && typeof navigator !== 'undefined' && navigator.requestMIDIAccess);
  if (!webMidiSupported) {
    if (flashUnsup) flashUnsup.hidden = false;
    if (btnDetect) btnDetect.disabled = true;
    if (btnFlash) btnFlash.disabled = true;
  }

  if (btnCopySha) {
    btnCopySha.addEventListener('click', async () => {
      const sha = btnCopySha.getAttribute('data-sha') || '';
      if (!sha) return;
      try {
        await navigator.clipboard.writeText(sha);
        const prev = btnCopySha.textContent;
        btnCopySha.textContent = 'Copied!';
        setTimeout(() => { btnCopySha.textContent = prev; }, 1400);
      } catch (_) {}
    });
  }

  if (fileInput && F) {
    fileInput.addEventListener('change', async (e) => {
      const file = e.target.files && e.target.files[0];
      if (!file) return;
      try {
        const bytes = new Uint8Array(await file.arrayBuffer());
        const info = await F.validatePackage(bytes);
        customPkg = { name: file.name, bytes, info };
        refreshPackageUi();
        setStatus(`Loaded ${file.name} (${info.product}).`, 'ok');
      } catch (err) {
        setStatus(err?.message || String(err), 'err');
      }
      e.target.value = '';
    });
  }

  if (btnResetPkg) {
    btnResetPkg.addEventListener('click', () => {
      customPkg = null;
      refreshPackageUi();
      setStatus('Using latest SUM-1 release package.', null);
    });
  }

  async function runDetect() {
    if (!F || flashing) return;
    btnDetect.disabled = true;
    btnFlash.disabled = true;
    setStatus('Requesting WebMIDI access and probing FM-1...', null);
    try {
      if (!midiAccess) {
        midiAccess = await F.requestMidiAccess();
      }
      const chosen = portSel && !portWrap.hidden ? portSel.value : '';
      const res = await F.detectDevice(midiAccess, chosen);
      if (portWrap && portSel) {
        portSel.innerHTML = '';
        res.ports.forEach((name) => {
          const opt = document.createElement('option');
          opt.value = name;
          opt.textContent = name;
          if (res.device && res.device.name === name) opt.selected = true;
          portSel.appendChild(opt);
        });
        portWrap.hidden = res.ports.length <= 1;
      }
      if (res.found) {
        detectedDevice = res.device;
        const mode = res.device.id.loader ? 'update loader (ready to finish)' : 'ready';
        setStatus(`Connected: ${res.device.id.text} on "${res.device.name}" (${mode}).`, 'ok');
        btnFlash.disabled = false;
      } else {
        detectedDevice = null;
        const portsHint = res.ports.length ? `Ports seen: ${res.ports.join(', ')}` : 'No MIDI ports found';
        setStatus(`FM-1 not detected. Plug directly via USB-C and retry. (${portsHint})`, 'err');
      }
    } catch (err) {
      detectedDevice = null;
      setStatus(err?.message || String(err), 'err');
    } finally {
      btnDetect.disabled = false;
    }
  }

  if (btnDetect) btnDetect.addEventListener('click', runDetect);
  if (portSel) portSel.addEventListener('change', runDetect);

  if (btnFlash && F) {
    btnFlash.addEventListener('click', async () => {
      if (flashing) return;
      flashing = true;
      btnDetect.disabled = true;
      btnFlash.disabled = true;
      if (logEl) logEl.textContent = '';
      setProgress(0, '0%');

      try {
        if (!midiAccess) midiAccess = await F.requestMidiAccess();

        let rawBytes;
        if (customPkg) {
          rawBytes = customPkg.bytes;
        } else {
          setStatus(`Downloading ${manifest.filename}...`, null);
          appendLog(`Fetching ${manifest.fwsc}...`);
          const resp = await fetch(manifest.fwsc, { cache: 'no-cache' });
          if (!resp.ok) throw new Error(`Failed to download ${manifest.fwsc} (HTTP ${resp.status}).`);
          rawBytes = new Uint8Array(await resp.arrayBuffer());
          if (manifest.sha256) {
            const gotSha = await F.sha256Hex(rawBytes);
            if (gotSha && gotSha !== manifest.sha256) {
              throw new Error(`SHA-256 mismatch on ${manifest.filename}; aborting flash.`);
            }
          }
        }

        const portName = (portSel && !portWrap.hidden && portSel.value) || (detectedDevice && detectedDevice.name) || '';
        const classic = Boolean(classicChk && classicChk.checked);
        const resultId = await F.installFirmware(midiAccess, rawBytes, {
          portName,
          classic,
          onLog: appendLog,
          onStep: (step, arg) => {
            if (step === 'start') {
              setStatus(`Checking package on ${arg}...`, null);
              setProgress(4, 'Check');
            } else if (step === 'loader') {
              setStatus('Switching FM-1 into update loader...', null);
              setProgress(10, 'Loader');
            } else if (step === 'write') {
              setStatus(`Writing firmware (${arg}%) — do not unplug USB-C...`, null);
              setProgress(10 + Math.round((arg * 85) / 100), `${arg}%`);
            } else if (step === 'reboot') {
              setStatus('Rebooting FM-1 and verifying identity...', null);
              setProgress(97, 'Verify');
            } else if (step === 'done') {
              setProgress(100, 'Done');
              setStatus(`Success! FM-1 rebooted as ${arg}.`, 'ok');
            }
          },
        });
        detectedDevice = { id: { text: resultId, loader: false }, name: portName };
        btnFlash.disabled = false;
      } catch (err) {
        setStatus(err?.message || String(err), 'err');
        appendLog(`ERROR: ${err?.message || err}`);
        btnFlash.disabled = !detectedDevice;
      } finally {
        flashing = false;
        btnDetect.disabled = false;
      }
    });
  }
})();
