import os
import sqlite3
import time

from flask import Flask, g, jsonify, request

app = Flask(__name__)
app.config["DB_PATH"] = os.environ.get(
    "WEATHER_DB_PATH",
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "weather.db"),
)

METRICS = (
    "temperature",
    "humidity",
    "wind",
    "pressure",
    "indoor_temperature",
    "indoor_humidity",
)

# Names used before the API was in English -> current names. init_db() renames
# stored readings, so their history continues.
RENAMED_METRICS = {
    "temperatura": "temperature",
    "humidade": "humidity",
    "vento": "wind",
    "pressao": "pressure",
    "temperatura_interna": "indoor_temperature",
    "humidade_interna": "indoor_humidity",
}

# Plausible (min, max) per metric; anything outside is rejected on ingest.
LIMITS = {
    "temperature": (-40.0, 80.0),          # °C, within the AHT20 and DHT22 ranges
    "humidity": (0.0, 100.0),              # %
    "wind": (0.0, 100.0),                  # m/s
    "pressure": (300.0, 1100.0),           # hPa, the BMP280 range
    "indoor_temperature": (-40.0, 80.0),   # °C
    "indoor_humidity": (0.0, 100.0),       # %
}

EXPIRY_SECONDS = 5 * 60
STATS_WINDOW_HOURS = (3, 6, 12, 24)

# Trend: average of the last TREND_AVERAGE_MINUTES minus the average of the same
# span TREND_HOURS earlier. Averaging smooths out sensor noise.
TREND_HOURS = 3
TREND_AVERAGE_MINUTES = 15

# period -> (span in seconds, bucket size in seconds)
HISTORY_PERIODS = {
    "3h": (3 * 3600, 60),
    "24h": (24 * 3600, 5 * 60),
    "7d": (7 * 86400, 30 * 60),
    "30d": (30 * 86400, 2 * 3600),
    "1y": (365 * 86400, 86400),
}

RAW_RETENTION_SECONDS = 7 * 86400
ROLLUP_RETENTION_SECONDS = 2 * 365 * 86400
PURGE_INTERVAL_SECONDS = 3600

SCHEMA = """
CREATE TABLE IF NOT EXISTS readings (
    metric TEXT NOT NULL,
    ts_ms INTEGER NOT NULL,
    value REAL NOT NULL,
    PRIMARY KEY (metric, ts_ms)
) WITHOUT ROWID;

CREATE TABLE IF NOT EXISTS readings_1m (
    metric TEXT NOT NULL,
    minute_ts INTEGER NOT NULL,
    n INTEGER NOT NULL,
    sum REAL NOT NULL,
    min REAL NOT NULL,
    max REAL NOT NULL,
    PRIMARY KEY (metric, minute_ts)
) WITHOUT ROWID;
"""

last_purge_ms = 0


def now_ms():
    return int(time.time() * 1000)


def connect():
    connection = sqlite3.connect(app.config["DB_PATH"], timeout=5)
    connection.execute("PRAGMA synchronous=NORMAL")
    return connection


def init_db():
    connection = connect()
    try:
        connection.execute("PRAGMA journal_mode=WAL")
        connection.executescript(SCHEMA)
        rename_old_metrics(connection)
    finally:
        connection.close()


def rename_old_metrics(connection):
    """Move readings stored under the old names. Does nothing once they are renamed."""
    with connection:
        for table in ("readings", "readings_1m"):
            for old, new in RENAMED_METRICS.items():
                connection.execute(
                    f"UPDATE OR IGNORE {table} SET metric = ? WHERE metric = ?", (new, old)
                )


def get_db():
    if "db" not in g:
        g.db = connect()
    return g.db


@app.teardown_appcontext
def close_db(_exception):
    connection = g.pop("db", None)
    if connection is not None:
        connection.close()


def parse_measure(payload, field, metric):
    """Return the value of `field` if valid for `metric`, otherwise None."""
    value = payload.get(field)
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    low, high = LIMITS[metric]
    # The range check also rejects NaN and infinity.
    if not low <= value <= high:
        return None
    return float(value)


def store_readings(measures):
    """Store {metric: value} atomically, updating raw data and rollups."""
    global last_purge_ms

    timestamp = now_ms()
    minute_ts = timestamp // 60000 * 60
    db = get_db()

    with db:
        for metric, value in measures.items():
            db.execute(
                "INSERT OR REPLACE INTO readings (metric, ts_ms, value) VALUES (?, ?, ?)",
                (metric, timestamp, value),
            )
            db.execute(
                """
                INSERT INTO readings_1m (metric, minute_ts, n, sum, min, max)
                VALUES (?, ?, 1, ?, ?, ?)
                ON CONFLICT (metric, minute_ts) DO UPDATE SET
                    n = n + 1,
                    sum = sum + excluded.sum,
                    min = MIN(min, excluded.min),
                    max = MAX(max, excluded.max)
                """,
                (metric, minute_ts, value, value, value),
            )

        if timestamp - last_purge_ms >= PURGE_INTERVAL_SECONDS * 1000:
            purge_expired(db, timestamp)
            last_purge_ms = timestamp


