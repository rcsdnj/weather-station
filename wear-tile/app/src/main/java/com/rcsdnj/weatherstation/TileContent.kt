package com.rcsdnj.weatherstation

import java.util.Locale
import kotlin.math.abs
import kotlin.math.max
import org.json.JSONObject

/** Same threshold as EXPIRY_SECONDS in data-proxy/app.py. */
private const val EXPIRY_SECONDS = 300L

/**
 * The sensors post every 10 s (wind every second), so a reading counts as "agora"
 * until the next one is due. Same rule as the website.
 */
internal const val NOW_SECONDS = 10L

/** Pressure changes smaller than this over 3 h show as stable. Same as the website. */
private const val STABLE_PRESSURE_HPA = 0.5

private const val MS_TO_KMH = 3.6
private const val NO_VALUE = "--"

data class MetricReading(
    val value: Double?,
    val ageSeconds: Long?,
    /** Change over the last 3 hours, from the server. */
    val trend3h: Double? = null,
)

private val NO_READING = MetricReading(null, null)

data class StationStatus(
    val wind: MetricReading,
    val temperature: MetricReading,
    val humidity: MetricReading,
    val pressure: MetricReading = NO_READING,
    val indoorTemperature: MetricReading = NO_READING,
    val indoorHumidity: MetricReading = NO_READING,
)

/** Which tile is being drawn. */
enum class TileKind(val title: String) {
    EXTERIOR("Exterior"),
    INTERIOR("Interior"),
}

data class TileRow(val label: String, val value: String)

/** What a tile shows. */
data class TileContent(
    val rows: List<TileRow>,
    /** Static footer text, also the fallback when the watch can't count the age live. */
    val footer: String,
    /** When the freshest reading was taken, so the footer can count up live. Null for problem states. */
    val freshestReadingEpochSeconds: Long? = null,
)

/** Parses a /api/status response. Throws JSONException if it's malformed. */
fun parseStatus(json: String): StationStatus {
    val root = JSONObject(json)
    return StationStatus(
        wind = root.reading("vento"),
        temperature = root.reading("temperatura"),
        humidity = root.reading("humidade"),
        // Newer metrics are optional, so the tile keeps working with an older server.
        pressure = root.optionalReading("pressao"),
        indoorTemperature = root.optionalReading("temperatura_interna"),
        indoorHumidity = root.optionalReading("humidade_interna"),
    )
}

private fun JSONObject.reading(metric: String): MetricReading {
    val entry = getJSONObject(metric)
    return MetricReading(
        value = if (entry.isNull("valor")) null else entry.getDouble("valor"),
        ageSeconds = if (entry.isNull("idade_s")) null else entry.getLong("idade_s"),
        trend3h = if (entry.isNull("tendencia_3h")) null else entry.getDouble("tendencia_3h"),
    )
}

private fun JSONObject.optionalReading(metric: String): MetricReading =
    if (has(metric)) reading(metric) else NO_READING

/**
 * Builds one tile's text from the last known status.
 *
 * Readings are aged by the time since they were fetched, so a cached value that
 * has become too old shows as "--" instead of looking current. The footer
 * follows the freshest reading on this tile.
 *
 * Every footer stays within about 17 characters, which is what fits the bottom slot.
 */
fun buildContent(
    kind: TileKind,
    status: StationStatus?,
    secondsSinceFetch: Long,
    lastFetchFailed: Boolean,
    nowEpochSeconds: Long,
): TileContent {
    val elapsed = max(0L, secondsSinceFetch)
    val rows = rowsFor(kind, status, elapsed)

    if (status == null) {
        return TileContent(rows, "Sem conexão")
    }

    val ages = metricsOf(kind, status).mapNotNull { reading -> reading.ageSeconds?.plus(elapsed) }
    val freshest = ages.minOrNull()

    val (footer, readingEpochSeconds) = when {
        lastFetchFailed -> "Sem conexão" to null
        freshest == null -> "Sem dados" to null
        else -> formatAge(freshest) to nowEpochSeconds - freshest
    }
    return TileContent(rows, footer, readingEpochSeconds)
}

private fun metricsOf(kind: TileKind, status: StationStatus): List<MetricReading> = when (kind) {
    TileKind.EXTERIOR -> listOf(status.wind, status.temperature, status.humidity, status.pressure)
    TileKind.INTERIOR -> listOf(status.indoorTemperature, status.indoorHumidity)
}

private fun rowsFor(kind: TileKind, status: StationStatus?, elapsed: Long): List<TileRow> {
    fun show(reading: MetricReading?, format: (Double) -> String): String =
        reading?.freshValue(elapsed)?.let(format) ?: NO_VALUE

    return when (kind) {
        TileKind.EXTERIOR -> listOf(
            TileRow("Vento", show(status?.wind) { decimal(it * MS_TO_KMH, " km/h") }),
            TileRow("Temp.", show(status?.temperature) { decimal(it, " °C") }),
            TileRow("Humid.", show(status?.humidity) { decimal(it, " %") }),
            // Whole hectopascals keep this row as narrow as the others.
            TileRow("Pressão", show(status?.pressure) { pressure(it, status?.pressure?.trend3h) }),
        )
        TileKind.INTERIOR -> listOf(
            TileRow("Temp.", show(status?.indoorTemperature) { decimal(it, " °C") }),
            TileRow("Humid.", show(status?.indoorHumidity) { decimal(it, " %") }),
            TileRow("Dif. ext.", indoorDifference(status, elapsed)),
        )
    }
}

/** The value if the reading is recent enough to show, otherwise null. */
private fun MetricReading.freshValue(elapsed: Long): Double? {
    val age = ageSeconds ?: return null
    return if (age + elapsed > EXPIRY_SECONDS) null else value
}

private fun decimal(value: Double, unit: String): String =
    String.format(Locale.ROOT, "%.1f%s", value, unit)

/** "1013 ↑": arrows that every watch font has, unlike the diagonal ones. */
private fun pressure(hPa: Double, trend3h: Double?): String {
    val arrow = when {
        trend3h == null -> ""
        abs(trend3h) < STABLE_PRESSURE_HPA -> " →"
        trend3h > 0 -> " ↑"
        else -> " ↓"
    }
    return String.format(Locale.ROOT, "%.0f%s", hPa, arrow)
}

/** Indoor minus outdoor temperature, as "+5.0 °C" with a true minus sign when negative. */
private fun indoorDifference(status: StationStatus?, elapsed: Long): String {
    val indoor = status?.indoorTemperature?.freshValue(elapsed) ?: return NO_VALUE
    val outdoor = status.temperature.freshValue(elapsed) ?: return NO_VALUE
    val difference = indoor - outdoor
    val text = String.format(Locale.ROOT, "%.1f", abs(difference))
    val sign = when {
        text == "0.0" -> ""
        difference > 0 -> "+"
        else -> "−"
    }
    return "$sign$text °C"
}

/**
 * Age as shown in the footer. WeatherTileService.kt builds the same text as a
 * dynamic expression, so keep the two in step.
 */
internal fun formatAge(seconds: Long): String = when {
    seconds <= NOW_SECONDS -> "agora"
    seconds < 60 -> "há $seconds s"
    seconds < 3600 -> "há ${seconds / 60} min"
    seconds < 86400 -> "há ${seconds / 3600} h"
    else -> "há ${seconds / 86400} d"
}
