package com.rcsdnj.weatherstation

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TileContentTest {
    private val now = 1_800_000_000L

    private fun metric(valor: String, idade: String, tendencia: String = "null") =
        """{"valor": $valor, "idade_s": $idade, "expirado": false, "tendencia_3h": $tendencia, "estatisticas": {}}"""

    private val noData = metric("null", "null")

    private fun status(
        vento: String = metric("5.0", "1"),
        temperatura: String = metric("18.44", "2"),
        humidade: String = metric("61.2", "2"),
        pressao: String = metric("1013.4", "2", "1.6"),
        temperaturaInterna: String = metric("23.4", "3"),
        humidadeInterna: String = metric("50.4", "3"),
    ) = parseStatus(
        """{"vento": $vento, "temperatura": $temperatura, "humidade": $humidade,
           "pressao": $pressao, "temperatura_interna": $temperaturaInterna,
           "humidade_interna": $humidadeInterna}""",
    )

    private fun content(
        kind: TileKind = TileKind.EXTERIOR,
        status: StationStatus? = status(),
        secondsSinceFetch: Long = 0,
        lastFetchFailed: Boolean = false,
    ) = buildContent(kind, status, secondsSinceFetch, lastFetchFailed, now)

    private fun TileContent.value(label: String) = rows.single { it.label == label }.value

    // --- Exterior ---------------------------------------------------------

    @Test
    fun exteriorShowsFourRowsWithUnits() {
        val content = content()
        assertEquals(listOf("Vento", "Temp.", "Humid.", "Pressão"), content.rows.map { it.label })
        assertEquals("18.0 km/h", content.value("Vento"))
        assertEquals("18.4 °C", content.value("Temp."))
        assertEquals("61.2 %", content.value("Humid."))
        assertEquals("agora", content.footer)
    }

    @Test
    fun pressureIsWholeHectopascalsWithTrendArrow() {
        fun pressure(trend: String) = content(status = status(pressao = metric("1013.4", "2", trend))).value("Pressão")
        assertEquals("1013 ↑", pressure("1.6"))
        assertEquals("1013 ↓", pressure("-2.1"))
        assertEquals("1013 →", pressure("0.4"))
        assertEquals("1013 →", pressure("-0.4"))
        assertEquals("1013", pressure("null"))
    }

    @Test
    fun olderServerWithoutNewMetricsStillWorks() {
        val status = parseStatus(
            """{"vento": ${metric("5.0", "1")}, "temperatura": ${metric("20.0", "1")},
               "humidade": ${metric("50.0", "1")}}""",
        )
        assertEquals("--", content(status = status).value("Pressão"))
        assertEquals("20.0 °C", content(status = status).value("Temp."))
        assertEquals("Sem dados", content(TileKind.INTERIOR, status).footer)
    }

    // --- Interior ---------------------------------------------------------

    @Test
    fun interiorShowsIndoorReadingsAndDifference() {
        val content = content(TileKind.INTERIOR)
        assertEquals(listOf("Temp.", "Humid.", "Dif. ext."), content.rows.map { it.label })
        assertEquals("23.4 °C", content.value("Temp."))
        assertEquals("50.4 %", content.value("Humid."))
        assertEquals("+5.0 °C", content.value("Dif. ext."))
    }

    @Test
    fun differenceUsesTrueMinusAndNoSignForZero() {
        fun difference(indoor: String) =
            content(TileKind.INTERIOR, status(temperaturaInterna = metric(indoor, "3"))).value("Dif. ext.")
        assertEquals("−3.4 °C", difference("15.0"))
        assertEquals("0.0 °C", difference("18.44"))
    }

    @Test
    fun differenceNeedsBothTemperatures() {
        val content = content(TileKind.INTERIOR, status(temperatura = metric("18.4", "301")))
        assertEquals("23.4 °C", content.value("Temp."))
        assertEquals("--", content.value("Dif. ext."))
    }

    @Test
    fun eachTileFooterFollowsItsOwnReadings() {
        val status = status(temperaturaInterna = metric("23.4", "40"), humidadeInterna = metric("50.4", "45"))
        assertEquals("agora", content(TileKind.EXTERIOR, status).footer)
        assertEquals("há 40 s", content(TileKind.INTERIOR, status).footer)
        assertEquals(now - 40, content(TileKind.INTERIOR, status).freshestReadingEpochSeconds)
    }

    @Test
    fun interiorSensorOfflineSaysSoWithoutAffectingExterior() {
        val status = status(temperaturaInterna = noData, humidadeInterna = noData)
        assertEquals("Sem dados", content(TileKind.INTERIOR, status).footer)
        assertEquals("--", content(TileKind.INTERIOR, status).value("Temp."))
        assertEquals("18.4 °C", content(TileKind.EXTERIOR, status).value("Temp."))
    }

    // --- Shared behaviour ---------------------------------------------------

    @Test
    fun footerUsesFreshestReadingIncludingTimeSinceFetch() {
        val content = content(secondsSinceFetch = 11)
        assertEquals("há 12 s", content.footer)
        assertEquals(now - 12, content.freshestReadingEpochSeconds)
    }

    @Test
    fun footerAgeFormats() {
        assertEquals("agora", formatAge(0))
        assertEquals("agora", formatAge(10))
        assertEquals("há 11 s", formatAge(11))
        assertEquals("há 59 s", formatAge(59))
        assertEquals("há 1 min", formatAge(60))
        assertEquals("há 59 min", formatAge(3599))
        assertEquals("há 1 h", formatAge(3600))
        assertEquals("há 2 d", formatAge(2 * 86400))
    }

    @Test
    fun everyFooterFitsTheBottomSlot() {
        val footers = listOf(11L, 59, 3599, 86399, 99 * 86400).map(::formatAge) +
            listOf("Sem conexão", "Sem dados")
        footers.forEach { assertTrue("too long: $it", it.length <= 17) }
    }

    @Test
    fun readingExactlyAtTheLimitIsStillShown() {
        assertEquals("18.0 km/h", content(status = status(vento = metric("5.0", "300"))).value("Vento"))
    }

    @Test
    fun onlyTheExpiredSensorShowsDashes() {
        val content = content(status = status(temperatura = metric("23.4", "301")))
        assertEquals("--", content.value("Temp."))
        assertEquals("18.0 km/h", content.value("Vento"))
        assertEquals("agora", content.footer)
    }

    @Test
    fun cachedValuesExpireWhileWaiting() {
        val content = content(secondsSinceFetch = 600)
        assertTrue(content.rows.all { it.value == "--" })
        assertEquals("há 10 min", content.footer)
    }

    @Test
    fun failedFetchKeepsRecentValuesAndSaysSo() {
        val content = content(secondsSinceFetch = 119, lastFetchFailed = true)
        assertEquals("18.0 km/h", content.value("Vento"))
        assertEquals("Sem conexão", content.footer)
        assertNull(content.freshestReadingEpochSeconds)
    }

    @Test
    fun noCacheAndNoConnection() {
        for (kind in TileKind.entries) {
            val content = content(kind, status = null, lastFetchFailed = true)
            assertTrue(content.rows.all { it.value == "--" })
            assertEquals("Sem conexão", content.footer)
        }
    }

    @Test
    fun clockGoingBackwardsDoesNotReduceAges() {
        val content = content(secondsSinceFetch = -500)
        assertEquals("18.0 km/h", content.value("Vento"))
        assertEquals("agora", content.footer)
    }

    @Test(expected = org.json.JSONException::class)
    fun malformedResponseIsRejected() {
        parseStatus("""{"vento": {}}""")
    }
}