def purge_expired(db, timestamp):
    db.execute(
        "DELETE FROM readings WHERE ts_ms < ?",
        (timestamp - RAW_RETENTION_SECONDS * 1000,),
    )
    db.execute(
        "DELETE FROM readings_1m WHERE minute_ts < ?",
        (timestamp // 1000 - ROLLUP_RETENTION_SECONDS,),
    )


def build_stats_for_measure(db, metric, timestamp):
    stats = {}
    now_s = timestamp // 1000

    for hours in STATS_WINDOW_HOURS:
        cutoff = (now_s - hours * 3600) // 60 * 60
        maximum, average, minimum = db.execute(
            """
            SELECT MAX(max), SUM(sum) / SUM(n), MIN(min)
            FROM readings_1m
            WHERE metric = ? AND minute_ts >= ?
            """,
            (metric, cutoff),
        ).fetchone()
        stats[f"{hours}h"] = {"max": maximum, "avg": average, "min": minimum}

    return stats


def build_trend(db, metric, timestamp):
    """Change over TREND_HOURS, or None without data at both ends."""
    now_minute = timestamp // 60000 * 60
    span = TREND_AVERAGE_MINUTES * 60

    def average(end):
        return db.execute(
            """
            SELECT SUM(sum) / SUM(n) FROM readings_1m
            WHERE metric = ? AND minute_ts > ? AND minute_ts <= ?
            """,
            (metric, end - span, end),
        ).fetchone()[0]

    recent = average(now_minute)
    earlier = average(now_minute - TREND_HOURS * 3600)
    if recent is None or earlier is None:
        return None
    return recent - earlier


@app.route("/api/outdoor", methods=["POST"])
def post_outdoor():
    """Outdoor station: temperature and humidity, plus pressure when available."""
    payload = request.get_json(silent=True)
    if not isinstance(payload, dict):
        return "Error: invalid JSON", 400

    temperature = parse_measure(payload, "temperature", "temperature")
    humidity = parse_measure(payload, "humidity", "humidity")
    if temperature is None or humidity is None:
        return "Error: invalid temperature or humidity", 400

    measures = {"temperature": temperature, "humidity": humidity}

    # Pressure is optional, so a missing BMP280 doesn't block the other readings,
    # but a value that is sent must be valid.
    if "pressure" in payload:
        pressure = parse_measure(payload, "pressure", "pressure")
        if pressure is None:
            return "Error: invalid pressure", 400
        measures["pressure"] = pressure

    store_readings(measures)
    return "OK", 200


@app.route("/api/indoor", methods=["POST"])
def post_indoor():
    """Indoor sensor: same payload as the outdoor one, stored under separate metrics."""
    payload = request.get_json(silent=True)
    if not isinstance(payload, dict):
        return "Error: invalid JSON", 400

    temperature = parse_measure(payload, "temperature", "indoor_temperature")
    humidity = parse_measure(payload, "humidity", "indoor_humidity")
    if temperature is None or humidity is None:
        return "Error: invalid temperature or humidity", 400

    store_readings({"indoor_temperature": temperature, "indoor_humidity": humidity})
    return "OK", 200


@app.route("/api/wind", methods=["POST"])
def post_wind():
    payload = request.get_json(silent=True)
    if not isinstance(payload, dict):
        return "Error: invalid JSON", 400

    speed = parse_measure(payload, "speed", "wind")
    if speed is None:
        return "Error: invalid speed", 400

    store_readings({"wind": speed})
    return "OK", 200


@app.route("/api/status", methods=["GET"])
def get_status():
    db = get_db()
    timestamp = now_ms()
    result = {}

    for metric in METRICS:
        latest = db.execute(
            "SELECT value, ts_ms FROM readings WHERE metric = ? ORDER BY ts_ms DESC LIMIT 1",
            (metric,),
        ).fetchone()

        if latest is None:
            value, age_seconds = None, None
        else:
            value = latest[0]
            age_seconds = max(0, (timestamp - latest[1]) // 1000)

        result[metric] = {
            "value": value,
            "age_s": age_seconds,
            "expired": age_seconds is None or age_seconds > EXPIRY_SECONDS,
            "stats": build_stats_for_measure(db, metric, timestamp),
            "trend_3h": build_trend(db, metric, timestamp),
        }

    return jsonify(result)


@app.route("/api/history", methods=["GET"])
def get_history():
    period = request.args.get("period")
    if period not in HISTORY_PERIODS:
        return "Error: invalid period", 400

    span, bucket = HISTORY_PERIODS[period]
    now_s = now_ms() // 1000
    start = (now_s - span) // bucket * bucket
    times = list(range(start, now_s // bucket * bucket + bucket, bucket))
    index_by_time = {t: i for i, t in enumerate(times)}

    db = get_db()
    series = {}

    for metric in METRICS:
        # Buckets with no rows stay null, so outages render as gaps.
        averages = [None] * len(times)
        minimums = [None] * len(times)
        maximums = [None] * len(times)

        rows = db.execute(
            """
            SELECT minute_ts / :bucket * :bucket AS bucket_ts,
                   SUM(sum) / SUM(n), MIN(min), MAX(max)
            FROM readings_1m
            WHERE metric = :metric AND minute_ts >= :start
            GROUP BY bucket_ts
            """,
            {"bucket": bucket, "metric": metric, "start": start},
        )
        for bucket_ts, average, minimum, maximum in rows:
            i = index_by_time.get(bucket_ts)
            if i is not None:
                averages[i], minimums[i], maximums[i] = average, minimum, maximum

        series[metric] = {"avg": averages, "min": minimums, "max": maximums}

    return jsonify({"period": period, "interval_s": bucket, "t": times, "series": series})


if __name__ == "__main__":
    init_db()
    # Only nginx, on the same machine, needs to reach the proxy. A second station
    # runs another copy with its own WEATHER_PORT and WEATHER_DB_PATH.
    app.run(host="127.0.0.1", port=int(os.environ.get("WEATHER_PORT", "5000")))
