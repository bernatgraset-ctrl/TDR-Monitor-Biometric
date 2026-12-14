const FIREBASE_HOST = "https://tdr-esp32-default-rtdb.europe-west1.firebasedatabase.app";
const INTERVAL_ACTUALITZACIO = 1000;
const MAX_PUNTS_GRAFICA = 30;

const ICONA_LLUNA = '<path d="M21 12.8A9 9 0 1 1 11.2 3 7 7 0 0 0 21 12.8z"/>';
const ICONA_SOL = '<circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M2 12h2M20 12h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4"/>';

const SALUTACIONS = [
  "Hola, {nom}",
  "Bones, {nom}",
  "Bon dia, {nom}",
  "Ei, {nom}!",
  "Què tal, {nom}?",
  "Benvingut, {nom}",
  "Com vas, {nom}",
];

function salutacioAleatoria(nom) {
  const plantilla = SALUTACIONS[Math.floor(Math.random() * SALUTACIONS.length)];
  return plantilla.replace("{nom}", nom);
}

function escaparHTML(text) {
  return String(text == null ? '' : text)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

const elFC = document.getElementById('valor-fc');
const elSpO2 = document.getElementById('valor-spo2');
const elMissatgeFC = document.getElementById('missatge-fc');
const elMissatgeSpO2 = document.getElementById('missatge-spo2');
const elBarraProgres = document.getElementById('barra-progres');
const elInfoConnexio = document.getElementById('info-connexio');
const elMitjanaFC = document.getElementById('mitjana-fc');
const elMitjanaSpO2 = document.getElementById('mitjana-spo2');
const btnIniciarMesura = document.getElementById('btn-iniciar-mesura');
const titolSalutacio = document.getElementById('titol-salutacio');
const mascotaSalut = document.getElementById('mascota-salut');
const mascotaText = document.getElementById('mascota-text');
const elQualitatSenyal = document.getElementById('qualitat-senyal');
const elTempsSessio = document.getElementById('temps-sessio');
const elGraficaBuida = document.getElementById('grafica-buida');
const elGraficaWrapper = document.querySelector('.grafica-wrapper');

let mesuraActiva = false;
let intervalActual = null;
let intervalGrafica = null;
let intervalTemporitzador = null;
let lecturesSessio = [];
let iniciSessio = null;
let metricaGrafica = 'fc';
let registresGrafica = [];

const pantallaOnboarding = document.getElementById('pantalla-onboarding');
const appContenidor = document.getElementById('app');

function iniciarApp(perfil) {
  pantallaOnboarding.classList.add('oculta');
  appContenidor.classList.remove('oculta');
  titolSalutacio.textContent = perfil.nom ? salutacioAleatoria(perfil.nom) : 'Monitor Biomètric';
  document.getElementById('input-nom').value = perfil.nom || '';
  document.getElementById('input-edat').value = perfil.edat || '';
}

function mostrarOnboarding() {
  pantallaOnboarding.classList.remove('oculta');
  appContenidor.classList.add('oculta');
  document.getElementById('onboarding-nom').value = '';
  document.getElementById('onboarding-edat').value = '';
}

const perfilExistent = JSON.parse(localStorage.getItem('perfil') || 'null');
if (perfilExistent) {
  iniciarApp(perfilExistent);
} else {
  mostrarOnboarding();
}

document.getElementById('btn-onboarding-continuar').addEventListener('click', () => {
  const nom = document.getElementById('onboarding-nom').value.trim();
  const edat = document.getElementById('onboarding-edat').value;
  if (!nom) { document.getElementById('onboarding-nom').focus(); return; }
  const perfil = { nom, edat };
  localStorage.setItem('perfil', JSON.stringify(perfil));
  iniciarApp(perfil);
});

document.getElementById('btn-canviar-perfil').addEventListener('click', () => {
  if (confirm('Vols esborrar el perfil actual i tornar a començar?')) {
    localStorage.removeItem('perfil');
    mostrarOnboarding();
  }
});

const btnTema = document.getElementById('btn-tema');
const iconaTema = document.getElementById('icona-tema');

function aplicarTema(tema) {
  document.body.setAttribute('data-theme', tema);
  iconaTema.innerHTML = tema === 'fosc' ? ICONA_SOL : ICONA_LLUNA;
  localStorage.setItem('tema', tema);
}
aplicarTema(localStorage.getItem('tema') || 'clar');

btnTema.addEventListener('click', () => {
  const actual = document.body.getAttribute('data-theme');
  aplicarTema(actual === 'fosc' ? 'clar' : 'fosc');
});

document.querySelectorAll('.nav-boto').forEach(boto => {
  boto.addEventListener('click', () => {
    document.querySelectorAll('.vista').forEach(v => v.classList.remove('vista-activa'));
    document.querySelectorAll('.nav-boto').forEach(b => b.classList.remove('nav-actiu'));
    document.getElementById(boto.dataset.vista).classList.add('vista-activa');
    boto.classList.add('nav-actiu');
    window.scrollTo(0, 0);
    if (boto.dataset.vista === 'vista-historial') carregarFitxes();
  });
});

btnIniciarMesura.addEventListener('click', () => {
  mesuraActiva = !mesuraActiva;
  if (mesuraActiva) {
    lecturesSessio = [];
    iniciSessio = new Date();
    elMitjanaFC.textContent = '--';
    elMitjanaSpO2.textContent = '--';
    btnIniciarMesura.textContent = 'Atura la sessió';
    btnIniciarMesura.classList.add('actiu');
    mascotaSalut.classList.add('mascota-visible');
    mascotaText.textContent = 'Posa el dit amb suavitat';
    mascotaSalut.dataset.estat = 'espera';
    actualitzarTemporitzador();
    intervalTemporitzador = setInterval(actualitzarTemporitzador, 1000);
    actualitzarValorActual();
    actualitzarGraficaIMitjanes();
    intervalActual = setInterval(actualitzarValorActual, INTERVAL_ACTUALITZACIO);
    intervalGrafica = setInterval(actualitzarGraficaIMitjanes, INTERVAL_ACTUALITZACIO * 3);
  } else {
    btnIniciarMesura.textContent = 'Comença una sessió';
    btnIniciarMesura.classList.remove('actiu');
    mascotaSalut.classList.remove('mascota-visible');
    clearInterval(intervalActual);
    clearInterval(intervalGrafica);
    clearInterval(intervalTemporitzador);
    actualitzarAnimacioCor(0, false);
    guardarSessio();
    elTempsSessio.textContent = iniciSessio ? `Sessió guardada · ${formatarDurada(Math.round((new Date() - iniciSessio) / 1000))}` : '';
  }
});

function formatarDurada(segons) {
  const minuts = Math.floor(segons / 60);
  const restaSegons = segons % 60;
  return `${String(minuts).padStart(2, '0')}:${String(restaSegons).padStart(2, '0')}`;
}

function actualitzarTemporitzador() {
  if (!iniciSessio) return;
  elTempsSessio.textContent = `Sessió en curs · ${formatarDurada(Math.round((new Date() - iniciSessio) / 1000))}`;
}

function actualitzarQualitatSenyal(text, classe) {
  elQualitatSenyal.textContent = text;
  elQualitatSenyal.className = `etiqueta-qualitat ${classe}`;
}

function rangFCPerEdat(edat) {
  const anys = Number(edat);
  if (!Number.isFinite(anys) || anys <= 0) return { min: 60, max: 100 };
  if (anys < 1) return { min: 100, max: 160 };
  if (anys < 3) return { min: 80, max: 130 };
  if (anys < 5) return { min: 80, max: 120 };
  if (anys < 8) return { min: 75, max: 115 };
  if (anys < 12) return { min: 70, max: 110 };
  return { min: 60, max: 100 };
}

function missatgeFC(fc) {
  if (fc === 0) return { text: '', classe: '' };
  const perfil = JSON.parse(localStorage.getItem('perfil') || '{}');
  const rang = rangFCPerEdat(perfil.edat);
  const interval = `${rang.min}–${rang.max} bpm`;
  if (fc < rang.min) return { text: `Per sota del rang normal (${interval})`, classe: 'alerta' };
  if (fc > rang.max) return { text: `Per sobre del rang normal (${interval})`, classe: 'alerta' };
  return { text: `Dins del rang normal (${interval})`, classe: 'bo' };
}

function missatgeSpO2(spo2) {
  if (spo2 === 0) return { text: '', classe: '' };
  if (spo2 < 90) return { text: 'Saturació baixa, possible hipoxèmia', classe: 'perill' };
  if (spo2 < 95) return { text: 'Lleugerament baixa', classe: 'alerta' };
  return { text: 'Saturació normal', classe: 'bo' };
}

function actualitzarAnimacioCor(fc, actiu) {
  if (actiu && fc > 0) {
    elFC.style.animationDuration = (60 / fc) + 's';
    elFC.style.animationPlayState = 'running';
  } else {
    elFC.style.animationPlayState = 'paused';
  }
}

let progresInterval = null;
let progresValor = 0;

function gestionarBarraProgres(estat) {
  if (estat === 'SENSE_DIT') {
    clearInterval(progresInterval); progresInterval = null; progresValor = 0;
    elBarraProgres.style.width = '0%';
    mascotaText.textContent = 'Posa el dit amb suavitat';
    mascotaSalut.dataset.estat = 'espera';
    actualitzarQualitatSenyal('Esperant el sensor', 'espera');
  } else if (estat === 'LLEGINT') {
    mascotaText.textContent = 'Estic mesurant...';
    mascotaSalut.dataset.estat = 'llegint';
    actualitzarQualitatSenyal('Estabilitzant el senyal', 'llegint');
    if (!progresInterval) {
      progresInterval = setInterval(() => {
        progresValor = Math.min(progresValor + 8, 90);
        elBarraProgres.style.width = progresValor + '%';
      }, 300);
    }
  } else if (estat === 'OK') {
    clearInterval(progresInterval); progresInterval = null; progresValor = 100;
    elBarraProgres.style.width = '100%';
    mascotaText.textContent = 'Perfecte, ja tinc les dades!';
    mascotaSalut.dataset.estat = 'estable';
    actualitzarQualitatSenyal('Senyal estable', 'estable');
  }
}

function animarValor(element, valor) {
  const text = Number.isFinite(valor) ? valor : '--';
  if (element.textContent === String(text)) return;
  element.textContent = text;
  element.classList.remove('animar');
  void element.offsetWidth;
  element.classList.add('animar');
}

async function actualitzarValorActual() {
  try {
    const resposta = await fetch(`${FIREBASE_HOST}/actual.json`);
    const dades = await resposta.json();
    if (!dades) return;
    const fc = dades.fc == null ? 0 : Number(dades.fc);
    const spo2 = dades.spo2 == null ? 0 : Number(dades.spo2);
    animarValor(elFC, fc);
    animarValor(elSpO2, spo2);
    gestionarBarraProgres(dades.estat);
    actualitzarAnimacioCor(fc, dades.estat === 'OK');
    const mFC = missatgeFC(fc);
    elMissatgeFC.textContent = mFC.text;
    elMissatgeFC.className = 'missatge-estat ' + mFC.classe;
    const mSpO2 = missatgeSpO2(spo2);
    elMissatgeSpO2.textContent = mSpO2.text;
    elMissatgeSpO2.className = 'missatge-estat ' + mSpO2.classe;
    if (mesuraActiva && dades.estat === 'OK' && Number.isFinite(fc) && Number.isFinite(spo2)) {
      afegirValorASessio(dades);
      elInfoConnexio.textContent = dades.xarxa ? `Connectat via ${dades.xarxa}` : 'Connectat';
    }
  } catch (error) {
    elInfoConnexio.textContent = 'Sense connexió amb Firebase';
    actualitzarQualitatSenyal('Sense connexió', 'error');
  }
}

function afegirValorASessio(dades) {
  const fc = Number(dades.fc);
  const spo2 = Number(dades.spo2);
  if (!Number.isFinite(fc) || !Number.isFinite(spo2)) return;

  const ara = new Date();
  lecturesSessio.push({
    fc,
    spo2,
    hora: ara.toLocaleTimeString('ca-ES', { hour: '2-digit', minute: '2-digit', second: '2-digit' }),
    segons: Math.round((ara - iniciSessio) / 1000)
  });
  actualitzarMitjanesSessio();
}

function calcularMitjanes(lectures) {
  return {
    fc: Math.round(lectures.reduce((total, lectura) => total + lectura.fc, 0) / lectures.length),
    spo2: Math.round(lectures.reduce((total, lectura) => total + lectura.spo2, 0) / lectures.length)
  };
}

function actualitzarMitjanesSessio() {
  const mitjanes = calcularMitjanes(lecturesSessio);
  elMitjanaFC.textContent = mitjanes.fc + ' bpm';
  elMitjanaSpO2.textContent = mitjanes.spo2 + ' %';
}

const grafica = new Chart(document.getElementById('grafica-historial'), {
  type: 'line',
  data: {
    labels: [],
    datasets: [
      { label: 'Freqüència cardíaca', data: [], borderColor: '#625de5', backgroundColor: 'rgba(98,93,229,0.13)', fill: true, tension: 0.35, borderWidth: 3, pointRadius: 0, pointHoverRadius: 5 }
    ]
  },
  options: {
    responsive: true, maintainAspectRatio: false,
    interaction: { mode: 'index', intersect: false },
    plugins: {
      legend: { display: false },
      tooltip: { displayColors: false, padding: 10, callbacks: { label: context => `${context.parsed.y} ${metricaGrafica === 'fc' ? 'bpm' : '%'}` } }
    },
    scales: {
      y: { type: 'linear', suggestedMin: 40, suggestedMax: 160, ticks: { font: { size: 10 }, maxTicksLimit: 5, callback: value => `${value}${metricaGrafica === 'fc' ? '' : '%'}` }, grid: { color: 'rgba(110, 120, 145, .12)' } },
      x: { ticks: { font: { size: 9 }, maxTicksLimit: 5 }, grid: { display: false } }
    }
  }
});

function pintarGrafica() {
  const esFC = metricaGrafica === 'fc';
  const configuracio = esFC
    ? { etiqueta: 'Freqüència cardíaca', color: '#625de5', fons: 'rgba(98,93,229,0.13)', min: 40, max: 160, descripcio: 'Freqüència cardíaca (bpm)' }
    : { etiqueta: 'Saturació d’oxigen', color: '#119f8e', fons: 'rgba(17,159,142,0.13)', min: 85, max: 100, descripcio: 'Saturació d’oxigen (%)' };

  document.getElementById('grafica-descripcio').textContent = configuracio.descripcio;
  if (registresGrafica.length === 0) {
    elGraficaBuida.classList.remove('oculta');
    elGraficaWrapper.classList.add('oculta');
    return;
  }

  grafica.data.labels = registresGrafica.map((_, index) => `Lectura ${index + 1}`);
  grafica.data.datasets[0].label = configuracio.etiqueta;
  grafica.data.datasets[0].data = registresGrafica.map(registre => registre[metricaGrafica]);
  grafica.data.datasets[0].borderColor = configuracio.color;
  grafica.data.datasets[0].backgroundColor = configuracio.fons;
  grafica.options.scales.y.suggestedMin = configuracio.min;
  grafica.options.scales.y.suggestedMax = configuracio.max;
  elGraficaBuida.classList.add('oculta');
  elGraficaWrapper.classList.remove('oculta');
  grafica.update();
}

document.querySelectorAll('.selector-grafica-boto').forEach(boto => {
  boto.addEventListener('click', () => {
    metricaGrafica = boto.dataset.metrica;
    document.querySelectorAll('.selector-grafica-boto').forEach(element => element.classList.remove('actiu'));
    boto.classList.add('actiu');
    pintarGrafica();
  });
});

async function actualitzarGraficaIMitjanes() {
  try {
    const url = `${FIREBASE_HOST}/historial.json?orderBy="$key"&limitToLast=${MAX_PUNTS_GRAFICA}`;
    const resposta = await fetch(url);
    const dades = await resposta.json();
    if (!dades) return;
    registresGrafica = Object.values(dades);
    pintarGrafica();
  } catch (error) {
    console.error('Error carregant historial:', error);
  }
}

document.getElementById('btn-guardar-perfil').addEventListener('click', () => {
  const nom = document.getElementById('input-nom').value.trim();
  const edat = document.getElementById('input-edat').value;
  const perfil = { nom, edat };
  localStorage.setItem('perfil', JSON.stringify(perfil));
  titolSalutacio.textContent = nom ? salutacioAleatoria(nom) : 'Monitor Biomètric';
});

function guardarSessio() {
  if (lecturesSessio.length === 0) {
    elInfoConnexio.textContent = 'No hi ha valors estables per guardar';
    return;
  }
  const perfil = JSON.parse(localStorage.getItem('perfil') || '{}');
  const fitxes = JSON.parse(localStorage.getItem('fitxes') || '[]');
  const finalSessio = new Date();
  const mitjanes = calcularMitjanes(lecturesSessio);
  fitxes.unshift({
    id: Date.now(),
    nom: perfil.nom || 'Sense nom',
    edat: perfil.edat || '--',
    fc: mitjanes.fc,
    spo2: mitjanes.spo2,
    data: iniciSessio.toLocaleDateString('ca-ES'),
    hora: iniciSessio.toLocaleTimeString('ca-ES', { hour: '2-digit', minute: '2-digit', second: '2-digit' }),
    durada: Math.max(1, Math.round((finalSessio - iniciSessio) / 1000)),
    lectures: [...lecturesSessio]
  });
  localStorage.setItem('fitxes', JSON.stringify(fitxes));
  elInfoConnexio.textContent = 'Lectura guardada automàticament al perfil';
}

function carregarFitxes() {
  const fitxes = JSON.parse(localStorage.getItem('fitxes') || '[]');
  const contenidor = document.getElementById('llista-fitxes');
  carregarUltimaFitxa(fitxes);
  if (fitxes.length === 0) {
    contenidor.innerHTML = '<p class="text-buit">Encara no has guardat cap lectura.</p>';
    return;
  }
  contenidor.innerHTML = fitxes.map((f, i) => `
    <div class="fitxa">
      <div class="fitxa-info">
        <h3>${escaparHTML(f.nom)} (${escaparHTML(f.edat)} anys)</h3>
        <p>${f.data} · ${f.hora}</p>
      </div>
      <div class="fitxa-dades">
        <div class="fc">${f.fc} bpm</div>
        <div class="spo2">${f.spo2} %</div>
      </div>
      <div class="fitxa-accions">
        <button class="fitxa-veure" onclick="obrirDetallFitxa(${i})" ${f.lectures ? '' : 'disabled'}>Veure dades</button>
        <button class="fitxa-esborrar" onclick="esborrarFitxa(${i})" aria-label="Esborrar lectura">
          <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
            <path d="M4 7h16M9 7V4h6v3M6 7l1 13h10l1-13"/>
          </svg>
        </button>
      </div>
    </div>
  `).join('');
}

function carregarUltimaFitxa(fitxes) {
  const contenidor = document.getElementById('ultima-fitxa');
  const ultima = fitxes[0];
  if (!ultima) {
    contenidor.classList.add('oculta');
    return;
  }
  contenidor.innerHTML = `
    <span class="ultima-fitxa-etiqueta">DARRERA LECTURA</span>
    <div class="ultima-fitxa-contingut">
      <div><strong>${ultima.fc} bpm</strong><span>Freqüència mitjana</span></div>
      <div><strong>${ultima.spo2} %</strong><span>Oxigen mitjà</span></div>
      <p>${ultima.data} · ${ultima.hora}${ultima.durada ? ` · ${ultima.durada} s` : ''}</p>
    </div>`;
  contenidor.classList.remove('oculta');
}

function esborrarFitxa(index) {
  const fitxes = JSON.parse(localStorage.getItem('fitxes') || '[]');
  fitxes.splice(index, 1);
  localStorage.setItem('fitxes', JSON.stringify(fitxes));
  carregarFitxes();
}

function obrirDetallFitxa(index) {
  const fitxa = JSON.parse(localStorage.getItem('fitxes') || '[]')[index];
  if (!fitxa || !fitxa.lectures) return;
  const detall = document.getElementById('detall-lectura');
  document.getElementById('detall-titol').textContent = 'Detall de la lectura';
  document.getElementById('detall-subtitol').textContent = `${fitxa.data} · ${fitxa.hora}`;
  document.getElementById('detall-resum').innerHTML = `<span>Mitjana FC <strong>${fitxa.fc} bpm</strong></span><span>Mitjana SpO2 <strong>${fitxa.spo2} %</strong></span><span>Durada <strong>${fitxa.durada} s</strong></span>`;
  document.getElementById('detall-valors').innerHTML = fitxa.lectures.map(lectura => `
    <tr><td>${lectura.hora}</td><td>${lectura.segons} s</td><td>${lectura.fc} bpm</td><td>${lectura.spo2} %</td></tr>
  `).join('');
  pintarGraficaDetall(fitxa);
  detall.classList.remove('oculta');
}

let graficaDetall = null;

function pintarGraficaDetall(fitxa) {
  if (graficaDetall) { graficaDetall.destroy(); graficaDetall = null; }
  const lectures = fitxa.lectures || [];
  if (lectures.length === 0) return;
  graficaDetall = new Chart(document.getElementById('grafica-detall'), {
    type: 'line',
    data: {
      labels: lectures.map(lectura => `${lectura.segons}s`),
      datasets: [
        { label: 'FC (bpm)', data: lectures.map(lectura => lectura.fc), borderColor: '#625de5', backgroundColor: 'rgba(98,93,229,0.10)', fill: true, tension: .35, borderWidth: 2, pointRadius: 0, pointHoverRadius: 4 },
        { label: 'SpO2 (%)', data: lectures.map(lectura => lectura.spo2), borderColor: '#119f8e', backgroundColor: 'rgba(17,159,142,0.08)', fill: true, tension: .35, borderWidth: 2, pointRadius: 0, pointHoverRadius: 4 }
      ]
    },
    options: {
      responsive: true, maintainAspectRatio: false,
      interaction: { mode: 'index', intersect: false },
      plugins: {
        legend: { labels: { boxWidth: 12, font: { size: 10 } } },
        tooltip: { displayColors: true, callbacks: { label: context => `${context.dataset.label}: ${context.parsed.y}` } }
      },
      scales: {
        y: { ticks: { font: { size: 10 }, maxTicksLimit: 5 }, grid: { color: 'rgba(110, 120, 145, .12)' } },
        x: { ticks: { font: { size: 9 }, maxTicksLimit: 6 }, grid: { display: false } }
      }
    }
  });
}

document.getElementById('btn-tancar-detall').addEventListener('click', () => {
  document.getElementById('detall-lectura').classList.add('oculta');
  if (graficaDetall) { graficaDetall.destroy(); graficaDetall = null; }
});

/* ---------- EXPORTACIÓ CSV ---------- */
const elExportNota = document.getElementById('export-nota');

function escaparCSV(valor) {
  const text = String(valor == null ? '' : valor);
  return /[";\n]/.test(text) ? `"${text.replace(/"/g, '""')}"` : text;
}

function baixarFitxer(nom, contingut) {
  const blob = new Blob(['\uFEFF' + contingut], { type: 'text/csv;charset=utf-8;' });
  const url = URL.createObjectURL(blob);
  const enllaç = document.createElement('a');
  enllaç.href = url;
  enllaç.download = nom;
  document.body.appendChild(enllaç);
  enllaç.click();
  document.body.removeChild(enllaç);
  URL.revokeObjectURL(url);
}

function notificarExport(missatge, tipus) {
  elExportNota.textContent = missatge;
  elExportNota.className = 'export-nota ' + (tipus || '');
}

function exportarResumCSV() {
  const fitxes = JSON.parse(localStorage.getItem('fitxes') || '[]');
  if (fitxes.length === 0) { notificarExport('No hi ha cap lectura guardada per exportar.', 'error'); return; }
  const capcalera = ['Data', 'Hora', 'Nom', 'Edat', 'Durada (s)', 'Mitjana FC (bpm)', 'Mitjana SpO2 (%)'];
  const files = fitxes.map(f => [
    f.data, f.hora, f.nom, f.edat, f.durada, f.fc, f.spo2
  ].map(escaparCSV).join(';'));
  baixarFitxer('resum-sessions.csv', [capcalera.map(escaparCSV).join(';'), ...files].join('\n'));
  notificarExport(`${fitxes.length} sessions exportades.`, 'ok');
}

function exportarDetallCSV() {
  const fitxes = JSON.parse(localStorage.getItem('fitxes') || '[]');
  const lectures = fitxes.flatMap(f =>
    (f.lectures || []).map(lectura => ({
      data: f.data, horaInici: f.hora, nom: f.nom, edat: f.edat, durada: f.durada,
      horaLectura: lectura.hora, segons: lectura.segons, fc: lectura.fc, spo2: lectura.spo2
    }))
  );
  if (lectures.length === 0) { notificarExport('No hi ha lectures detallades per exportar.', 'error'); return; }
  const capcalera = ['Data', 'Hora inici', 'Nom', 'Edat', 'Durada (s)', 'Hora lectura', 'Segons (s)', 'FC (bpm)', 'SpO2 (%)'];
  const files = lectures.map(lectura => [
    lectura.data, lectura.horaInici, lectura.nom, lectura.edat, lectura.durada,
    lectura.horaLectura, lectura.segons, lectura.fc, lectura.spo2
  ].map(escaparCSV).join(';'));
  baixarFitxer('lectures-detall.csv', [capcalera.map(escaparCSV).join(';'), ...files].join('\n'));
  notificarExport(`${lectures.length} lectures exportades.`, 'ok');
}

document.getElementById('btn-exportar-resum').addEventListener('click', exportarResumCSV);
document.getElementById('btn-exportar-detall').addEventListener('click', exportarDetallCSV);
