(() => {
  const SIZES = {
    QVGA: { w: 320, h: 240 },
    VGA:  { w: 640, h: 480 },
    SVGA: { w: 800, h: 592 }
  };

  let currentConfig = { callsign: "BALLON", locator: "JN18EU", imgSize: "QVGA" };
  let sourceImage = null;
  let currentBlob = null;
  let lastRxVersion = -1;

  // Navigation onglets
  document.querySelectorAll(".tab").forEach(btn => {
    btn.addEventListener("click", () => {
      document.querySelectorAll(".tab").forEach(b => b.classList.remove("active"));
      document.querySelectorAll(".panel").forEach(p => p.classList.remove("active"));
      btn.classList.add("active");
      document.getElementById("tab-" + btn.dataset.tab).classList.add("active");
    });
  });

  // Chargement configuration
  async function loadConfig() {
    try {
      const res = await fetch("/api/config");
      const c = await res.json();
      currentConfig = c;
      document.getElementById("hdr-info").textContent =
        `${c.callsign} (${c.locator}) • ${c.freqMhz.toFixed(3)} MHz • SF${c.sf} BW${c.bwKhz} • IP ${c.ip}`;

      document.getElementById("tx-size").value = c.imgSize || "QVGA";
      Object.keys(c).forEach(k => {
        if (k === "httpPostEnabled") {
          const r = document.getElementById("cfg-httpPost-" + (c[k] ? "1" : "0"));
          if (r) r.checked = true;
          return;
        }
        const el = document.getElementById("cfg-" + k);
        if (el) el.value = (k === "bwKhz") ? String(Number(c[k])) : c[k];
      });
      if (sourceImage) renderPreview();
    } catch (e) {
      document.getElementById("hdr-info").textContent = "Erreur connexion TTGO";
    }
  }

  // Sauvegarde configuration
  document.getElementById("cfg-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    const statusEl = document.getElementById("cfg-status");
    statusEl.textContent = "Enregistrement...";
    const fd = new URLSearchParams(new FormData(e.target));
    try {
      const res = await fetch("/api/config", { method: "POST", body: fd });
      const data = await res.json();
      statusEl.textContent = data.ok ? "Configuration enregistrée !" : "Erreur sauvegarde";
      await loadConfig();
    } catch (err) {
      statusEl.textContent = "Erreur réseau (si le Wi-Fi a changé, reconnectez-vous).";
    }
  });

  // Sélection photo (Caméra ou Galerie)
  function handleFileInput(e) {
    const file = e.target.files[0];
    if (!file) return;
    const reader = new FileReader();
    reader.onload = (ev) => {
      const img = new Image();
      img.onload = () => {
        sourceImage = img;
        renderPreview();
      };
      img.src = ev.target.result;
    };
    reader.readAsDataURL(file);
  }
  document.getElementById("cam-input").addEventListener("change", handleFileInput);
  document.getElementById("gal-input").addEventListener("change", handleFileInput);

  document.getElementById("tx-size").addEventListener("change", renderPreview);
  document.getElementById("tx-overlay").addEventListener("change", renderPreview);
  document.getElementById("tx-jpeg-q").addEventListener("input", () => {
    document.getElementById("tx-q-val").textContent = document.getElementById("tx-jpeg-q").value;
    renderPreview();
  });

  // Redimensionnement + incrustation Callsign/Locator sur Canvas
  function renderPreview() {
    if (!sourceImage) return;
    const sizeKey = document.getElementById("tx-size").value;
    const dim = SIZES[sizeKey] || SIZES.QVGA;
    const canvas = document.getElementById("preview-canvas");
    canvas.width = dim.w;
    canvas.height = dim.h;
    const ctx = canvas.getContext("2d");

    // Recadrage centré (cover) pour préserver les proportions
    const srcRatio = sourceImage.width / sourceImage.height;
    const dstRatio = dim.w / dim.h;
    let sx = 0, sy = 0, sw = sourceImage.width, sh = sourceImage.height;
    if (srcRatio > dstRatio) {
      sw = sourceImage.height * dstRatio;
      sx = (sourceImage.width - sw) / 2;
    } else {
      sh = sourceImage.width / dstRatio;
      sy = (sourceImage.height - sh) / 2;
    }
    ctx.drawImage(sourceImage, sx, sy, sw, sh, 0, 0, dim.w, dim.h);

    if (document.getElementById("tx-overlay").checked) {
      const barH = Math.max(20, Math.round(dim.h * 0.085));
      ctx.fillStyle = "rgba(0, 0, 0, 0.65)";
      ctx.fillRect(0, dim.h - barH, dim.w, barH);
      ctx.fillStyle = "#ffffff";
      const fontSize = Math.max(11, Math.round(barH * 0.58));
      ctx.font = `bold ${fontSize}px monospace`;
      ctx.textBaseline = "middle";
      const txt = `${currentConfig.callsign || "BALLON"}  ${currentConfig.locator || ""}  ${dim.w}x${dim.h}`;
      ctx.fillText(txt, 8, dim.h - barH / 2);
    }

    const q = parseInt(document.getElementById("tx-jpeg-q").value, 10) / 100;
    canvas.toBlob((blob) => {
      currentBlob = blob;
      const kb = (blob.size / 1024).toFixed(1);
      const estPkts = Math.ceil(blob.size / 235);
      document.getElementById("tx-meta").textContent =
        `Résolution : ${dim.w}×${dim.h} | Taille : ${kb} Ko (~${estPkts} paquets LoRa)`;
      document.getElementById("btn-send").disabled = false;
    }, "image/jpeg", q);
  }

  // Envoi vers l'ESP32
  document.getElementById("btn-send").addEventListener("click", async () => {
    if (!currentBlob) return;
    const btn = document.getElementById("btn-send");
    const status = document.getElementById("tx-status");
    const wrap = document.getElementById("tx-progress-wrap");
    btn.disabled = true;
    wrap.classList.remove("hidden");
    status.textContent = "Envoi du JPEG vers le TTGO et encodage SSDV...";

    const fd = new FormData();
    fd.append("image", currentBlob, "tx.jpg");

    try {
      const res = await fetch("/api/tx", { method: "POST", body: fd });
      const data = await res.json();
      if (data.ok) {
        status.textContent = `Emission LoRa démarrée (${data.packets} paquets)...`;
      } else {
        status.textContent = "Erreur : " + (data.error || "inconnue");
        btn.disabled = false;
      }
    } catch (err) {
      status.textContent = "Erreur réseau lors de l'upload.";
      btn.disabled = false;
    }
  });

  // Réinitialiser RX
  document.getElementById("btn-reset-rx").addEventListener("click", async () => {
    await fetch("/api/rx/reset", { method: "POST" });
    lastRxVersion = -1;
    document.getElementById("rx-img").style.display = "none";
    document.getElementById("rx-placeholder").style.display = "block";
    document.getElementById("btn-save-rx").classList.add("disabled");
  });

  // Polling temps réel TX / RX (500 ms)
  async function pollStatus() {
    try {
      const res = await fetch("/api/status");
      const s = await res.json();

      // Mise à jour TX
      const bar = document.getElementById("tx-progress-bar");
      const txStatus = document.getElementById("tx-status");
      const btnSend = document.getElementById("btn-send");
      if (s.txActive) {
        const pct = s.txTotal > 0 ? Math.round((s.txSent / s.txTotal) * 100) : 0;
        bar.style.width = pct + "%";
        txStatus.textContent = `Emission LoRa : paquet ${s.txSent} / ${s.txTotal} (${pct}%)`;
        btnSend.disabled = true;
      } else if (s.txTotal > 0 && s.txSent === s.txTotal) {
        bar.style.width = "100%";
        if (txStatus.textContent.startsWith("Emission")) {
          txStatus.textContent = `Emission terminée (${s.txTotal} paquets envoyés).`;
        }
        if (currentBlob) btnSend.disabled = false;
      }

      // Mise à jour RX temps réel
      document.getElementById("rx-call").textContent = s.rxCallsign || "—";
      document.getElementById("rx-imgid").textContent = s.rxHasImage ? s.rxImageId : "—";
      document.getElementById("rx-dim").textContent = s.rxWidth ? `${s.rxWidth}×${s.rxHeight}` : "—";
      document.getElementById("rx-pkts").textContent = s.rxHasImage ? `${s.rxCount} (max #${s.rxHighest})` : "0";
      document.getElementById("rx-rssi").textContent = s.rxHasImage ? `${s.rxRssi} dBm` : "—";
      document.getElementById("rx-snr").textContent = s.rxHasImage ? `${s.rxSnr} dB` : "—";

      const badge = document.getElementById("rx-badge");
      if (s.rxComplete) {
        badge.textContent = "Image complète";
        badge.className = "badge done";
      } else if (s.rxHasImage) {
        badge.textContent = "Réception...";
        badge.className = "badge rx";
      } else {
        badge.textContent = "En écoute";
        badge.className = "badge";
      }

      const missEl = document.getElementById("rx-missing");
      if (s.missing && s.missing.length > 0) {
        missEl.textContent = `Blocs manquants (${s.missing.length}) : ${s.missing.join(", ")}`;
      } else {
        missEl.textContent = "Blocs manquants : aucun";
      }

      if (s.rxHasImage && s.rxVersion !== lastRxVersion) {
        lastRxVersion = s.rxVersion;
        const img = document.getElementById("rx-img");
        img.src = "/api/rx/image.jpg?v=" + s.rxVersion;
        img.style.display = "block";
        document.getElementById("rx-placeholder").style.display = "none";
        document.getElementById("btn-save-rx").classList.remove("disabled");
      }
    } catch (_) {}
  }

  loadConfig();
  setInterval(pollStatus, 500);
})();
