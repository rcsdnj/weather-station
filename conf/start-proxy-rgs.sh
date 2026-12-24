#!/bin/bash
# Proxy for rgs-station.duckdns.org: the same code and venv as the main
# station, with its own port and database.
cd /root/estacao
source venv/bin/activate
export WEATHER_PORT=5001
export WEATHER_DB_PATH=/root/rgs-station/weather.db
exec python app.py
