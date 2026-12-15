const UNIDADE_STORAGE_KEY = "estacao.unidadeVento";
const POLL_INTERVAL_MS = 1000;
const FETCH_TIMEOUT_MS = 5000;

let unidade = carregarUnidade();
let ultimaLeitura = null;
let ultimaLeituraEm = null;
let statsRenderizadas = null;

const GROUPS = {
  exterior: { title: "Exterior", icon: "🌤️" },
  interior: { title: "Interior", icon: "🏠" }
};

// Display details per metric, in display order. `label` is the short name used in
// the status badge and the history table. The wind unit follows the user's choice.
// `intervalo_s` is how often the sensor posts: a reading counts as "agora" until
// the next one is due.
const METRICS = {
  vento: { grupo: "exterior", label: "Vento", title: "Velocidade do vento", unit: null, icon: "🌬️", intervalo_s: 1 },
  temperatura: { grupo: "exterior", label: "Temperatura", title: "Temperatura", unit: "°C", icon: "🌡️", intervalo_s: 10 },
  humidade: { grupo: "exterior", label: "Humidade", title: "Humidade", unit: "%", icon: "💧", intervalo_s: 10 },
  pressao: { grupo: "exterior", label: "Pressão", title: "Pressão atmosférica", unit: "hPa", icon: "⏲️", intervalo_s: 10 },
  temperatura_interna: { grupo: "interior", label: "Temp. interior", title: "Temperatura", unit: "°C", icon: "🌡️", intervalo_s: 10 },
  humidade_interna: { grupo: "interior", label: "Humid. interior", title: "Humidade", unit: "%", icon: "💧", intervalo_s: 10 }
};
const metricsOrder = Object.keys(METRICS);

// The page polls every second, so even a 1 s sensor can look a few seconds old.
const AGORA_MINIMO_S = 4;

function atualizadoAgora(metricName, idade) {
  return idade <= Math.max(METRICS[metricName]?.intervalo_s ?? 0, AGORA_MINIMO_S);
}

// Heading placed before the first metric of each group, in stats and charts.
function groupHeading(grupo, tag = "h3") {
  const group = GROUPS[grupo];
  return `<${tag} class="section-group-title section-group-${grupo}"><span aria-hidden="true">${group.icon}</span> ${group.title}</${tag}>`;
}
const windowsOrder = ["3h", "6h", "12h", "24h"];

function carregarUnidade() {
  try {
    const salva = localStorage.getItem(UNIDADE_STORAGE_KEY);
    return salva === "ms" || salva === "kmh" ? salva : "kmh";
  } catch (e) {
    return "kmh";
  }
}

function salvarUnidade() {
  try {
    localStorage.setItem(UNIDADE_STORAGE_KEY, unidade);
  } catch (e) {
    // Without storage the choice simply lasts until the page reloads.
  }
}

document.querySelectorAll('input[name="unidade"]').forEach(el => {
  el.checked = el.value === unidade;
  el.addEventListener("change", e => {
    unidade = e.target.value;
    salvarUnidade();
    document.getElementById("unidade").innerText = getWindUnitLabel();
    if (ultimaLeitura) {
      renderizarValores(ultimaLeitura);
    }
    document.dispatchEvent(new Event("unidadechange"));
  });
});

function formatNumber(value, decimals = 1) {
  const num = parseFloat(value);
  return Number.isFinite(num) ? num.toFixed(decimals) : "--";
}

function convertWindValue(value) {
  const num = parseFloat(value);
  if (!Number.isFinite(num)) {
    return null;
  }
  return unidade === "kmh" ? num * 3.6 : num;
}

function getWindUnitLabel() {
  return unidade === "kmh" ? "km/h" : "m/s";
}

function formatMetricValue(metricName, value) {
  if (metricName === "vento") {
    const converted = convertWindValue(value);
    return converted !== null ? converted.toFixed(1) : "--";
  }
  return formatNumber(value, 1);
}

function getMetricLabel(metricName) {
  return METRICS[metricName]?.label ?? metricName;
}

function getMetricTitle(metricName) {
  return METRICS[metricName]?.title ?? metricName;
}

function getMetricUnit(metricName) {
  return metricName === "vento" ? getWindUnitLabel() : METRICS[metricName]?.unit ?? "";
}

function getMetricIcon(metricName) {
  return METRICS[metricName]?.icon ?? "•";
}

function getWindowLabel(windowKey) {
  switch (windowKey) {
    case "3h":
      return "Últimas 3h";
    case "6h":
      return "Últimas 6h";
    case "12h":
      return "Últimas 12h";
    case "24h":
      return "Últimas 24h";
    default:
      return windowKey;
  }
}

