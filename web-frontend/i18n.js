// Every text the dashboard shows. The rest of the code uses keys, never the text.
// To add a language, add its block to MESSAGES and change LANGUAGE.
const LANGUAGE = "pt";

const MESSAGES = {
  pt: {
    "page.title": "Estação Meteorológica - rcsdnj",
    "page.heading": "Estação Meteorológica",
    "page.subtitle": "Leituras atuais e resumo das últimas horas",

    "group.exterior": "Exterior",
    "group.exterior.subtitle": "Estação meteorológica",
    "group.interior": "Interior",
    "group.interior.subtitle": "Dentro de casa",

    // `title` heads the cards and charts; `label` is the short name used in the
    // status badge and the history table.
    "metric.wind.title": "Velocidade do vento",
    "metric.wind.label": "Vento",
    "metric.temperature.title": "Temperatura",
    "metric.temperature.label": "Temperatura",
    "metric.humidity.title": "Humidade",
    "metric.humidity.label": "Humidade",
    "metric.pressure.title": "Pressão atmosférica",
    "metric.pressure.label": "Pressão",
    "metric.indoor_temperature.title": "Temperatura",
    "metric.indoor_temperature.label": "Temp. interior",
    "metric.indoor_humidity.title": "Humidade",
    "metric.indoor_humidity.label": "Humid. interior",

    "wind.unit": "Unidade do vento",

    "extra.feelsLike": "Sensação térmica",
    "extra.dewPoint": "Ponto de orvalho",
    "extra.trend": "Tendência 3 h",
    "extra.trend.stable": "estável",
    "extra.difference": "Diferença do exterior",

    "age.none": "Sem dados",
    "age.now": "Atualizado agora",
    "age.updated": "Atualizado há {age}",
    "age.expired": "Sem leituras há {age}",
    "age.disconnected": "Sem conexão",
    "age.disconnectedSince": "Sem conexão · última leitura há {age}",

    "badge.checking": "Verificando…",
    "badge.online": "Estação online",
    "badge.offline": "Estação offline",
    "badge.partial": "Sem dados: {metrics}",
    "badge.disconnected": "Sem conexão com o servidor",

    "stats.heading": "Resumo meteorológico",
    "stats.subtitle": "Máximos, médias e mínimos por janela de tempo",
    "stats.loading": "Carregando...",
    "stats.empty": "Sem dados disponíveis",
    "stats.error": "Erro ao carregar dados",
    "stats.window": "Janela",
    "stats.lastHours": "Últimas {window}",

    "value.max": "Máx",
    "value.avg": "Média",
    "value.min": "Mín",

    "history.heading": "Histórico",
    "history.subtitle": "A linha mostra a média e a faixa sombreada vai do mínimo ao máximo",
    "history.periods": "Período do histórico",
    "history.period": "Período:",
    "history.period.7d": "7 dias",
    "history.period.30d": "30 dias",
    "history.period.1y": "1 ano",
    "history.error": "Não foi possível atualizar o histórico.",
    "history.empty": "Sem dados neste período",
    "history.showTable": "Ver dados em tabela",
    "history.moment": "Momento"
  }
};

// Text for a key, with {name} placeholders filled from `params`.
function t(key, params = {}) {
  const message = MESSAGES[LANGUAGE][key];
  if (message === undefined) {
    console.warn(`Missing text: ${key}`);
    return key;
  }
  return message.replace(/\{(\w+)\}/g, (_, name) => params[name]);
}

// Fills the static page: data-i18n sets an element's text, data-i18n-label its aria-label.
document.documentElement.lang = LANGUAGE;
document.querySelectorAll("[data-i18n]").forEach(el => {
  el.textContent = t(el.dataset.i18n);
});
document.querySelectorAll("[data-i18n-label]").forEach(el => {
  el.setAttribute("aria-label", t(el.dataset.i18nLabel));
});
