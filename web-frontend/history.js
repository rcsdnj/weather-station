// History panel. Uses t() from i18n.js, and helpers and `metricsOrder` from index.js.
(function () {
  const REFRESH_INTERVAL_MS = 60000;
  const FETCH_TIMEOUT_MS = 15000;
  const CHART_HEIGHT = 200;

  const FONT = "12px Arial, Helvetica, sans-serif";
  const AXIS_TEXT = cssVar("--muted");
  const GRID = cssVar("--border");

  const timeFormat = new Intl.DateTimeFormat(LANGUAGE, { hour: "2-digit", minute: "2-digit", hour12: false });
  const dayFormat = new Intl.DateTimeFormat(LANGUAGE, { day: "2-digit", month: "2-digit" });
  const monthFormat = new Intl.DateTimeFormat(LANGUAGE, { month: "short" });
  const dateFormat = new Intl.DateTimeFormat(LANGUAGE, { day: "2-digit", month: "2-digit", year: "numeric" });

  const charts = {};
  let period = document.querySelector('input[name="period"]:checked').value;
  let historyData = null;
  let lastRequest = 0;

  const container = document.getElementById("history-charts");
  const note = document.getElementById("history-note");
  const tableDetails = document.getElementById("history-table-details");
  const tableWrapper = document.getElementById("history-table-wrapper");

  function cssVar(name) {
    return getComputedStyle(document.documentElement).getPropertyValue(name).trim();
  }

  function hexToRgba(hex, alpha) {
    const value = parseInt(hex.slice(1), 16);
    return `rgba(${(value >> 16) & 255}, ${(value >> 8) & 255}, ${value & 255}, ${alpha})`;
  }

  function figureFor(metricName) {
    return container.querySelector(`.history-chart[data-metric="${metricName}"]`);
  }

  function chartValue(metricName, value) {
    if (value === null || value === undefined) {
      return null;
    }
    return metricName === "wind" ? convertWindValue(value) : value;
  }

  function formatTick(timestamp, spanSeconds, tickStep) {
    const date = new Date(timestamp * 1000);
    if (spanSeconds > 90 * 86400) {
      // Compact "dez/25": the locale's own format ("dez. de 25") is too wide for the axis.
      return `${monthFormat.format(date).replace(".", "")}/${String(date.getFullYear()).slice(2)}`;
    }
    if (tickStep >= 86400) {
      return dayFormat.format(date);
    }
    return timeFormat.format(date);
  }

  function formatMoment(timestamp) {
    const date = new Date(timestamp * 1000);
    if (historyData && historyData.interval_s >= 86400) {
      return dateFormat.format(date);
    }
    return `${dayFormat.format(date)} ${timeFormat.format(date)}`;
  }

  function buildYRange(metricName) {
    return (u, min, max) => {
      if (min === null || max === null) {
        return [0, 1];
      }
      const [low, high] = uPlot.rangeNum(min, max, 0.1, true);
      if (metricName === "wind") {
        return [0, Math.max(high, 1)];
      }
      if (metricName === "humidity" || metricName === "indoor_humidity") {
        return [Math.max(low, 0), Math.min(high, 100)];
      }
      return [low, high];
    };
  }

  function buildTooltipPlugin(metricName, plotElement) {
    const tooltip = document.createElement("div");
    tooltip.className = "history-tooltip";
    tooltip.hidden = true;
    plotElement.appendChild(tooltip);

    function addRow(label, value, withKey) {
      const row = document.createElement("div");
      row.className = "history-tooltip-row";

      const key = document.createElement("span");
      key.className = withKey ? "history-key" : "history-key history-key-none";
      row.appendChild(key);

      const strong = document.createElement("strong");
      strong.textContent = value;
      row.appendChild(strong);

      const name = document.createElement("span");
      name.textContent = label;
      row.appendChild(name);

      tooltip.appendChild(row);
    }

    return {
      hooks: {
        setCursor: u => {
          const { left, idx } = u.cursor;
          if (left === null || left < 0 || idx === null || idx === undefined) {
            tooltip.hidden = true;
            return;
          }

          tooltip.replaceChildren();
          const heading = document.createElement("div");
          heading.className = "history-tooltip-time";
          heading.textContent = formatMoment(u.data[0][idx]);
          tooltip.appendChild(heading);

          const unit = getMetricUnit(metricName);
          const format = value => (value === null || value === undefined ? "--" : `${value.toFixed(1)} ${unit}`);

          if (u.data[1][idx] === null || u.data[1][idx] === undefined) {
            const empty = document.createElement("div");
            empty.textContent = t("age.none");
            tooltip.appendChild(empty);
          } else {
            addRow(t("value.max"), format(u.data[3][idx]), false);
            addRow(t("value.avg"), format(u.data[1][idx]), true);
            addRow(t("value.min"), format(u.data[2][idx]), false);
          }

          tooltip.hidden = false;

          // Stay inside the plot: flip to the pointer's left when near the right edge.
          const over = u.over;
          const x = over.offsetLeft + left;
          const width = tooltip.offsetWidth;
          const flip = x + width + 16 > plotElement.clientWidth;
          tooltip.style.left = `${Math.max(0, flip ? x - width - 12 : x + 12)}px`;
          tooltip.style.top = `${over.offsetTop + 8}px`;
        }
      }
    };
  }

  function createFigure(metricName, index) {
    if (showGroups && (index === 0 || METRICS[metricsOrder[index - 1]].group !== METRICS[metricName].group)) {
      container.insertAdjacentHTML("beforeend", groupHeading(METRICS[metricName].group));
    }
    const figure = document.createElement("figure");
    figure.className = "history-chart";
    figure.dataset.metric = metricName;
    figure.innerHTML = `
      <figcaption><span class="history-key" aria-hidden="true"></span><span>${getMetricTitle(metricName)} (<span class="history-unit"></span>)</span></figcaption>
      <div class="history-plot"><p class="history-empty" hidden>${t("history.empty")}</p></div>
    `;
    container.appendChild(figure);
  }

  function createChart(metricName) {
    const figure = figureFor(metricName);
    // Each metric's colour is set in index.css, keyed by data-metric.
    const color = getComputedStyle(figure).getPropertyValue("--accent").trim();
    const plotElement = figure.querySelector(".history-plot");
    const axis = {
      stroke: AXIS_TEXT,
      font: FONT,
      grid: { stroke: GRID, width: 1 },
      ticks: { show: false }
    };

    return new uPlot(
      {
        width: Math.max(plotElement.clientWidth, 100),
        height: CHART_HEIGHT,
        // Right padding leaves room for a tick label centred near the edge.
        padding: [8, 20, 0, 0],
        legend: { show: false },
        cursor: {
          y: false,
          sync: { key: "history" },
          drag: { x: false, y: false, setScale: false },
          points: { size: 8, width: 2, stroke: "#ffffff" }
        },
        scales: {
          x: { time: true },
          y: { range: buildYRange(metricName) }
        },
        axes: [
          {
            ...axis,
            size: 32,
            space: 72,
            values: (u, splits, axisIdx, foundSpace, foundIncr) => {
              const span = u.scales.x.max - u.scales.x.min;
              return splits.map(split => formatTick(split, span, foundIncr));
            }
          },
          {
            ...axis,
            // No thousands separator: in Portuguese "1.013" would read as a decimal.
            size: 48,
            values: (u, splits) => splits.map(split => split.toLocaleString(LANGUAGE, { maximumFractionDigits: 1, useGrouping: false }))
          }
        ],
        series: [
          {},
          { label: t("value.avg"), stroke: color, width: 2, spanGaps: false, points: { show: false } },
          { label: t("value.min"), stroke: "transparent", width: 0, spanGaps: false, points: { show: false } },
          { label: t("value.max"), stroke: "transparent", width: 0, spanGaps: false, points: { show: false } }
        ],
        bands: [{ series: [3, 2], fill: hexToRgba(color, 0.1) }],
        plugins: [buildTooltipPlugin(metricName, plotElement)]
      },
      [[], [], [], []],
      plotElement
    );
  }

  function renderCharts() {
    metricsOrder.forEach(metricName => {
      const figure = figureFor(metricName);
      figure.querySelector(".history-unit").textContent = getMetricUnit(metricName);

      if (!historyData) {
        return;
      }

      const values = historyData.series[metricName];
      const averages = values.avg.map(value => chartValue(metricName, value));
      charts[metricName].setData([
        historyData.t,
        averages,
        values.min.map(value => chartValue(metricName, value)),
        values.max.map(value => chartValue(metricName, value))
      ]);

      const empty = averages.every(value => value === null);
      figure.querySelector(".history-empty").hidden = !empty;
    });
  }

  function renderTable() {
    if (!tableDetails.open || !historyData) {
      return;
    }

    const groups = metricsOrder
      .map(m => `<th colspan="3" scope="colgroup">${getMetricLabel(m)} (${getMetricUnit(m)})</th>`)
      .join("");
    const columns = metricsOrder.map(() => `<th>${t("value.avg")}</th><th>${t("value.min")}</th><th>${t("value.max")}</th>`).join("");

    const rows = [];
    for (let i = historyData.t.length - 1; i >= 0; i--) {
      if (metricsOrder.every(m => historyData.series[m].avg[i] === null)) {
        continue;
      }
      const cells = metricsOrder
        .map(m => {
          const values = historyData.series[m];
          return [values.avg[i], values.min[i], values.max[i]]
            .map(value => `<td>${formatMetricValue(m, value)}</td>`)
            .join("");
        })
        .join("");
      rows.push(`<tr><th scope="row">${formatMoment(historyData.t[i])}</th>${cells}</tr>`);
    }

    tableWrapper.innerHTML = rows.length === 0
      ? `<p>${t("history.empty")}</p>`
      : `<table class="history-table">
          <thead>
            <tr><th rowspan="2" scope="col">${t("history.moment")}</th>${groups}</tr>
            <tr>${columns}</tr>
          </thead>
          <tbody>${rows.join("")}</tbody>
        </table>`;
  }

  function fetchHistory() {
    const request = ++lastRequest;
    container.classList.add("is-loading");

    fetch(`/api/history?period=${encodeURIComponent(period)}`, { signal: AbortSignal.timeout(FETCH_TIMEOUT_MS) })
      .then(resp => {
        if (!resp.ok) {
          throw new Error(`HTTP ${resp.status}`);
        }
        return resp.json();
      })
      .then(data => {
        // A newer request (the user switched period) supersedes this response.
        if (request !== lastRequest) {
          return;
        }
        historyData = data;
        note.hidden = true;
        renderCharts();
        renderTable();
      })
      .catch(e => {
        console.log("History request failed: " + e);
        if (request === lastRequest) {
          note.hidden = false;
        }
      })
      .finally(() => {
        if (request === lastRequest) {
          container.classList.remove("is-loading");
        }
      });
  }

  metricsOrder.forEach(createFigure);
  metricsOrder.forEach(metricName => {
    charts[metricName] = createChart(metricName);
  });

  new ResizeObserver(() => {
    metricsOrder.forEach(metricName => {
      const plotElement = figureFor(metricName).querySelector(".history-plot");
      const width = plotElement.clientWidth;
      if (width > 0 && charts[metricName].width !== width) {
        charts[metricName].setSize({ width, height: CHART_HEIGHT });
      }
    });
  }).observe(container);

  document.querySelectorAll('input[name="period"]').forEach(el => {
    el.addEventListener("change", e => {
      period = e.target.value;
      fetchHistory();
    });
  });

  document.addEventListener("windunitchange", () => {
    renderCharts();
    renderTable();
  });

  tableDetails.addEventListener("toggle", renderTable);

  renderCharts();
  fetchHistory();
  setInterval(fetchHistory, REFRESH_INTERVAL_MS);
})();