function renderStatsCards(data) {
  const container = document.getElementById("stats-cards");
  let html = "";

  let grupoAtual = null;

  metricsOrder.forEach(metricName => {
    const metric = data[metricName];
    if (!metric || !metric.estatisticas) {
      return;
    }

    const stats = metric.estatisticas;
    if (METRICS[metricName].grupo !== grupoAtual) {
      grupoAtual = METRICS[metricName].grupo;
      html += groupHeading(grupoAtual);
    }

    html += `
      <article class="stats-card" data-metric="${metricName}">
        <div class="stats-card-header">
          <div class="stats-card-title-wrap">
            <span class="stats-icon" aria-hidden="true">${getMetricIcon(metricName)}</span>
            <h3>${getMetricTitle(metricName)}</h3>
          </div>
          <span class="stats-unit">${getMetricUnit(metricName)}</span>
        </div>

        <div class="stats-table-wrapper">
          <table class="stats-table">
            <thead>
              <tr>
                <th>Janela</th>
                <th>Máx</th>
                <th>Média</th>
                <th>Mín</th>
              </tr>
            </thead>
            <tbody>
    `;

    windowsOrder.forEach(windowKey => {
      const windowStats = stats[windowKey] || {};

      html += `
        <tr>
          <td class="window-cell">${getWindowLabel(windowKey)}</td>
          <td><span class="stat-pill stat-pill-max">${formatMetricValue(metricName, windowStats.max)}</span></td>
          <td><span class="stat-pill stat-pill-avg">${formatMetricValue(metricName, windowStats.media)}</span></td>
          <td><span class="stat-pill stat-pill-min">${formatMetricValue(metricName, windowStats.min)}</span></td>
        </tr>
      `;
    });

    html += `
            </tbody>
          </table>
        </div>
      </article>
    `;
  });

  html = html || `
    <div class="stats-card">
      <div class="stats-card-header">
        <h3>Sem dados disponíveis</h3>
      </div>
    </div>
  `;

  // Compare the rendered text, not the raw numbers: averages shift in their far
  // decimals on every reading, but the one decimal shown rarely changes.
  if (html !== statsRenderizadas) {
    statsRenderizadas = html;
    container.innerHTML = html;
  }
}

// --- Extra line under each value: derived readings ---------------------------

// Pressure changes smaller than this over 3 h are within normal daily wobble.
const TENDENCIA_ESTAVEL_HPA = 0.5;

// Current value of a metric, or null if missing or expired.
function valorAtual(data, metricName) {
  const metric = data[metricName];
  const value = parseFloat(metric?.valor);
  return metric && !metric.expirado && Number.isFinite(value) ? value : null;
}

// Apparent temperature (Steadman, as used by the Australian Bureau of Meteorology):
// humidity makes it feel warmer, wind makes it feel colder. Wind in m/s.
function sensacaoTermica(temp, umid, ventoMs) {
  const vapor = (umid / 100) * 6.105 * Math.exp((17.27 * temp) / (237.7 + temp));
  return temp + 0.33 * vapor - 0.7 * ventoMs - 4.0;
}

// Dew point (Magnus formula): the temperature at which the air would condense.
function pontoOrvalho(temp, umid) {
  if (umid <= 0) {
    return null;
  }
  const gamma = Math.log(umid / 100) + (17.62 * temp) / (243.12 + temp);
  return (243.12 * gamma) / (17.62 - gamma);
}

// "+1.8", "−0.4" (true minus sign) or "0.0".
function comSinal(value) {
  const text = Math.abs(value).toFixed(1);
  if (text === "0.0") {
    return text;
  }
  return `${value > 0 ? "+" : "−"}${text}`;
}

function extraHtml(label, value) {
  return `<span class="extra-label">${label}</span> <strong>${value}</strong>`;
}

function textoOrvalho(data, tempMetric, humMetric) {
  const temp = valorAtual(data, tempMetric);
  const umid = valorAtual(data, humMetric);
  const orvalho = temp === null || umid === null ? null : pontoOrvalho(temp, umid);
  return extraHtml("Ponto de orvalho", orvalho === null ? "--" : `${orvalho.toFixed(1)} °C`);
}

function textoExtra(metricName, data) {
  switch (metricName) {
    case "temperatura": {
      const temp = valorAtual(data, "temperatura");
      const umid = valorAtual(data, "humidade");
      const vento = valorAtual(data, "vento");
      const ok = temp !== null && umid !== null && vento !== null;
      return extraHtml("Sensação térmica", ok ? `${sensacaoTermica(temp, umid, vento).toFixed(1)} °C` : "--");
    }
    case "humidade":
      return textoOrvalho(data, "temperatura", "humidade");
    case "humidade_interna":
      return textoOrvalho(data, "temperatura_interna", "humidade_interna");
    case "pressao": {
      const tendencia = data.pressao?.expirado ? null : data.pressao?.tendencia_3h;
      if (tendencia === null || tendencia === undefined) {
        return extraHtml("Tendência 3 h", "--");
      }
      if (Math.abs(tendencia) < TENDENCIA_ESTAVEL_HPA) {
        return extraHtml("Tendência 3 h", "→ estável");
      }
      return extraHtml("Tendência 3 h", `${tendencia > 0 ? "↗" : "↘"} ${comSinal(tendencia)} hPa`);
    }
    case "temperatura_interna": {
      const interior = valorAtual(data, "temperatura_interna");
      const exterior = valorAtual(data, "temperatura");
      const ok = interior !== null && exterior !== null;
      return extraHtml("Diferença do exterior", ok ? `${comSinal(interior - exterior)} °C` : "--");
    }
    default:
      return null;
  }
}

