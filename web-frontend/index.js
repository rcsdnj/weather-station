const WIND_UNIT_STORAGE_KEY = "station.windUnit";
const POLL_INTERVAL_MS = 1000;
const FETCH_TIMEOUT_MS = 5000;

let windUnit = loadWindUnit();
let lastReading = null;
let lastReadingAt = null;
let renderedStats = null;

const GROUPS = {
  exterior: { icon: "🌤️" },
  interior: { icon: "🏠" }
};

// Display details per metric, in display order. Names are in i18n.js. The wind unit
// follows the user's choice. `interval_s` is how often the sensor posts: a reading
// counts as current until the next one is due.
const METRICS = {
  wind: { group: "exterior", unit: null, icon: "🌬️", interval_s: 1 },
  temperature: { group: "exterior", unit: "°C", icon: "🌡️", interval_s: 10 },
  humidity: { group: "exterior", unit: "%", icon: "💧", interval_s: 10 },
  pressure: { group: "exterior", unit: "hPa", icon: "⏲️", interval_s: 10 },
  indoor_temperature: { group: "interior", unit: "°C", icon: "🌡️", interval_s: 10 },
  indoor_humidity: { group: "interior", unit: "%", icon: "💧", interval_s: 10 }
};

// config.js picks the metrics and the layout; without it, everything is shown, grouped.
const SITE_CONFIG = typeof SITE === "undefined" ? {} : SITE;
const metricsOrder = Object.keys(METRICS).filter(m => !SITE_CONFIG.metrics || SITE_CONFIG.metrics.includes(m));
const usedGroups = Object.keys(GROUPS).filter(g => metricsOrder.some(m => METRICS[m].group === g));
const showGroups = (SITE_CONFIG.groups ?? true) && usedGroups.length > 1;

function siteHas(metricName) {
  return metricsOrder.includes(metricName);
}

// The page polls every second, so even a 1 s sensor can look a few seconds old.
const MIN_CURRENT_S = 4;

function isCurrent(metricName, age) {
  return age <= Math.max(METRICS[metricName]?.interval_s ?? 0, MIN_CURRENT_S);
}

// Heading placed before the first metric of each group, in stats and charts.
function groupHeading(group, tag = "h3") {
  return `<${tag} class="section-group-title section-group-${group}"><span aria-hidden="true">${GROUPS[group].icon}</span> ${t(`group.${group}`)}</${tag}>`;
}
const windowsOrder = ["3h", "6h", "12h", "24h"];

// --- Page structure ------------------------------------------------------------

function cardHtml(metricName) {
  const metric = METRICS[metricName];
  const wind = metricName === "wind";
  const unit = wind
    ? '<span class="metric-unit" id="wind-unit">km/h</span>'
    : `<span class="metric-unit">${metric.unit}</span>`;
  const extra = wind
    ? `<div class="metric-extra unit-toggle" role="radiogroup" aria-label="${t("wind.unit")}">
              <label><input type="radio" name="wind-unit" value="kmh" checked><span>km/h</span></label>
              <label><input type="radio" name="wind-unit" value="ms"><span>m/s</span></label>
            </div>`
    : '<p class="metric-extra">&nbsp;</p>';
  return `
          <div class="metric-card" data-metric="${metricName}">
            <div class="metric-top">
              <div class="metric-icon" aria-hidden="true">${metric.icon}</div>
              <div class="metric-label">${getMetricTitle(metricName)}</div>
            </div>
            <div class="metric-value-row">
              <span class="metric-value">--</span>
              ${unit}
            </div>
            ${extra}
            <p class="metric-age">&nbsp;</p>
          </div>`;
}

function buildPage() {
  if (SITE_CONFIG.title) {
    document.title = SITE_CONFIG.title;
  }
  if (SITE_CONFIG.heading) {
    document.querySelector(".page-header h1").textContent = SITE_CONFIG.heading;
  }

  const container = document.getElementById("groups");
  if (!showGroups) {
    container.classList.add("groups-single");
    container.innerHTML = `<div class="current-grid">${metricsOrder.map(cardHtml).join("")}</div>`;
    return;
  }
  container.innerHTML = usedGroups.map(group => `
      <section class="group group-${group}" aria-labelledby="group-${group}">
        <header class="group-header">
          <span class="group-icon" aria-hidden="true">${GROUPS[group].icon}</span>
          <div>
            <h2 id="group-${group}">${t(`group.${group}`)}</h2>
            <p>${t(`group.${group}.subtitle`)}</p>
          </div>
        </header>
        <div class="current-grid">${metricsOrder.filter(m => METRICS[m].group === group).map(cardHtml).join("")}
        </div>
      </section>`).join("");
}

buildPage();

// The wind card's unit label, when this site shows wind.
function showWindUnit() {
  const label = document.getElementById("wind-unit");
  if (label) {
    label.innerText = getWindUnitLabel();
  }
}

function loadWindUnit() {
  try {
    const saved = localStorage.getItem(WIND_UNIT_STORAGE_KEY);
    return saved === "ms" || saved === "kmh" ? saved : "kmh";
  } catch (e) {
    return "kmh";
  }
}

