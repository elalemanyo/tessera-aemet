# Changelog

## 0.2.1
- A warnings sensor that is unavailable or unknown now shows "No data from the sensor" with a grey shield, on the
  tile, the card and the screensaver, instead of "No warnings".
- Up to four rain tiles of different weather entities on one page; they no longer push each other out and ask Home
  Assistant for the forecast again and again.
- The rain tile counts only the hours the forecast has: "No rain in 4 h" when four are left, "Forecast out of date"
  when none are, and the chart's base line stops where the forecast does.
- The warnings script skips a malformed file or an area without a polygon instead of stopping.

## 0.2.0
- The warnings sensor comes with the plugin: `homeassistant/aemet_warnings.py` and the README's few lines of YAML make
  it from AEMET's public feed, no key needed. Home Assistant's MeteoAlarm sensor works as well.
- The rain tile fits from 1 x 1, so it can stand on screens of one column (the 4.3 inches standing up).
- On a narrow tile a line says less rather than being cut: the time alone, or without the level the colour shows.
- Two rain tiles may show two different weather entities.

## 0.1.5
- The warnings tile as a banner: the outlined triangle alone in the level's colour, no disc, as deep as it must be to
  read on the card (a warm amber on yellow); the shield the same way while there is none.
- The level's words and icons in the list take that colour too, instead of black, on a tile and on the card.

## 0.1.4
- AEMET's own colours: yellow, orange and red are now clearly three colours (orange was amber before).
- Shorter times: "tomorrow 20:40 – 02:40", and on a one-row tile only "from" or "until", so the line fits.
- The rain tile says how much falls in the hours it shows; on one row the chart takes the room of the hour labels.
- The screensaver shows the strongest of three warnings, and a cut description ends in "...".

## 0.1.3
- The warning as a sign: a solid circle in the level's colour with the triangle in a dark or light ink that reads on it, on the tile and in standby. A solid green shield while there is none.

## 0.1.2
- The warnings tile colours its whole card in the warning's level (yellow, orange, red), with the card's rounded corners.
- A warning triangle on the tile and the screensaver, and for coastal warnings instead of a drop.

## 0.1.1
- A warning icon (a cloud with a warning sign) for the plugin, and a warning triangle for a warning of another kind.

## 0.1.0
- First version: a tile of AEMET's weather warnings (avisos) in their colours, with a card of every warning.
- A tile of the rain of the coming hours, from the hourly forecast of a weather entity.
- A screensaver step that shows a warning large while one is in force.