function renderizarExtras(data) {
  metricsOrder.forEach(metricName => {
    const element = document.querySelector(`.metric-card[data-metric="${metricName}"] p.metric-extra`);
    const html = element && textoExtra(metricName, data);
    // Only touch the DOM when the text changes, like the stats cards.
    if (html && element.innerHTML !== html) {
      element.innerHTML = html;
    }
  });
}

// -----------------------------------------------------------------------------

function formatarIdade(segundos) {
  if (segundos < 60) {
    return `${Math.floor(segundos)} s`;
  }
  if (segundos < 3600) {
    return `${Math.floor(segundos / 60)} min`;
  }
  if (segundos < 86400) {
    return `${Math.floor(segundos / 3600)} h`;
  }
  return `${Math.floor(segundos / 86400)} d`;
}

function setBadge(estado, texto) {
  const badge = document.getElementById("status-badge");
  const className = `weather-badge weather-badge-${estado}`;
  if (badge.className !== className) {
    badge.className = className;
  }
  // Only touch the text when it changes, so screen readers announce real changes.
  if (badge.textContent !== texto) {
    badge.textContent = texto;
  }
}

function setCartao(metricName, stale, texto) {
  const card = document.querySelector(`.metric-card[data-metric="${metricName}"]`);
  card.classList.toggle("is-stale", stale);
  card.querySelector(".metric-age").textContent = texto;
}

function renderizarEstado(data) {
  const expirados = metricsOrder.filter(metricName => data[metricName]?.expirado);

  metricsOrder.forEach(metricName => {
    const metric = data[metricName];
    const idade = metric?.idade_s;

    if (idade === null || idade === undefined) {
      setCartao(metricName, true, "Sem dados");
    } else if (metric.expirado) {
      setCartao(metricName, true, `Sem leituras há ${formatarIdade(idade)}`);
    } else {
      setCartao(metricName, false, atualizadoAgora(metricName, idade) ? "Atualizado agora" : `Atualizado há ${formatarIdade(idade)}`);
    }
  });

  if (expirados.length === 0) {
    setBadge("ok", "● Estação online");
  } else if (expirados.length === metricsOrder.length) {
    setBadge("offline", "✕ Estação offline");
  } else {
    setBadge("parcial", `⚠ Sem dados: ${expirados.map(getMetricLabel).join(", ")}`);
  }
}

function mostrarSemConexao() {
  setBadge("sem-conexao", "✕ Sem conexão com o servidor");

  if (!ultimaLeitura) {
    metricsOrder.forEach(metricName => setCartao(metricName, true, "Sem conexão"));
    document.getElementById("stats-cards").innerHTML = `
      <div class="stats-card">
        <div class="stats-card-header">
          <h3>Erro ao carregar dados</h3>
        </div>
      </div>
    `;
    return;
  }

  // Keep the last readings on screen, marked as stale, and keep their age counting.
  const decorridos = (performance.now() - ultimaLeituraEm) / 1000;
  metricsOrder.forEach(metricName => {
    const idade = ultimaLeitura[metricName]?.idade_s;
    const texto = idade === null || idade === undefined
      ? "Sem conexão"
      : `Sem conexão · última leitura há ${formatarIdade(idade + decorridos)}`;
    setCartao(metricName, true, texto);
  });
}

function atualizarValores(data) {
  ultimaLeitura = data;
  ultimaLeituraEm = performance.now();
  renderizarValores(data);
  renderizarEstado(data);
}

function renderizarValores(data) {
  metricsOrder.forEach(metricName => {
    const card = document.querySelector(`.metric-card[data-metric="${metricName}"]`);
    card.querySelector(".metric-value").innerText = formatMetricValue(metricName, data[metricName]?.valor);
  });
  document.getElementById("unidade").innerText = getWindUnitLabel();

  renderizarExtras(data);
  renderStatsCards(data);
}

function fetchData() {
  fetch("/api/status", { signal: AbortSignal.timeout(FETCH_TIMEOUT_MS) })
    .then(resp => {
      if (!resp.ok) {
        throw new Error(`HTTP ${resp.status}`);
      }
      return resp.json();
    })
    .then(atualizarValores)
    .catch(e => {
      console.log("erro: " + e);
      mostrarSemConexao();
    })
    // Waiting for each response means slow requests can't pile up.
    .finally(() => setTimeout(fetchData, POLL_INTERVAL_MS));
}

document.getElementById("unidade").innerText = getWindUnitLabel();
fetchData();