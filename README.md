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

## Set up

1. Have a warnings entity in Home Assistant (see "The warnings sensor" below), and a weather entity with an hourly
   forecast, such as the AEMET integration's `weather.aemet`.
2. Add the plugin to a screen in Tessera. The screen builds once.
3. In Layout, place the **Weather warnings** tile from the library's Plugins group and choose your warnings entity.
4. Place the **Rain, coming hours** tile, choose your weather entity, and in the inspector choose how many hours it
   shows.
5. For the screensaver, open the screen's Screensaver settings, add the **Weather warning** step above the clock, and
   choose the same warnings entity. It shows only while a warning is in force; otherwise the next step shows.

## The warnings sensor

The tile reads either of two kinds of entity.

**A sensor with a list of warnings** (best: up to three warnings, AEMET's own phenomena). Its state is the strongest
level now (`none`, `yellow`, `orange` or `red`), and its attribute `warnings` is a list, the strongest first:

```yaml
state: yellow
attributes:
  zone: Litoral de Málaga
  description: Viento del oeste fuerza 7, olas de 3 a 4 metros.
  warnings:
    - level: yellow           # yellow, orange or red (amarillo, naranja, rojo also work)
      phenomenon: CO          # AEMET's code: VI wind, CO coastal, PR rain, TO storms, NE snow, AT heat, BT cold,
                              # NI fog, AL avalanches, VS and PO dust, RM rissaga, IN fire risk
      onset: "2026-12-18T12:00:00+01:00"
      expires: "2026-12-18T23:59:00+01:00"
```

A `command_line` sensor that reads AEMET's public CAP feed (`https://www.aemet.es/es/eltiempo/prediccion/avisos/rss`)
and prints this JSON works well, with `json_attributes: [zone, description, warnings]` and a `scan_interval` of 900.

**Home Assistant's MeteoAlarm binary sensor** (`binary_sensor.meteoalarm`). It knows one warning at a time: the tile
reads its `awareness_level`, `awareness_type`, `onset` and `expires`.

## Good to know

- The rain tile asks Home Assistant for the hourly forecast (`weather.get_forecasts`) every half hour while it is on the
  glass. A weather entity without an hourly forecast shows "No forecast".
- An hour counts as wet from 0.1 mm or a chance of 50 %. Ten millimetres or more in an hour shows in purple.
- A warning disappears from the tile on its own once its end has passed, even before the sensor updates.
- Times are the screen's own time zone.

## Credits

Based in part on [tessera-weather-warnings](https://github.com/hflocki/tessera-weather-warnings) by hflocki (MIT):
the warnings tile, its card and some of their drawing started from that plugin. The rain chart follows the bars of
[tessera-dwd-rain](https://github.com/hflocki/tessera-dwd-rain), by the same author.
