#pragma once
#include <cstdint>
#include "esphome/core/component.h"
#include "esphome/components/smart_display/plugin_api.h"

namespace esphome::aemet {

// What a warning is about, from AEMET's phenomenon code ("VI", "CO") or MeteoAlarm's awareness type ("1; Wind").
enum class Kind : uint8_t { OTHER, WIND, COASTAL, RAIN, STORM, SNOW, HEAT, COLD, FOG, AVALANCHE, DUST, RISSAGA, FIRE, FLOOD };

// One warning as a tile, the card and the screensaver draw it: its level from 1 (yellow) to 3 (red), what it is about,
// and when it starts and ends (seconds since 1970, 0 when not known).
struct Warning {
  int level = 0;
  Kind kind = Kind::OTHER;
  uint32_t from = 0, to = 0;
};

// The warnings of a warnings entity, read from what the app sends a tile or the screensaver (the manifest's attributes
// and fields): the README's sensor with its list `warnings`, or MeteoAlarm's binary sensor with one warning.
struct Warnings {
  static constexpr int MAX = 3;
  Warning list[MAX];
  int count = 0;               // in force or to come, the strongest first
  bool chosen = false;         // the entity sends a state at all
  char description[52]{};      // the words of the strongest warning, as the attribute holds them (cut at 48 bytes)
  char zone[52]{};             // where it holds

  void read(JsonObjectConst data);
  // Drops the warnings that are over (their end lies in the past); `now` 0 keeps every one.
  void drop_ended(uint32_t now);
};

// The hourly forecast of one weather entity, as the app answered weather.get_forecasts.
struct Forecast {
  static constexpr int MAX = 48;
  char entity[64]{};
  uint32_t asked = 0;          // the question it waits for (tessera::send), 0 for none
  uint32_t asked_at = 0;       // when it was asked last, on the screen's clock
  uint32_t start = 0;          // when the first hour starts
  int count = 0;
  bool ok = false, failed = false;
  float rain[MAX]{};           // mm in that hour
  int8_t chance[MAX]{};        // percent, -1 for not known
};

class Aemet : public Component, public tessera::Plugin {
 public:
  void setup() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void on_message(JsonObjectConst message) override;

  // The forecast of a weather entity: asked again when it is older than half an hour, after a failure a little sooner.
  // Kept for two entities, so two rain tiles of different places do not ask each other's away.
  const Forecast &forecast(const char *entity, uint32_t now);

  // The warnings the tile last read, for the card it opens.
  Warnings shown;

 protected:
  // Two weather entities at a time (two rain tiles of different places); a third takes the slot used longest ago.
  static constexpr int SLOTS = 2;
  Forecast forecasts_[SLOTS];
  uint32_t used_[SLOTS]{};
  Forecast none_;
};

}  // namespace esphome::aemet
