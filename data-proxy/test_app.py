import os
import tempfile
import unittest
from unittest import mock

import app as app_module

# A fixed "now" aligned to a UTC day, which keeps bucket maths easy to read.
T0_MS = 1_800_000_000 // 86400 * 86400 * 1000
MINUTE_MS = 60_000
HOUR_MS = 60 * MINUTE_MS
DAY_MS = 24 * HOUR_MS


class ProxyTestCase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        app_module.app.config["DB_PATH"] = os.path.join(self.tmp.name, "test.db")
        app_module.init_db()
        app_module.last_purge_ms = T0_MS

        self.now = T0_MS
        patcher = mock.patch.object(app_module, "now_ms", lambda: self.now)
        patcher.start()
        self.addCleanup(patcher.stop)

        self.client = app_module.app.test_client()

    def post_temp(self, temperature=20.0, humidity=50.0):
        response = self.client.post(
            "/api/outdoor", json={"temperature": temperature, "humidity": humidity}
        )
        self.assertEqual(response.status_code, 200)

    def post_wind(self, speed=5.0):
        response = self.client.post("/api/wind", json={"speed": speed})
        self.assertEqual(response.status_code, 200)

    def status(self):
        response = self.client.get("/api/status")
        self.assertEqual(response.status_code, 200)
        return response.get_json()

    def count(self, table):
        connection = app_module.connect()
        try:
            return connection.execute(f"SELECT COUNT(*) FROM {table}").fetchone()[0]
        finally:
            connection.close()


class StatusTests(ProxyTestCase):
    def test_empty_database_reports_all_metrics_without_data(self):
        data = self.status()
        for metric in app_module.METRICS:
            self.assertIsNone(data[metric]["value"])
            self.assertIsNone(data[metric]["age_s"])
            self.assertTrue(data[metric]["expired"])
            self.assertEqual(
                data[metric]["stats"]["3h"], {"max": None, "avg": None, "min": None}
            )

    def test_temperature_only_does_not_leak_into_wind(self):
        self.post_temp(21.0, 60.0)
        data = self.status()
        self.assertEqual(data["temperature"]["value"], 21.0)
        self.assertEqual(data["humidity"]["value"], 60.0)
        self.assertIsNone(data["wind"]["value"])
        self.assertTrue(data["wind"]["expired"])

    def test_wind_only_does_not_fail_or_leak(self):
        self.post_wind(7.5)
        data = self.status()
        self.assertEqual(data["wind"]["value"], 7.5)
        self.assertIsNone(data["temperature"]["value"])
        self.assertIsNone(data["humidity"]["value"])

    def test_age_and_expiry(self):
        self.post_wind()
        self.now += 12_000
        self.assertEqual(self.status()["wind"]["age_s"], 12)
        self.assertFalse(self.status()["wind"]["expired"])

        self.now = T0_MS + 300_000
        self.assertFalse(self.status()["wind"]["expired"])
        self.now = T0_MS + 301_000
        self.assertTrue(self.status()["wind"]["expired"])

    def test_latest_value_is_most_recent(self):
        self.post_wind(1.0)
        self.now += 1000
        self.post_wind(2.0)
        self.assertEqual(self.status()["wind"]["value"], 2.0)

    def test_window_stats_are_weighted_across_minutes(self):
        self.post_wind(1.0)
        self.now += 1000
        self.post_wind(2.0)
        self.now += MINUTE_MS
        self.post_wind(9.0)

        stats = self.status()["wind"]["stats"]["3h"]
        self.assertEqual(stats["max"], 9.0)
        self.assertEqual(stats["min"], 1.0)
        self.assertEqual(stats["avg"], 4.0)

    def test_windows_exclude_older_data(self):
        self.post_wind(10.0)
        self.now += 4 * HOUR_MS
        self.post_wind(2.0)

        stats = self.status()["wind"]["stats"]
        self.assertEqual(stats["3h"]["max"], 2.0)
        self.assertEqual(stats["6h"]["max"], 10.0)
        self.assertEqual(stats["6h"]["avg"], 6.0)
        self.assertEqual(stats["24h"]["min"], 2.0)


