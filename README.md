# AEMET

Spain's official weather warnings (avisos) from AEMET in their colours, and the rain of the coming hours, on your
Tessera screen. Everything comes from Home Assistant: the plugin reaches no web service itself.

- **Weather warnings** tile: the strongest warning in force or to come, with its phenomenon (wind, coastal, rain,
  storms, heat, ...), its level (yellow, orange, red) and until when, the whole tile in the level's colour. From two
  rows high it lists up to three warnings with the words of the strongest. A green shield while there is none. A tap
  opens a card with every warning.
- **Rain, coming hours** tile: when the rain starts ("Rain from 15:00"), the highest chance, and a bar per hour for the
  next 6, 12 or 24 hours (the chance as a soft column, the millimetres in front of it).
- **Weather warning** screensaver step: while a warning is in force, it shows large in standby, in its level's colour.

## Screenshots

On the 4-inch square screen (Guition ESP32-S3-4848S040), rendered with Tessera's preview bench:

| Warning, light | Warning, dark |
|---|---|
| ![A yellow coastal warning on a 2x1 tile](docs/warning-yellow-light.png) | ![The same warning in the dark look](docs/warning-yellow-dark.png) |

| Every warning (2x2) | The card a tap opens | The screensaver step |
|---|---|---|
| ![Three warnings, red, orange and yellow, in a list](docs/warnings-list-light.png) | ![The warnings card](docs/card.png) | ![A warning large in standby](docs/screensaver.png) |

| Rain, light | Rain, dark |
|---|---|
| ![Rain of the next 12 hours as bars](docs/rain-light.png) | ![The same chart in the dark look](docs/rain-dark.png) |

## Set up

1. Have a warnings entity in Home Assistant ("The warnings sensor" below says how), and a weather entity with an
   hourly forecast, such as the AEMET integration's `weather.aemet`.
2. Add the plugin to a screen in Tessera. The screen builds once.
3. In Layout, place the **Weather warnings** tile from the library's Plugins group and choose your warnings entity.
4. Place the **Rain, coming hours** tile, choose your weather entity, and in the inspector choose how many hours it
   shows.
5. For the screensaver, open the screen's Screensaver settings, add the **Weather warning** step above the clock, and
   choose the same warnings entity. It shows only while a warning is in force; otherwise the next step shows.

## The warnings sensor

The warnings tile and the screensaver step read one of two kinds of entity.

### AEMET's warnings, with the script of this repository (recommended)

[`homeassistant/aemet_warnings.py`](homeassistant/aemet_warnings.py) reads AEMET's public warnings feed (no API key,
about 100 KB every 15 minutes) and keeps the warnings for your place, with AEMET's own phenomena and up to three at a
time. Coastal warnings (wind and waves at sea) count when the sea zone lies within 5 km.

1. Copy `aemet_warnings.py` into your Home Assistant configuration folder (beside `configuration.yaml`).
2. Add this sensor to `configuration.yaml` and restart Home Assistant:

   ```yaml
   command_line:
     - sensor:
         name: AEMET warnings
         unique_id: aemet_warnings
         command: "python3 /config/aemet_warnings.py {{ state_attr('zone.home', 'latitude') }} {{ state_attr('zone.home', 'longitude') }} --lang es"
         value_template: "{{ value_json.level }}"
         json_attributes: [summary, zone, event, description, instruction, onset, expires, warnings]
         scan_interval: 900
         command_timeout: 60
   ```

3. Choose `sensor.aemet_warnings` on the tile and on the screensaver step.

`--lang en` gives AEMET's English event names; AEMET writes the descriptions in Spanish either way. `--coast-km 10`
widens the reach of coastal warnings. The sensor's state is the strongest level now (`none`, `yellow`, `orange` or
`red`), and its attribute `warnings` a list, the strongest first:

```yaml
state: yellow
attributes:
  zone: Litoral de Málaga
  description: Viento del oeste con intervalos de 50 a 60 km/h (fuerza 7).
  warnings:
    - level: yellow           # yellow, orange or red (amarillo, naranja, rojo also work)
      phenomenon: CO          # AEMET's code: VI wind, CO coastal, PR rain, TO storms, NE snow, AT heat, BT cold,
                              # NI fog, AL avalanches, VS and PO dust, RM rissaga, IN fire risk
      onset: "2026-12-18T12:00:00+01:00"
      expires: "2026-12-18T23:59:00+01:00"
```

Any sensor of this shape works, made however you like.

### Home Assistant's MeteoAlarm integration

The [MeteoAlarm](https://www.home-assistant.io/integrations/meteoalarm/) integration (Spain and most of Europe) makes
`binary_sensor.meteoalarm`. It knows one warning at a time: the tile reads its `awareness_level`, `awareness_type`,
`onset`, `expires` and `description`.

## Good to know

- The rain tile asks Home Assistant for the hourly forecast (`weather.get_forecasts`) every half hour while it is on the
  glass. A weather entity without an hourly forecast shows "No forecast".
- An hour counts as wet from 0.1 mm or a chance of 50 %. Ten millimetres or more in an hour shows in purple.
- A warning disappears from the tile on its own once its end has passed, even before the sensor updates.
- Times are the screen's own time zone.
- Tessera sends a screen at most 48 bytes of a text, so a longer description ends in "...".
- Up to four rain tiles on one page may show four different weather entities. A fifth says "Too many rain tiles"
  instead of asking Home Assistant again and again.
- An hour the forecast does not have never counts as dry: a forecast with four hours left says "No rain in 4 h", and
  one whose hours have all passed (Home Assistant has not answered for a while) says "Forecast out of date".
- While the warnings sensor is unavailable or unknown (the script failed, Home Assistant restarts) the tile, the card
  and the screensaver say "No data from the sensor" with a grey shield, never "No warnings".

## Credits

Based in part on [tessera-weather-warnings](https://github.com/hflocki/tessera-weather-warnings) by hflocki (MIT):
the warnings tile, its card and some of their drawing started from that plugin. The rain chart follows the bars of
[tessera-dwd-rain](https://github.com/hflocki/tessera-dwd-rain), by the same author.