function saveWindUnit() {
  try {
    localStorage.setItem(WIND_UNIT_STORAGE_KEY, windUnit);
  } catch (e) {
    // Without storage the choice simply lasts until the page reloads.
  }
}

document.querySelectorAll('input[name="wind-unit"]').forEach(el => {
  el.checked = el.value === windUnit;
  el.addEventListener("change", e => {
    windUnit = e.target.value;
    saveWindUnit();
    showWindUnit();
    if (lastReading) {
      renderValues(lastReading);
    }
    document.dispatchEvent(new Event("windunitchange"));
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
  return windUnit === "kmh" ? num * 3.6 : num;
}

function getWindUnitLabel() {
  return windUnit === "kmh" ? "km/h" : "m/s";
}

function formatMetricValue(metricName, value) {
  if (metricName === "wind") {
    const converted = convertWindValue(value);
    return converted !== null ? converted.toFixed(1) : "--";
  }
  return formatNumber(value, 1);
}

function getMetricLabel(metricName) {
  return t(`metric.${metricName}.label`);
}

function getMetricTitle(metricName) {
  return t(`metric.${metricName}.title`);
}

function getMetricUnit(metricName) {
  return metricName === "wind" ? getWindUnitLabel() : METRICS[metricName]?.unit ?? "";
}

function getMetricIcon(metricName) {
  return METRICS[metricName]?.icon ?? "•";
}

function getWindowLabel(windowKey) {
  return t("stats.lastHours", { window: windowKey });
}

function renderStatsCards(data) {
  const container = document.getElementById("stats-cards");
  let html = "";

  let currentGroup = null;

  metricsOrder.forEach(metricName => {
    const metric = data[metricName];
    if (!metric || !metric.stats) {
      return;
    }

    const stats = metric.stats;
    if (showGroups && METRICS[metricName].group !== currentGroup) {
      currentGroup = METRICS[metricName].group;
      html += groupHeading(currentGroup);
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
                <th>${t("stats.window")}</th>
                <th>${t("value.max")}</th>
                <th>${t("value.avg")}</th>
                <th>${t("value.min")}</th>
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
          <td><span class="stat-pill stat-pill-avg">${formatMetricValue(metricName, windowStats.avg)}</span></td>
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
        <h3>${t("stats.empty")}</h3>
      </div>
    </div>
  `;

  // Compare the rendered text, not the raw numbers: averages shift in their far
  // decimals on every reading, but the one decimal shown rarely changes.
  if (html !== renderedStats) {
    renderedStats = html;
    container.innerHTML = html;
  }
}

// --- Extra line under each value: derived readings ---------------------------

// Pressure changes smaller than this over 3 h are within normal daily wobble.
const STABLE_TREND_HPA = 0.5;

// Current value of a metric, or null if missing or expired.
function currentValue(data, metricName) {
  const metric = data[metricName];
  const value = parseFloat(metric?.value);
  return metric && !metric.expired && Number.isFinite(value) ? value : null;
}

// Apparent temperature (Steadman, as used by the Australian Bureau of Meteorology):
// humidity makes it feel warmer, wind makes it feel colder. Wind in m/s.
function feelsLike(temp, humidity, windMs) {
  const vapor = (humidity / 100) * 6.105 * Math.exp((17.27 * temp) / (237.7 + temp));
  return temp + 0.33 * vapor - 0.7 * windMs - 4.0;
}

// Dew point (Magnus formula): the temperature at which the air would condense.
function dewPoint(temp, humidity) {
  if (humidity <= 0) {
    return null;
  }
  const gamma = Math.log(humidity / 100) + (17.62 * temp) / (243.12 + temp);
  return (243.12 * gamma) / (17.62 - gamma);
}

// "+1.8", "−0.4" (true minus sign) or "0.0".
function withSign(value) {
  const text = Math.abs(value).toFixed(1);
  if (text === "0.0") {
    return text;
  }
  return `${value > 0 ? "+" : "−"}${text}`;
}

function extraHtml(label, value) {
  return `<span class="extra-label">${label}</span> <strong>${value}</strong>`;
}

function dewPointHtml(data, tempMetric, humMetric) {
  const temp = currentValue(data, tempMetric);
  const humidity = currentValue(data, humMetric);
  const point = temp === null || humidity === null ? null : dewPoint(temp, humidity);
  return extraHtml(t("extra.dewPoint"), point === null ? "--" : `${point.toFixed(1)} °C`);
}

function extraLineHtml(metricName, data) {
  switch (metricName) {
    case "temperature": {
      if (!siteHas("wind")) {
        return null;  // feels-like needs the wind
      }
      const temp = currentValue(data, "temperature");
      const humidity = currentValue(data, "humidity");
      const wind = currentValue(data, "wind");
      const ok = temp !== null && humidity !== null && wind !== null;
      return extraHtml(t("extra.feelsLike"), ok ? `${feelsLike(temp, humidity, wind).toFixed(1)} °C` : "--");
    }
    case "humidity":
      return dewPointHtml(data, "temperature", "humidity");
    case "indoor_humidity":
      return dewPointHtml(data, "indoor_temperature", "indoor_humidity");
    case "pressure": {
      const trend = data.pressure?.expired ? null : data.pressure?.trend_3h;
      if (trend === null || trend === undefined) {
        return extraHtml(t("extra.trend"), "--");
      }
      if (Math.abs(trend) < STABLE_TREND_HPA) {
        return extraHtml(t("extra.trend"), `→ ${t("extra.trend.stable")}`);
      }
      return extraHtml(t("extra.trend"), `${trend > 0 ? "↗" : "↘"} ${withSign(trend)} hPa`);
    }
    case "indoor_temperature": {
      if (!siteHas("temperature")) {
        return null;
      }
      const indoor = currentValue(data, "indoor_temperature");
      const outdoor = currentValue(data, "temperature");
      const ok = indoor !== null && outdoor !== null;
      return extraHtml(t("extra.difference"), ok ? `${withSign(indoor - outdoor)} °C` : "--");
    }
    default:
      return null;
  }
}

function renderExtras(data) {
  metricsOrder.forEach(metricName => {
    const element = document.querySelector(`.metric-card[data-metric="${metricName}"] p.metric-extra`);
    const html = element && extraLineHtml(metricName, data);
    // Only touch the DOM when the text changes, like the stats cards.
    if (html && element.innerHTML !== html) {
      element.innerHTML = html;
    }
  });
}

// -----------------------------------------------------------------------------

function formatAge(seconds) {
  if (seconds < 60) {
    return `${Math.floor(seconds)} s`;
  }
  if (seconds < 3600) {
    return `${Math.floor(seconds / 60)} min`;
  }
  if (seconds < 86400) {
    return `${Math.floor(seconds / 3600)} h`;
  }
  return `${Math.floor(seconds / 86400)} d`;
}

function setBadge(state, text) {
  const badge = document.getElementById("status-badge");
  const className = `weather-badge weather-badge-${state}`;
  if (badge.className !== className) {
    badge.className = className;
  }
  // Only touch the text when it changes, so screen readers announce real changes.
  if (badge.textContent !== text) {
    badge.textContent = text;
  }
}

function setCard(metricName, stale, text) {
  const card = document.querySelector(`.metric-card[data-metric="${metricName}"]`);
  card.classList.toggle("is-stale", stale);
  card.querySelector(".metric-age").textContent = text;
}

function renderState(data) {
  const expired = metricsOrder.filter(metricName => data[metricName]?.expired);

  metricsOrder.forEach(metricName => {
    const metric = data[metricName];
    const age = metric?.age_s;

    if (age === null || age === undefined) {
      setCard(metricName, true, t("age.none"));
    } else if (metric.expired) {
      setCard(metricName, true, t("age.expired", { age: formatAge(age) }));
    } else {
      setCard(metricName, false, isCurrent(metricName, age) ? t("age.now") : t("age.updated", { age: formatAge(age) }));
    }
  });

  if (expired.length === 0) {
    setBadge("ok", `● ${t("badge.online")}`);
  } else if (expired.length === metricsOrder.length) {
    setBadge("offline", `✕ ${t("badge.offline")}`);
  } else {
    setBadge("partial", `⚠ ${t("badge.partial", { metrics: expired.map(getMetricLabel).join(", ") })}`);
  }
}

function showDisconnected() {
  setBadge("disconnected", `✕ ${t("badge.disconnected")}`);

  if (!lastReading) {
    metricsOrder.forEach(metricName => setCard(metricName, true, t("age.disconnected")));
    document.getElementById("stats-cards").innerHTML = `
      <div class="stats-card">
        <div class="stats-card-header">
          <h3>${t("stats.error")}</h3>
        </div>
      </div>
    `;
    return;
  }

  // Keep the last readings on screen, marked as stale, and keep their age counting.
  const elapsed = (performance.now() - lastReadingAt) / 1000;
  metricsOrder.forEach(metricName => {
    const age = lastReading[metricName]?.age_s;
    const text = age === null || age === undefined
      ? t("age.disconnected")
      : t("age.disconnectedSince", { age: formatAge(age + elapsed) });
    setCard(metricName, true, text);
  });
}

function updateReadings(data) {
  lastReading = data;
  lastReadingAt = performance.now();
  renderValues(data);
  renderState(data);
}

function renderValues(data) {
  metricsOrder.forEach(metricName => {
    const card = document.querySelector(`.metric-card[data-metric="${metricName}"]`);
    card.querySelector(".metric-value").innerText = formatMetricValue(metricName, data[metricName]?.value);
  });
  showWindUnit();

  renderExtras(data);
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
    .then(updateReadings)
    .catch(e => {
      console.log("Status request failed: " + e);
      showDisconnected();
    })
    // Waiting for each response means slow requests can't pile up.
    .finally(() => setTimeout(fetchData, POLL_INTERVAL_MS));
}

showWindUnit();
fetchData();