class ValidationTests(ProxyTestCase):
    def assert_rejected(self, path, body):
        response = self.client.post(path, data=body, content_type="application/json")
        self.assertEqual(response.status_code, 400, body)

    def test_bad_payloads_are_rejected_and_status_stays_healthy(self):
        self.post_temp(20.0, 50.0)
        self.post_wind(3.0)
        readings_before = self.count("readings")

        for bad in ('"abc"', "null", "NaN", "Infinity", "-Infinity", "true", "[1]", "{}", "1e999"):
            self.assert_rejected("/api/wind", '{"speed": %s}' % bad)
            self.assert_rejected("/api/outdoor", '{"temperature": %s, "humidity": 50}' % bad)
            self.assert_rejected("/api/outdoor", '{"temperature": 20, "humidity": %s}' % bad)

        for bad in ("not json", "[]", "[1, 2]", '"text"', "3", ""):
            self.assert_rejected("/api/wind", bad)
            self.assert_rejected("/api/outdoor", bad)

        self.assertEqual(self.count("readings"), readings_before)
        self.assertEqual(self.status()["wind"]["value"], 3.0)

    def test_huge_integer_is_rejected(self):
        self.assert_rejected("/api/wind", '{"speed": 1%s}' % ("0" * 400))

    def test_out_of_range_values_are_rejected(self):
        self.assert_rejected("/api/wind", '{"speed": -0.1}')
        self.assert_rejected("/api/wind", '{"speed": 100.1}')
        self.assert_rejected("/api/outdoor", '{"temperature": -40.1, "humidity": 50}')
        self.assert_rejected("/api/outdoor", '{"temperature": 80.1, "humidity": 50}')
        self.assert_rejected("/api/outdoor", '{"temperature": 20, "humidity": 100.1}')

    def test_temperature_post_stores_both_values_or_neither(self):
        self.assert_rejected("/api/outdoor", '{"temperature": 20, "humidity": 101}')
        self.assertEqual(self.count("readings"), 0)
        self.assertEqual(self.count("readings_1m"), 0)

    def test_sensor_payloads_are_accepted_unchanged(self):
        response = self.client.post(
            "/api/outdoor",
            data='{"temperature":23.4,"humidity":61.2}',
            content_type="application/json",
        )
        self.assertEqual((response.status_code, response.text), (200, "OK"))
        response = self.client.post(
            "/api/wind", data='{"speed":4.2}', content_type="application/json"
        )
        self.assertEqual((response.status_code, response.text), (200, "OK"))


class PressureAndIndoorTests(ProxyTestCase):
    def assert_rejected(self, path, body):
        response = self.client.post(path, data=body, content_type="application/json")
        self.assertEqual(response.status_code, 400, body)

    def test_outdoor_payload_with_pressure_stores_all_three(self):
        # Exactly what aht20-bmp280-reader sends.
        response = self.client.post(
            "/api/outdoor",
            data='{"temperature":23.4,"humidity":61.2,"pressure":1013.2}',
            content_type="application/json",
        )
        self.assertEqual((response.status_code, response.text), (200, "OK"))
        data = self.status()
        self.assertEqual(data["temperature"]["value"], 23.4)
        self.assertEqual(data["humidity"]["value"], 61.2)
        self.assertEqual(data["pressure"]["value"], 1013.2)
        self.assertFalse(data["pressure"]["expired"])

    def test_pressure_is_optional(self):
        self.post_temp(20.0, 50.0)
        data = self.status()
        self.assertEqual(data["temperature"]["value"], 20.0)
        self.assertIsNone(data["pressure"]["value"])

    def test_invalid_pressure_rejects_the_whole_post(self):
        for bad in ("299.9", "1100.1", '"abc"', "null", "true"):
            self.assert_rejected(
                "/api/outdoor", '{"temperature": 20, "humidity": 50, "pressure": %s}' % bad
            )
        self.assertEqual(self.count("readings"), 0)

    def test_indoor_readings_are_kept_apart_from_outdoor(self):
        response = self.client.post(
            "/api/indoor",
            data='{"temperature":24.5,"humidity":48.0}',
            content_type="application/json",
        )
        self.assertEqual((response.status_code, response.text), (200, "OK"))
        self.post_temp(15.0, 80.0)

        data = self.status()
        self.assertEqual(data["indoor_temperature"]["value"], 24.5)
        self.assertEqual(data["indoor_humidity"]["value"], 48.0)
        self.assertEqual(data["temperature"]["value"], 15.0)
        self.assertEqual(data["humidity"]["value"], 80.0)

    def test_indoor_payload_is_validated(self):
        self.assert_rejected("/api/indoor", '{"temperature": 20}')
        self.assert_rejected("/api/indoor", '{"temperature": 20, "humidity": 101}')
        self.assert_rejected("/api/indoor", "not json")
        self.assertEqual(self.count("readings"), 0)

    def test_history_includes_new_metrics(self):
        self.client.post("/api/outdoor", json={"temperature": 20, "humidity": 50, "pressure": 1000})
        self.client.post("/api/indoor", json={"temperature": 22, "humidity": 45})
        series = self.client.get("/api/history?period=3h").get_json()["series"]
        self.assertEqual(set(series), set(app_module.METRICS))
        self.assertIn(1000.0, series["pressure"]["avg"])
        self.assertIn(22.0, series["indoor_temperature"]["avg"])


