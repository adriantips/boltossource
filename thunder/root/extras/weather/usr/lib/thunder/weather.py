#!/usr/bin/python3 -I
# The weather, from open-meteo.com. "find NAME" lists places, "at LAT LON C|F" prints the forecast. Tabs between things.
import json, sys, urllib.parse, urllib.request
def N_(s): return s
SAY = {0: (N_('Clear'), 'clear'), 1: (N_('Mostly clear'), 'few-clouds'), 2: (N_('Some clouds'), 'few-clouds'), 3: (N_('Cloudy'), 'overcast'), 45: (N_('Fog'), 'fog'), 48: (N_('Freezing fog'), 'fog'), 51: (N_('Drizzle'), 'showers-scattered'), 53: ('Drizzle', 'showers-scattered'), 55: ('Drizzle', 'showers'), 56: (N_('Freezing drizzle'), 'freezing-rain'), 57: ('Freezing drizzle', 'freezing-rain'),
       61: (N_('Light rain'), 'showers-scattered'), 63: (N_('Rain'), 'showers'), 65: (N_('Heavy rain'), 'showers'), 66: (N_('Freezing rain'), 'freezing-rain'), 67: ('Freezing rain', 'freezing-rain'), 71: (N_('Light snow'), 'snow-scattered'), 73: (N_('Snow'), 'snow'), 75: (N_('Heavy snow'), 'snow'), 77: ('Snow', 'snow'), 80: (N_('Showers'), 'showers-scattered'), 81: ('Showers', 'showers'), 82: (N_('Heavy showers'), 'showers'), 85: (N_('Snow showers'), 'snow'), 86: ('Snow showers', 'snow'), 95: (N_('Thunderstorm'), 'storm'), 96: (N_('Thunder and hail'), 'storm'), 99: ('Thunder and hail', 'storm')}
def get(host, path, **q):
    with urllib.request.urlopen(f'https://{host}.open-meteo.com/v1/{path}?' + urllib.parse.urlencode(q), timeout=20) as r: return json.load(r)
def say(code, day=1):
    t, i = SAY.get(int(code or 0), ('', 'none-available'))
    return t, 'weather-' + i + ('-night' if not day and i in ('clear', 'few-clouds') else '')
def n(v): return '?' if v is None else str(round(v))
def row(*a): print(*(str(x).replace('\t', ' ') for x in a), sep='\t')
def main(a):
    if a[0] == 'find':
        for p in get('geocoding-api', 'search', name=a[1], count=8, language='en').get('results', []): row(p['name'], ', '.join(x for x in (p.get('admin1'), p.get('country')) if x), p['latitude'], p['longitude'])
        return
    d = get('api', 'forecast', latitude=float(a[1]), longitude=float(a[2]), timezone='auto', forecast_days=7, temperature_unit='fahrenheit' if a[3] == 'F' else 'celsius', wind_speed_unit='mph' if a[3] == 'F' else 'kmh',
            current='temperature_2m,apparent_temperature,relative_humidity_2m,wind_speed_10m,weather_code,is_day', hourly='temperature_2m,weather_code,precipitation_probability,is_day', daily='weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset')
    c, h, y = d['current'], d['hourly'], d['daily']; t, i = say(c['weather_code'], c['is_day'])
    row('now', n(c['temperature_2m']), n(c['apparent_temperature']), t, i, n(c['relative_humidity_2m']), n(c['wind_speed_10m']) + (' mph' if a[3] == 'F' else ' km/h'), y['sunrise'][0][11:], y['sunset'][0][11:])
    k = next((k for k, x in enumerate(h['time']) if x[:13] >= c['time'][:13]), 0)
    for k in range(k, min(k + 24, len(h['time']))): row('hour', h['time'][k][11:], n(h['temperature_2m'][k]), say(h['weather_code'][k], h['is_day'][k])[1], n(h['precipitation_probability'][k]))
    for k, x in enumerate(y['time']): row('day', x, n(y['temperature_2m_min'][k]), n(y['temperature_2m_max'][k]), *say(y['weather_code'][k]), n(y['precipitation_probability_max'][k]))
try: main(sys.argv[1:])
except Exception as e: print('fail', N_("Couldn't reach the weather service. Is the network connected?"), sep='\t'); print(e, file=sys.stderr); sys.exit(1)