class TrendTests(ProxyTestCase):
    def post_pressure(self, value):
        response = self.client.post(
            "/api/outdoor", json={"temperature": 20, "humidity": 50, "pressure": value}
        )
        self.assertEqual(response.status_code, 200)

    def test_trend_compares_recent_average_with_three_hours_earlier(self):
        start = self.now
        # Two readings 3 h ago, averaging 1010, then two now, averaging 1012.
        self.post_pressure(1009.0)
        self.now += MINUTE_MS
        self.post_pressure(1011.0)
        self.now = start + 3 * HOUR_MS
        self.post_pressure(1011.5)
        self.now += MINUTE_MS
        self.post_pressure(1012.5)

        self.assertAlmostEqual(self.status()["pressure"]["trend_3h"], 2.0)

    def test_trend_is_null_without_data_three_hours_ago(self):
        self.post_pressure(1010.0)
        self.assertIsNone(self.status()["pressure"]["trend_3h"])

    def test_trend_is_null_without_recent_data(self):
        self.post_pressure(1010.0)
        self.now += 3 * HOUR_MS
        self.assertIsNone(self.status()["pressure"]["trend_3h"])


class PersistenceTests(ProxyTestCase):
    def test_data_survives_restart(self):
        self.post_wind(6.5)
        self.post_temp(22.0, 55.0)

        # Same database file, as after a service restart.
        app_module.init_db()
        fresh_client = app_module.app.test_client()
        data = fresh_client.get("/api/status").get_json()

        self.assertEqual(data["wind"]["value"], 6.5)
        self.assertEqual(data["temperature"]["value"], 22.0)
        self.assertEqual(data["wind"]["stats"]["3h"]["max"], 6.5)


class MigrationTests(ProxyTestCase):
    def test_readings_stored_under_old_names_are_renamed(self):
        self.post_temp(21.5, 60.0)
        self.post_wind(7.0)
        before = self.status(), self.client.get("/api/history?period=24h").get_json()

        # Put the database back to how an older version left it.
        connection = app_module.connect()
        with connection:
            for table in ("readings", "readings_1m"):
                for old, new in app_module.RENAMED_METRICS.items():
                    connection.execute(f"UPDATE {table} SET metric = ? WHERE metric = ?", (old, new))
        connection.close()
        self.assertIsNone(self.status()["wind"]["value"])

        for _ in range(2):  # a second start must change nothing
            app_module.init_db()
            after = self.status(), self.client.get("/api/history?period=24h").get_json()
            self.assertEqual(after, before)

    def test_every_old_name_maps_to_a_current_metric(self):
        self.assertEqual(set(app_module.RENAMED_METRICS.values()), set(app_module.METRICS))


class RetentionTests(ProxyTestCase):
    def test_purge_removes_only_expired_rows(self):
        self.post_wind(1.0)
        raw_keep_after = T0_MS + (app_module.RAW_RETENTION_SECONDS * 1000)

        # Just inside raw retention: the original raw row is kept.
        self.now = raw_keep_after
        self.post_wind(2.0)
        self.assertEqual(self.count("readings"), 2)

        # Past raw retention: the raw row goes, its rollup stays.
        app_module.last_purge_ms = 0
        self.now = raw_keep_after + 1
        self.post_wind(3.0)
        self.assertEqual(self.count("readings"), 2)
        self.assertEqual(self.count("readings_1m"), 2)

        # Past rollup retention: the old rollup goes too.
        app_module.last_purge_ms = 0
        self.now = T0_MS + app_module.ROLLUP_RETENTION_SECONDS * 1000 + MINUTE_MS
        self.post_wind(4.0)
        self.assertEqual(self.count("readings"), 1)
        self.assertEqual(self.count("readings_1m"), 2)

    def test_purge_runs_at_most_once_per_interval(self):
        self.post_wind(1.0)
        self.now = T0_MS + app_module.RAW_RETENTION_SECONDS * 1000 + 1
        self.post_wind(2.0)
        self.assertEqual(self.count("readings"), 1)
        purge_time = app_module.last_purge_ms

        self.now += MINUTE_MS
        self.post_wind(3.0)
        self.assertEqual(app_module.last_purge_ms, purge_time)


class HistoryTests(ProxyTestCase):
    def history(self, period):
        response = self.client.get(f"/api/history?period={period}")
        self.assertEqual(response.status_code, 200)
        return response.get_json()

    def test_invalid_period_is_rejected(self):
        for query in ("", "?period=", "?period=2h", "?period=1y;drop"):
            self.assertEqual(self.client.get(f"/api/history{query}").status_code, 400)

    def test_periods_have_expected_bucket_sizes(self):
        expected = {"3h": 60, "24h": 300, "7d": 1800, "30d": 7200, "1y": 86400}
        self.assertEqual(
            {period: bucket for period, (_, bucket) in app_module.HISTORY_PERIODS.items()},
            expected,
        )
        for period, bucket in expected.items():
            data = self.history(period)
            self.assertEqual(data["period"], period)
            self.assertEqual(data["interval_s"], bucket)
            self.assertTrue(all(t % bucket == 0 for t in data["t"]))
            for metric in app_module.METRICS:
                for field in ("avg", "min", "max"):
                    self.assertEqual(len(data["series"][metric][field]), len(data["t"]))

    def test_buckets_aggregate_with_weighted_average(self):
        # Two readings in one minute and one in the next, all in one 5-minute bucket.
        self.post_wind(1.0)
        self.now += 1000
        self.post_wind(2.0)
        self.now += MINUTE_MS
        self.post_wind(9.0)

        data = self.history("24h")
        i = data["t"].index(T0_MS // 1000)
        wind = data["series"]["wind"]
        self.assertEqual(wind["avg"][i], 4.0)
        self.assertEqual(wind["min"][i], 1.0)
        self.assertEqual(wind["max"][i], 9.0)
        self.assertIsNone(data["series"]["temperature"]["avg"][i])

    def test_gaps_are_null(self):
        self.post_wind(1.0)
        self.now += 30 * MINUTE_MS
        self.post_wind(2.0)

        data = self.history("3h")
        wind = data["series"]["wind"]["avg"]
        first = data["t"].index(T0_MS // 1000)
        last = data["t"].index(T0_MS // 1000 + 30 * 60)
        self.assertEqual(wind[first], 1.0)
        self.assertEqual(wind[last], 2.0)
        self.assertTrue(all(value is None for value in wind[first + 1:last]))

    def test_period_excludes_older_data(self):
        self.post_wind(1.0)
        self.now += 4 * HOUR_MS
        data = self.history("3h")
        self.assertTrue(all(value is None for value in data["series"]["wind"]["avg"]))
        self.assertEqual(self.history("24h")["series"]["wind"]["max"].count(1.0), 1)

    def test_history_outlives_raw_retention(self):
        self.post_wind(8.0)
        self.now += 8 * DAY_MS
        self.post_wind(1.0)  # triggers the purge of the raw row

        self.assertEqual(self.history("30d")["series"]["wind"]["max"].count(8.0), 1)


if __name__ == "__main__":
    unittest.main()
