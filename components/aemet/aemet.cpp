#include "aemet.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace esphome::aemet {

using tessera::Font;
using tessera::Tone;
namespace ui = tessera::ui;

static constexpr uint32_t HOUR = 3600;
static constexpr uint32_t FRESH_S = 1800;      // a forecast is asked again after half an hour
static constexpr uint32_t RETRY_S = 300;       // and five minutes after it failed
static constexpr uint32_t ANSWER_S = 60;       // an answer that takes longer than this is taken as lost
static constexpr float WET_MM = 0.1f;          // an hour with this much rain or more is wet
static constexpr int WET_CHANCE = 50;          // and so is one with this chance of rain or more
static constexpr int MAX_BARS = 24;

static constexpr uint32_t ICON_SHIELD = 0xF0498;
static constexpr uint32_t ICON_WARNING = 0xF002A;  // alert-outline, a warning triangle
static constexpr uint32_t ICON_RAINY = 0xF0597;
static constexpr uint32_t ICON_POURING = 0xF0596;
static constexpr uint32_t ICON_CLOUDY = 0xF0595;  // weather-partly-cloudy

// ---- Small drawing helpers ----------------------------------------------------------------------------------------

static void place(lv_obj_t *obj, int x, int y, int w, int h) {
  lv_obj_set_size(obj, std::max(1, w), std::max(1, h));
  lv_obj_set_pos(obj, x, y);
}

// Shows or hides a part: an empty part is hidden rather than left somewhere, so it never lies outside the tile.
static void show(lv_obj_t *obj, bool visible) {
  if (!obj) return;
  if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN) == visible) {
    if (visible) lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
  }
}

// A fill opacity, written only when it differs: a write redraws the object, so not on every tick.
static void set_bg_opa(lv_obj_t *obj, lv_opa_t opa) {
  if (lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) != opa) lv_obj_set_style_bg_opa(obj, opa, 0);
}
static void set_opa(lv_obj_t *obj, lv_opa_t opa) {
  if (lv_obj_get_style_opa(obj, LV_PART_MAIN) != opa) lv_obj_set_style_opa(obj, opa, 0);
}

// A label inside a circle: a child of it, so the two are one part, centred in it.
static void inside(lv_obj_t *circle, lv_obj_t *label, int w, int h) {
  lv_obj_set_style_pad_all(circle, 0, 0);
  lv_obj_remove_flag(circle, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(label, std::max(1, w), std::max(1, h));
  lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
}

static lv_obj_t *circle(lv_obj_t *parent) {
  lv_obj_t *c = ui::block(parent, theme::TRACK);
  lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
  return c;
}

// A colour's luminance and the WCAG contrast of two: amber words on the light look's white card fall under what a
// person reads, so there they take the ink instead; on the dark look they keep their colour.
static float luminance(lv_color_t c) {
  auto channel = [](uint8_t v) {
    const float s = v / 255.0f;
    return s <= 0.03928f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
  };
  return 0.2126f * channel(c.red) + 0.7152f * channel(c.green) + 0.0722f * channel(c.blue);
}
static float contrast(lv_color_t a, lv_color_t b) {
  const float x = luminance(a), y = luminance(b);
  return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}

// A colour as deep as it must be to read on the card under it: the colour itself where it reads, else mixed with the
// screen's ink step by step (a deep amber on the light look's pastel yellow, the bright colour on the dark look's).
// `on_page`: what lies under it is the page, as on a card (which lies on the page's ground), not a tile's card.
static lv_color_t readable(lv_color_t c, bool on_page = false) {
  const lv_color_t ink = ui::color(theme::INK), ground = on_page ? ui::color(theme::PAGE) : ui::card_color();
  for (int mix = 0; mix <= 255; mix += 15) {
    const lv_color_t m = lv_color_mix(ink, c, mix);
    if (contrast(m, ground) >= 3.0f) return m;
  }
  return ink;
}

// A text colour, written only when it differs.
static void set_text_color(lv_obj_t *obj, lv_color_t c) {
  const lv_color_t was = lv_obj_get_style_text_color(obj, LV_PART_MAIN);
  if (was.red != c.red || was.green != c.green || was.blue != c.blue) lv_obj_set_style_text_color(obj, c, 0);
}

// The colour of a level, as AEMET draws it, in both looks: 1 yellow, 2 orange, 3 red (alert). Home Assistant's busy
// tone is amber, too near the yellow, so yellow and orange take the screen's pure yellow and orange roles.
static void level_colour(int level, theme::Role normal, Tone &tone, theme::Role &role) {
  tone = Tone::NORMAL;
  role = normal;
  switch (level) {
    case 1: role = theme::PRIDE_YELLOW; break;
    case 2: role = theme::PRIDE_ORANGE; break;
    case 3: tone = Tone::ALERT; break;
    default: break;
  }
}

static void paint_level(lv_obj_t *obj, int level, bool fill, theme::Role normal, bool on_page = false) {
  Tone tone;
  theme::Role role;
  level_colour(level, normal, tone, role);
  // A word or an icon of yellow takes the amber: pure yellow deepens to olive on a light ground, amber to a warm brown.
  if (!fill && level == 1) role = theme::MARK_AMBER;
  if (fill) {
    ui::set_fill(obj, tone, role);
  } else {
    set_text_color(obj, readable(ui::tone_color(tone, role), on_page));
  }
}

// A sign: a solid circle in a tone's colour, and its icon in whichever of the screen's inks reads best on it (the
// instrument's dark ink on amber, as a road sign; the light ink on red). Every colour a theme role, in both looks.
static void paint_sign(lv_obj_t *circle, lv_obj_t *icon, uint32_t codepoint, Tone tone, theme::Role role) {
  ui::set_fill(circle, tone, role);
  set_bg_opa(circle, LV_OPA_COVER);
  ui::set_text(icon, ui::icon(codepoint));
  const lv_color_t fill = ui::tone_color(tone, role);
  theme::Role best = theme::INK;
  for (theme::Role ink : {theme::INSTRUMENT, theme::ON_ACCENT, theme::INK})
    if (contrast(ui::color(ink), fill) > contrast(ui::color(best), fill)) best = ink;
  ui::set_color(icon, best);
}

// A mark, as a banner draws it: no disc, the outlined icon alone in its colour as deep as the card needs.
static void paint_mark(lv_obj_t *circle, lv_obj_t *icon, uint32_t codepoint, Tone tone, theme::Role role,
                       bool on_page = false) {
  set_bg_opa(circle, LV_OPA_TRANSP);
  ui::set_text(icon, ui::icon(codepoint));
  set_text_color(icon, readable(ui::tone_color(tone, role), on_page));
}

static void paint_warning_mark(lv_obj_t *circle, lv_obj_t *icon, int level) {
  Tone tone;
  theme::Role role;
  level_colour(level, theme::TRACK, tone, role);
  if (level == 1) role = theme::MARK_AMBER;  // as paint_level's words
  paint_mark(circle, icon, ICON_WARNING, tone, role);
}

static void paint_warning_sign(lv_obj_t *circle, lv_obj_t *icon, int level) {
  Tone tone;
  theme::Role role;
  level_colour(level, theme::TRACK, tone, role);
  paint_sign(circle, icon, ICON_WARNING, tone, role);
}

// ---- Reading the values -------------------------------------------------------------------------------------------

static bool known(const char *s) {
  return s && *s && strcmp(s, "unknown") != 0 && strcmp(s, "unavailable") != 0 && strcmp(s, "None") != 0;
}

static bool has(const std::string &text, const char *word) { return text.find(word) != std::string::npos; }

static std::string lower(const char *s) {
  std::string out = s ? s : "";
  for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// A level by its words, in English or Spanish ("yellow", "Amarillo", MeteoAlarm's "2; yellow; Moderate"): 1 to 3, 0
// for none (green, "none", "off").
static int level_of(const char *text) {
  const std::string t = lower(text);
  if (has(t, "red") || has(t, "rojo")) return 3;
  if (has(t, "orange") || has(t, "naranja")) return 2;
  if (has(t, "yellow") || has(t, "amarillo")) return 1;
  return 0;
}

// What a warning is about: AEMET's phenomenon code ("VI", "CO", ...) or MeteoAlarm's awareness type ("7; coastalevent").
static Kind kind_of(const char *text) {
  if (!text || !*text) return Kind::OTHER;
  if (std::isdigit(static_cast<unsigned char>(*text))) {
    switch (atoi(text)) {
      case 1: return Kind::WIND;
      case 2: return Kind::SNOW;
      case 3: return Kind::STORM;
      case 4: return Kind::FOG;
      case 5: return Kind::HEAT;
      case 6: return Kind::COLD;
      case 7: return Kind::COASTAL;
      case 8: return Kind::FIRE;
      case 9: return Kind::AVALANCHE;
      case 10: return Kind::RAIN;
      case 12: case 13: return Kind::FLOOD;
      default: return Kind::OTHER;
    }
  }
  struct Code { const char *code; Kind kind; };
  static const Code CODES[] = {{"VI", Kind::WIND}, {"CO", Kind::COASTAL}, {"PR", Kind::RAIN},    {"TO", Kind::STORM},
                               {"NE", Kind::SNOW}, {"AT", Kind::HEAT},    {"BT", Kind::COLD},    {"NI", Kind::FOG},
                               {"AL", Kind::AVALANCHE}, {"VS", Kind::DUST}, {"PO", Kind::DUST}, {"RM", Kind::RISSAGA},
                               {"IN", Kind::FIRE}};
  for (const Code &c : CODES)
    if (strncasecmp(text, c.code, 2) == 0 && (text[2] == '\0' || text[2] == ';')) return c.kind;
  return Kind::OTHER;
}

static const char *kind_key(Kind k) {
  switch (k) {
    case Kind::WIND: return "kind_wind";
    case Kind::COASTAL: return "kind_coastal";
    case Kind::RAIN: return "kind_rain";
    case Kind::STORM: return "kind_storm";
    case Kind::SNOW: return "kind_snow";
    case Kind::HEAT: return "kind_heat";
    case Kind::COLD: return "kind_cold";
    case Kind::FOG: return "kind_fog";
    case Kind::AVALANCHE: return "kind_avalanche";
    case Kind::DUST: return "kind_dust";
    case Kind::RISSAGA: return "kind_rissaga";
    case Kind::FIRE: return "kind_fire";
    case Kind::FLOOD: return "kind_flood";
    default: return "kind_other";
  }
}

// The icon of a phenomenon, from Tessera's set.
static uint32_t kind_icon(Kind k) {
  switch (k) {
    case Kind::WIND: return 0xF059D;       // weather-windy
    case Kind::COASTAL: return ICON_WARNING;  // the set has no waves
    case Kind::RAIN: return ICON_POURING;  // weather-pouring
    case Kind::STORM: return 0xF0593;      // weather-lightning
    case Kind::SNOW: return 0xF0598;       // weather-snowy
    case Kind::HEAT: return 0xF050F;       // thermometer
    case Kind::COLD: return 0xF0717;       // snowflake
    case Kind::FOG: return 0xF0591;        // weather-fog
    case Kind::DUST: return 0xF0591;       // weather-fog
    case Kind::RISSAGA: return ICON_WARNING;
    case Kind::FIRE: return 0xF0238;       // fire
    case Kind::FLOOD: return 0xF1502;      // water-alert
    default: return ICON_WARNING;
  }
}

static const char *level_key(int level) { return level >= 3 ? "level_3" : level == 2 ? "level_2" : "level_1"; }

// Days since 1970 of a civil date (Howard Hinnant's days_from_civil).
static int32_t civil_days(int year, unsigned month, unsigned day) {
  year -= month <= 2;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  return era * 146097 + static_cast<int32_t>(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}

// "2026-12-18T12:00:00+01:00", with a space or "Z": seconds since 1970; 0 for anything else. MeteoAlarm's onset and
// expires come as text (their names say no moment), so the plugin reads them itself.
static uint32_t parse_time(const char *text) {
  if (!text) return 0;
  const std::string t = text;
  int y, mo, d, h = 0, mi = 0, s = 0;
  if (sscanf(t.c_str(), "%4d-%2d-%2d", &y, &mo, &d) != 3 || mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
  if (t.size() >= 16) sscanf(t.c_str() + 11, "%2d:%2d", &h, &mi);
  if (t.size() >= 19 && t[16] == ':') sscanf(t.c_str() + 17, "%2d", &s);
  long offset = 0;
  const size_t zone = t.find_first_of("+-Z", 19);
  if (zone != std::string::npos && t[zone] != 'Z') {
    int oh = 0, om = 0;
    sscanf(t.c_str() + zone + 1, "%2d:%2d", &oh, &om);
    offset = (oh * 60L + om) * 60L * (t[zone] == '-' ? -1 : 1);
  }
  const long long v = static_cast<long long>(civil_days(y, mo, d)) * 86400 + h * 3600 + mi * 60 + s - offset;
  return v > 0 ? static_cast<uint32_t>(v) : 0;
}

void Warnings::read(JsonObjectConst data) {
  count = 0;
  description[0] = zone[0] = '\0';
  const char *state = data["state"] | "";
  source = data["state"].isNull() ? Source::NONE : known(state) ? Source::OK : Source::NO_DATA;
  // A state that says nothing says nothing of the warnings either: what attributes are left are from before.
  if (source != Source::OK) return;
  JsonObjectConst a = data["attributes"];
  // The README's sensor: up to three warnings out of its list, the strongest first.
  static const char *const FIELDS[MAX][4] = {{"w1_level", "w1_kind", "w1_from", "w1_to"},
                                             {"w2_level", "w2_kind", "w2_from", "w2_to"},
                                             {"w3_level", "w3_kind", "w3_from", "w3_to"}};
  for (const auto &f : FIELDS) {
    const int level = level_of(a[f[0]] | "");
    if (level <= 0 || count >= MAX) continue;
    list[count++] = {level, kind_of(a[f[1]] | ""), a[f[2]] | 0u, a[f[3]] | 0u};
  }
  // MeteoAlarm's binary sensor (or a sensor without the list): one warning from its own attributes, while it warns.
  if (count == 0 && known(state) && (strcmp(state, "on") == 0 || level_of(state) > 0)) {
    int level = level_of(a["awareness_level"] | "");
    if (level <= 0) level = std::max(1, level_of(state));
    list[count++] = {level, kind_of(a["awareness_type"] | ""), parse_time(a["onset"] | ""), parse_time(a["expires"] | "")};
  }
  // The strongest first, keeping the order of equal ones.
  for (int i = 1; i < count; ++i) {
    Warning w = list[i];
    int j = i;
    for (; j > 0 && w.level > list[j - 1].level; --j) list[j] = list[j - 1];
    list[j] = w;
  }
  snprintf(description, sizeof description, "%s", known(a["description"] | "") ? (a["description"] | "") : "");
  // The app sends at most 48 bytes of a text: a description that long was cut, so it ends in an ellipsis, at a whole
  // letter (never in the middle of an accented one) and after the last whole word when there is one.
  size_t n = strlen(description);
  if (n >= 47) {
    while (n > 0 && (static_cast<unsigned char>(description[n - 1]) & 0xC0) == 0x80) --n;  // a letter's tail bytes
    if (n > 0 && (static_cast<unsigned char>(description[n - 1]) & 0x80)) --n;               // and its first byte
    size_t space = n;  // the last space before n (memrchr is glibc's alone)
    while (space > 0 && description[space - 1] != ' ') --space;
    if (space > 0 && space - 1 > 24) n = space - 1;
    snprintf(description + n, sizeof description - n, "...");
  }
  snprintf(zone, sizeof zone, "%s", known(a["zone"] | "") ? (a["zone"] | "") : "");
}

void Warnings::drop_ended(uint32_t now) {
  if (!now) return;
  int n = 0;
  for (int i = 0; i < count; ++i)
    if (!(list[i].to && list[i].to <= now)) list[n++] = list[i];
  count = n;
}

// The first of the texts that fits the width in the font, else the last (the shortest): a narrow tile says less
// rather than cutting a word in the middle.
static std::string first_fitting(std::initializer_list<std::string> texts, Font font, int width) {
  std::string last;
  for (const std::string &t : texts) {
    if (t.empty()) continue;
    if (ui::text_width(t, font) <= width) return t;
    last = t;
  }
  return last;
}

// ---- Times in words -----------------------------------------------------------------------------------------------

// "18:00" today, "tomorrow 06:00", else "Sun 20 Dec 06:00".
static std::string moment(const tessera::Plugin *plugin, uint32_t t) {
  if (!t) return "";
  const std::string clock = tessera::clock_text(t);
  const int32_t days = tessera::days_from_today(t);
  if (days == 0) return clock;
  if (days == 1) return tessera::fill(plugin->text("tomorrow"), "time", clock);
  return tessera::date_text(t) + " " + clock;
}

// When a warning holds. In full: "tomorrow 20:40 – 02:40" while it is to come (the end as a time alone when it ends
// within a day), "until 23:40" while it is in force. Brief, for a line of one row: "from tomorrow 20:40" or "until 23:40".
static std::string span(const tessera::Plugin *plugin, const Warning &w, uint32_t now, bool brief) {
  const bool to_come = w.from && (!now || w.from > now);
  if (to_come && w.to && !brief) {
    const bool short_end = w.to > w.from && w.to - w.from < 24 * HOUR;
    return moment(plugin, w.from) + " – " + (short_end ? tessera::clock_text(w.to) : moment(plugin, w.to));
  }
  if (to_come) return tessera::fill(plugin->text("from"), "time", moment(plugin, w.from));
  if (w.to) return tessera::fill(plugin->text("until"), "time", moment(plugin, w.to));
  return "";
}

// "Yellow · until 17:59".
static std::string level_and_span(const tessera::Plugin *plugin, const Warning &w, uint32_t now, bool brief = false) {
  const std::string when = span(plugin, w, now, brief);
  const std::string level = plugin->text(level_key(w.level));
  return when.empty() ? level : level + " · " + when;
}

// ---- A list of warnings -------------------------------------------------------------------------------------------

// Warnings one under the other, the strongest first: a bar in its level's colour, its icon and phenomenon in that
// colour, its level and when it holds, and under the first one its words. The card shows it over its room, a tile of
// two rows or more over the tile.
class WarningList {
 public:
  void create(lv_obj_t *parent, int gap, bool on_page = false) {
    on_page_ = on_page;
    title_h_ = ui::line_height(Font::TITLE);
    body_h_ = ui::line_height(Font::BODY);
    icon_h_ = ui::line_height(Font::ICON_SMALL);
    gap_ = gap;
    bar_w_ = ui::px(ui::large() ? 6 : 4);
    for (Entry &e : entries_) {
      e.bar = ui::block(parent, theme::TRACK);
      e.icon = ui::label(parent, Font::ICON_SMALL, theme::MUTED);
      e.headline = ui::label(parent, Font::TITLE, theme::INK);
      e.meta = ui::label(parent, Font::BODY, theme::MUTED);
      e.text = ui::text(parent, Font::BODY, theme::INK_SOFT);
    }
  }

  // The warnings of `w` in the box x0, y0, w, h; the other entries hidden.
  void paint(const tessera::Plugin *plugin, const Warnings &ws, int x0, int y0, int w, int h, uint32_t now) {
    const int head = std::max(title_h_, icon_h_);
    const int fits = std::max(1, (h + gap_) / (head + body_h_ + gap_));
    const int n = std::min(ws.count, fits);
    int y = y0;
    for (int i = 0; i < Warnings::MAX; ++i) {
      Entry &e = entries_[i];
      if (i >= n) {
        for (lv_obj_t *part : {e.bar, e.icon, e.headline, e.meta, e.text}) show(part, false);
        continue;
      }
      for (lv_obj_t *part : {e.bar, e.icon, e.headline, e.meta}) show(part, true);
      const Warning &wa = ws.list[i];
      // The words of the strongest warning under it, in the lines the others leave.
      const int rest = h - (n - 1) * (head + body_h_ + gap_) - head - body_h_ - ui::px(4);
      const int x = x0 + bar_w_ + ui::px(10), tw = std::max(1, w - (x - x0));
      // As many lines as the words take (a little room for where a line breaks), at most three and what is left.
      const int needs = ws.description[0] ? (ui::text_width(ws.description, Font::BODY) * 11 / 10) / tw + 1 : 0;
      const int lines = i == 0 ? std::max(0, std::min({3, needs, rest / std::max(1, body_h_)})) : 0;
      const int text_h = lines * body_h_;
      const int eh = head + body_h_ + (text_h ? ui::px(4) + text_h : 0);
      place(e.bar, x0, y, bar_w_, eh);
      paint_level(e.bar, wa.level, true, theme::TRACK);
      place(e.icon, x, y + (head - icon_h_) / 2, icon_h_, icon_h_);
      ui::set_text(e.icon, ui::icon(kind_icon(wa.kind)));
      paint_level(e.icon, wa.level, false, theme::MUTED, on_page_);
      place(e.headline, x + icon_h_ + ui::px(8), y + (head - title_h_) / 2, tw - icon_h_ - ui::px(8), title_h_);
      ui::set_text(e.headline, plugin->text(kind_key(wa.kind)));
      ui::set_color(e.headline, theme::INK);
      place(e.meta, x, y + head, tw, body_h_);
      // As much as fits the line: the whole span, else the brief one, else without the level (the bar says it).
      ui::set_text(e.meta, first_fitting({level_and_span(plugin, wa, now), level_and_span(plugin, wa, now, true),
                                          span(plugin, wa, now, false), span(plugin, wa, now, true)},
                                         Font::BODY, tw));
      paint_level(e.meta, wa.level, false, theme::MUTED, on_page_);
      show(e.text, text_h > 0);
      if (text_h) {
        place(e.text, x, y + head + body_h_ + ui::px(4), tw, text_h);
        ui::set_text(e.text, ws.description);
        ui::set_color(e.text, theme::INK_SOFT);
      }
      y += eh + gap_;
    }
  }

 private:
  struct Entry {
    lv_obj_t *bar{}, *icon{}, *headline{}, *meta{}, *text{};
  };
  int title_h_ = 0, body_h_ = 0, icon_h_ = 0, gap_ = 0, bar_w_ = 0;
  bool on_page_ = false;
  Entry entries_[Warnings::MAX];
};

// Without a warning: a green shield, as all is well; a grey one while no sensor is chosen or it has no data, so a
// sensor that is away never looks like a quiet day.
static void paint_quiet(lv_obj_t *circle, lv_obj_t *icon, Source source, bool sign = false, bool on_page = false) {
  if (source == Source::OK) {
    if (sign) paint_sign(circle, icon, ICON_SHIELD, Tone::GOOD, theme::TRACK);
    else paint_mark(circle, icon, ICON_SHIELD, Tone::GOOD, theme::TRACK, on_page);
    return;
  }
  ui::set_fill(circle, Tone::NORMAL, theme::TRACK);
  set_bg_opa(circle, LV_OPA_60);
  ui::set_text(icon, ui::icon(ICON_SHIELD));
  ui::set_color(icon, theme::MUTED);
}

// The words beside the shield: "No warnings" only when the sensor said so.
static const char *quiet_key(Source source) {
  return source == Source::OK ? "none" : source == Source::NO_DATA ? "no_data" : "choose";
}

// ---- The warnings tile --------------------------------------------------------------------------------------------

// One row high: the strongest warning, its icon in a circle of its level's colour, its phenomenon, its level and until
// when, and how many more; the whole card in the level's colour. Two rows or more: every warning with the words of the
// strongest. Without a warning a green shield and "No warnings". A tap opens the card.
class WarningsTile : public tessera::Tile {
 public:
  explicit WarningsTile(Aemet *plugin) : plugin_(plugin) {}

  void create(const tessera::TileContext &c) override {
    width_ = c.width;
    height_ = c.height;
    tile_ = c.tile;
    snprintf(name_, sizeof name_, "%s", c.name && *c.name ? c.name : plugin_->text("warnings"));
    snprintf(entity_, sizeof entity_, "%s", c.entity ? c.entity : "");
    big_ = c.rows >= 2;

    title_h_ = ui::line_height(Font::TITLE);
    body_h_ = ui::line_height(Font::BODY);
    dia_ = std::min({ui::mm(12), height_ - ui::px(8), width_ / 3});
    dia_ = std::max(dia_, ui::line_height(Font::ICON_SMALL) + ui::px(8));
    if (big_) dia_ = std::max(dia_, std::min({ui::mm(16), height_ / 3, width_ / 2}));
    const bool big_icon = dia_ >= ui::line_height(Font::ICON) + ui::px(8);
    // No disc any more, as a banner: the place of the icon is as wide as the icon, nothing around it.
    dia_ = ui::line_height(big_icon ? Font::ICON : Font::ICON_SMALL);
    circle_ = circle(c.parent);
    icon_ = ui::label(circle_, big_icon ? Font::ICON : Font::ICON_SMALL, theme::MUTED);
    lv_obj_set_style_text_align(icon_, LV_TEXT_ALIGN_CENTER, 0);
    inside(circle_, icon_, dia_, ui::line_height(big_icon ? Font::ICON : Font::ICON_SMALL));
    title_ = ui::label(c.parent, Font::TITLE, theme::INK);
    sub_ = ui::label(c.parent, Font::BODY, theme::MUTED);
    if (big_) {
      for (lv_obj_t *l : {title_, sub_}) lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
      list_.create(c.parent, ui::px(ui::large() ? 12 : 8));
    }
    layout();
  }

  void on_state(JsonObjectConst data) override {
    warnings_.read(data);
    plugin_->shown = warnings_;
  }

  void on_tick(uint32_t now) override {
    Warnings ws = warnings_;
    ws.drop_ended(now);
    if (ws.count == 0) {
      if (big_) list_.paint(plugin_, ws, 0, 0, width_, height_, now);
      ui::set_card_color(tessera::CardColor::NONE);
      show(circle_, true);
      paint_quiet(circle_, icon_, ws.source);
      ui::set_text(title_, name_);
      ui::set_text(sub_, plugin_->text(quiet_key(ws.source)));
      ui::set_color(title_, theme::INK);
      ui::set_color(sub_, theme::MUTED);
      return;
    }
    const Warning &w = ws.list[0];
    // The whole card in the level's colour, with the card's own corners, in both looks.
    ui::set_card_color(w.level >= 3 ? tessera::CardColor::RED : w.level == 2 ? tessera::CardColor::ORANGE
                                                                             : tessera::CardColor::YELLOW);
    if (big_) {
      // The list takes the whole tile; the head of the quiet state stays empty.
      show(circle_, false);
      ui::set_text(title_, "");
      ui::set_text(sub_, "");
      list_.paint(plugin_, ws, 0, 0, width_, height_, now);
      return;
    }
    show(circle_, true);
    // As a banner: the outlined triangle alone, in the level's colour as deep as the card needs.
    paint_warning_mark(circle_, icon_, w.level);
    ui::set_text(title_, plugin_->text(kind_key(w.kind)));
    ui::set_color(title_, theme::INK);
    // As much as fits: the level, when and how many more; on a narrow tile when alone (the colour says the level).
    const std::string full = level_and_span(plugin_, w, now, true);
    const std::string more = ws.count > 1 ? " · " + tessera::format(plugin_->text("more"), ws.count - 1) : "";
    const std::string when = span(plugin_, w, now, true);
    ui::set_text(sub_, first_fitting({full + more, full, when + more, when, std::string(plugin_->text(level_key(w.level)))},
                                     Font::BODY, sub_w_));
    ui::set_color(sub_, theme::INK_SOFT);
  }

  void on_theme() override { on_tick(tessera::epoch()); }

  void on_tap() override {
    plugin_->shown = warnings_;
    tessera::open_card(plugin_->plugin_id(), "warnings", entity_, tile_);
  }

 private:
  // One row: the circle at the left, the two lines beside it. Larger: the circle and the two lines centred.
  void layout() {
    if (!big_) {
      const int cy = height_ / 2, x = dia_ + ui::px(ui::large() ? 16 : 12), w = width_ - x;
      place(circle_, 0, cy - dia_ / 2, dia_, dia_);
      place(title_, x, cy - (title_h_ + body_h_) / 2, w, title_h_);
      place(sub_, x, cy - (title_h_ + body_h_) / 2 + title_h_, w, body_h_);
      sub_w_ = w;
      return;
    }
    const int gap = ui::px(8);
    int y = std::max(0, (height_ - (dia_ + gap + title_h_ + body_h_)) / 2);
    place(circle_, (width_ - dia_) / 2, y, dia_, dia_);
    y += dia_ + gap;
    place(title_, 0, y, width_, title_h_);
    place(sub_, 0, y + title_h_, width_, body_h_);
    sub_w_ = width_;
  }

  Aemet *plugin_;
  Warnings warnings_;
  char name_[48]{}, entity_[64]{};
  int width_ = 0, height_ = 0, tile_ = -1, dia_ = 0, title_h_ = 0, body_h_ = 0, sub_w_ = 0;
  bool big_ = false;
  lv_obj_t *circle_{}, *icon_{}, *title_{}, *sub_{};
  WarningList list_;
};

// ---- The warnings card --------------------------------------------------------------------------------------------

// Every warning with the words of the strongest, and where they hold at the bottom. Without a warning in force the
// green shield and "No warnings", centred.
class WarningsCard : public tessera::Card {
 public:
  explicit WarningsCard(Aemet *plugin) : plugin_(plugin) {}

  void open(const tessera::CardContext &c) override {
    width_ = c.width;
    height_ = c.height;
    warnings_ = plugin_->shown;
    gap_ = ui::px(ui::large() ? 16 : 10);
    body_h_ = ui::line_height(Font::BODY);
    list_.create(c.parent, gap_, true);
    const int icon_h = ui::line_height(Font::ICON);
    dia_ = icon_h + ui::px(16);
    circle_ = circle(c.parent);
    icon_ = ui::label(circle_, Font::ICON, theme::MUTED);
    lv_obj_set_style_text_align(icon_, LV_TEXT_ALIGN_CENTER, 0);
    inside(circle_, icon_, dia_, icon_h);
    note_h_ = ui::line_height(Font::BODY_LARGE);
    note_ = ui::label(c.parent, Font::BODY_LARGE, theme::MUTED);
    lv_obj_set_style_text_align(note_, LV_TEXT_ALIGN_CENTER, 0);
    zone_ = ui::label(c.parent, Font::BODY, theme::MUTED);
    place(zone_, 0, height_ - body_h_, width_, body_h_);
    on_tick(tessera::epoch());
  }

  void on_state(JsonObjectConst data) override { warnings_.read(data); }

  void on_tick(uint32_t now) override {
    Warnings ws = warnings_;
    ws.drop_ended(now);
    ui::set_text(zone_, ws.zone);
    ui::set_color(zone_, theme::MUTED);
    const int room = height_ - (ws.zone[0] ? body_h_ + gap_ : 0);
    const bool quiet = ws.count == 0;
    show(circle_, quiet);
    show(note_, quiet);
    list_.paint(plugin_, ws, 0, 0, width_, room, now);
    if (!quiet) return;
    paint_quiet(circle_, icon_, ws.source, false, true);
    ui::set_text(note_, plugin_->text(quiet_key(ws.source)));
    const int y = std::max(0, (room - dia_ - ui::px(10) - note_h_) / 2);
    place(circle_, (width_ - dia_) / 2, y, dia_, dia_);
    place(note_, 0, y + dia_ + ui::px(10), width_, note_h_);
  }

  void on_theme() override { on_tick(tessera::epoch()); }

 private:
  Aemet *plugin_;
  Warnings warnings_;
  int width_ = 0, height_ = 0, gap_ = 0, dia_ = 0, note_h_ = 0, body_h_ = 0;
  WarningList list_;
  lv_obj_t *circle_{}, *icon_{}, *note_{}, *zone_{};
};

// ---- The warning screensaver --------------------------------------------------------------------------------------

// The strongest warning over the whole glass while it is in force: the time at the top, its icon large in a circle of
// its level's colour, its phenomenon, its level and when, its words, and how many more. Drawn in the dark look.
class WarningSaver : public tessera::Saver {
 public:
  explicit WarningSaver(Aemet *plugin) : plugin_(plugin) {}

  void show(const tessera::SaverContext &c) override {
    const int w = c.width, h = c.height;
    const int margin = ui::px(ui::large() ? 24 : 12);
    const int title_h = ui::line_height(Font::TITLE), head_h = ui::line_height(Font::HEADLINE);
    const int big_h = ui::line_height(Font::BODY_LARGE), body_h = ui::line_height(Font::BODY);
    const int icon_h = ui::line_height(Font::ICON);
    const int dia = icon_h + ui::px(24);

    clock_ = ui::label(c.parent, Font::TITLE, theme::MUTED);
    lv_obj_set_style_text_align(clock_, LV_TEXT_ALIGN_CENTER, 0);
    place(clock_, 0, margin, w, title_h);

    const int lines = 3;
    const int block = dia + ui::px(12) + head_h + big_h + ui::px(8) + lines * body_h;
    int y = std::max(margin + title_h + ui::px(8), (h - block) / 2);
    circle_ = circle(c.parent);
    place(circle_, (w - dia) / 2, y, dia, dia);
    icon_ = ui::label(circle_, Font::ICON, theme::INK);
    lv_obj_set_style_text_align(icon_, LV_TEXT_ALIGN_CENTER, 0);
    inside(circle_, icon_, dia, icon_h);
    y += dia + ui::px(12);
    title_ = ui::label(c.parent, Font::HEADLINE, theme::INK);
    lv_obj_set_style_text_align(title_, LV_TEXT_ALIGN_CENTER, 0);
    place(title_, margin, y, w - 2 * margin, head_h);
    y += head_h;
    when_ = ui::label(c.parent, Font::BODY_LARGE, theme::INK_SOFT);
    lv_obj_set_style_text_align(when_, LV_TEXT_ALIGN_CENTER, 0);
    place(when_, margin, y, w - 2 * margin, big_h);
    y += big_h + ui::px(8);
    text_ = ui::text(c.parent, Font::BODY, theme::MUTED);
    lv_obj_set_style_text_align(text_, LV_TEXT_ALIGN_CENTER, 0);
    place(text_, margin, y, w - 2 * margin, std::max(body_h, std::min(lines * body_h, h - margin - y)));
  }

  void on_state(JsonObjectConst data) override { warnings_.read(data); }

  void on_tick(uint32_t now) override {
    if (now) ui::set_text(clock_, tessera::clock_text(now));
    Warnings ws = warnings_;
    ws.drop_ended(now);
    if (ws.count == 0) {
      // The app goes on to the next step soon; until then the shield, quietly.
      paint_quiet(circle_, icon_, ws.source, true);
      ui::set_text(title_, plugin_->text(quiet_key(ws.source)));
      ui::set_text(when_, "");
      ui::set_text(text_, "");
      return;
    }
    const Warning &w = ws.list[0];
    paint_warning_sign(circle_, icon_, w.level);
    ui::set_text(title_, plugin_->text(kind_key(w.kind)));
    paint_level(title_, w.level, false, theme::INK);
    std::string when = level_and_span(plugin_, w, now);
    if (ws.count > 1) when += " · " + tessera::format(plugin_->text("more"), ws.count - 1);
    ui::set_text(when_, when);
    ui::set_text(text_, ws.description);
  }

 private:
  Aemet *plugin_;
  Warnings warnings_;
  lv_obj_t *clock_{}, *circle_{}, *icon_{}, *title_{}, *when_{}, *text_{};
};

// ---- The rain tile ------------------------------------------------------------------------------------------------

// The rain of the coming hours from a weather entity's hourly forecast: the icon in a circle (blue while it rains or
// will within three hours), the tile's name with the highest chance beside it, a sentence of when it rains, and under
// it a bar per hour: the chance as a soft column, the rain in mm as a solid one in front of it.
class RainTile : public tessera::Tile {
 public:
  explicit RainTile(Aemet *plugin) : plugin_(plugin) {}

  void create(const tessera::TileContext &c) override {
    width_ = c.width;
    height_ = c.height;
    hours_ = std::max(1, std::min(MAX_BARS, atoi(c.options["hours"] | "12")));
    snprintf(name_, sizeof name_, "%s", c.name && *c.name ? c.name : plugin_->text("rain"));
    snprintf(entity_, sizeof entity_, "%s", c.entity ? c.entity : "");

    title_h_ = ui::line_height(Font::TITLE);
    line_h_ = ui::line_height(Font::BODY_LARGE);
    body_h_ = ui::line_height(Font::BODY);
    gap_ = ui::px(ui::large() ? 8 : 4);
    const int text_h = title_h_ + line_h_;
    ticks_ = c.rows >= 2;
    const int chart_room = height_ - text_h - gap_ - (ticks_ ? body_h_ : 0);
    chart_ = chart_room >= ui::px(14);
    chart_h_ = chart_ ? chart_room : 0;
    const int block = text_h + (chart_ ? gap_ + chart_h_ + (ticks_ ? body_h_ : 0) : 0);
    top_ = std::max(0, (height_ - block) / 2);

    dia_ = std::min(ui::mm(13), std::max(ui::line_height(Font::ICON), text_h));
    circle_ = circle(c.parent);
    place(circle_, 0, top_ + (text_h - dia_) / 2, dia_, dia_);
    icon_ = ui::label(circle_, Font::ICON, theme::MUTED);
    lv_obj_set_style_text_align(icon_, LV_TEXT_ALIGN_CENTER, 0);
    inside(circle_, icon_, dia_, ui::line_height(Font::ICON));

    text_x_ = dia_ + ui::px(12);
    const int text_w = width_ - text_x_;
    chance_w_ = std::min(text_w / 3, ui::text_width("100 %", Font::BODY) + ui::px(4));
    title_ = ui::label(c.parent, Font::TITLE, theme::INK);
    place(title_, text_x_, top_, text_w - chance_w_ - ui::px(6), title_h_);
    chance_ = ui::label(c.parent, Font::BODY, theme::MUTED);
    lv_obj_set_style_text_align(chance_, LV_TEXT_ALIGN_RIGHT, 0);
    place(chance_, width_ - chance_w_, top_ + (title_h_ - body_h_) / 2, chance_w_, body_h_);
    line_ = ui::label(c.parent, Font::BODY_LARGE, theme::INK_SOFT);
    place(line_, text_x_, top_ + title_h_, text_w, line_h_);
    line_w_ = text_w;

    if (chart_) {
      // The chart takes the whole width under the words, so the bars of 24 hours keep a size a person reads.
      const int y = top_ + text_h + gap_;
      bar_gap_ = std::max(1, ui::px(hours_ > 12 ? 2 : 3));
      bar_w_ = std::max(1, (width_ - (hours_ - 1) * bar_gap_) / hours_);
      chart_x_ = (width_ - (hours_ * bar_w_ + (hours_ - 1) * bar_gap_)) / 2;
      chart_y_ = y;
      base_ = ui::block(c.parent, theme::TRACK);
      place(base_, 0, y + chart_h_ - ui::px(2), width_, ui::px(2));
      for (int i = 0; i < hours_; ++i) {
        shade_[i] = ui::block(c.parent, theme::TRACK);
        lv_obj_set_style_radius(shade_[i], ui::px(2), 0);
        bar_[i] = ui::block(c.parent, theme::ACCENT);
        lv_obj_set_style_radius(bar_[i], ui::px(2), 0);
      }
      for (int k = 0; k < (ticks_ ? 3 : 0); ++k) {
        tick_[k] = ui::label(c.parent, Font::BODY, theme::MUTED);
        lv_obj_set_style_text_align(tick_[k], k == 0 ? LV_TEXT_ALIGN_LEFT : k == 1 ? LV_TEXT_ALIGN_CENTER
                                                                                  : LV_TEXT_ALIGN_RIGHT, 0);
        const int tw = width_ / 3;
        place(tick_[k], k == 0 ? 0 : k == 1 ? (width_ - tw) / 2 : width_ - tw, y + chart_h_ + ui::px(2), tw, body_h_);
      }
    }
  }

  void on_state(JsonObjectConst data) override { have_entity_ = !data["state"].isNull(); }

  void on_tick(uint32_t now) override {
    bool full = false;
    const Forecast &f = plugin_->forecast(entity_, now, full);
    ui::set_text(title_, name_);
    // The hours from the one under way: the forecast's first hour may lie a little behind, or far behind when asking
    // again has failed for a while.
    const int offset = f.ok && now > f.start ? static_cast<int>((now - f.start) / HOUR) : 0;
    // The hours of the chart the forecast has: an hour it lacks is not a dry one.
    known_ = f.ok ? std::max(0, std::min(hours_, f.count - offset)) : 0;
    int first_wet = -1, best = -1;
    float total = 0.0f;
    for (int i = 0; i < known_; ++i) {
      const int k = offset + i;
      total += f.rain[k];
      best = std::max(best, static_cast<int>(f.chance[k]));
      if (first_wet < 0 && (f.rain[k] >= WET_MM || f.chance[k] >= WET_CHANCE)) first_wet = i;
    }
    std::string line, brief;
    if (!have_entity_ || !entity_[0]) line = plugin_->text("choose_weather");
    else if (full) line = plugin_->text("too_many");
    else if (!f.ok) line = plugin_->text(f.failed ? "failed" : "asking");
    else if (known_ == 0) {
      // Every hour of the forecast lies behind: nothing to say about the coming ones.
      line = plugin_->text("stale");
      brief = plugin_->text("stale_brief");
    } else if (first_wet == 0) line = plugin_->text("rain_now");
    else if (first_wet > 0) {
      const std::string at = tessera::clock_text(f.start + (offset + first_wet) * HOUR);
      line = tessera::fill(plugin_->text("rain_from"), "time", at);
      brief = at;  // a narrow tile: the time alone, under the rain's icon and name
    } else {
      // Dry only as far as the forecast reaches: "No rain in 4 h" when it has four of twelve hours left.
      line = tessera::format(plugin_->text("dry"), known_);
      brief = plugin_->text("dry_brief");
    }
    std::string with_mm;
    // How much falls in the hours of the chart: "21 mm", "0,4 mm" with the language's decimal sign.
    if (f.ok && first_wet >= 0 && total >= 0.05f) {
      char mm[16];
      if (total < 9.95f) {
        const int tenths = static_cast<int>(total * 10.0f + 0.5f);
        snprintf(mm, sizeof mm, "%d%s%d", tenths / 10, plugin_->text("decimal"), tenths % 10);
      } else {
        snprintf(mm, sizeof mm, "%d", static_cast<int>(total + 0.5f));
      }
      with_mm = line + " · " + tessera::fill(plugin_->text("mm"), "n", mm);
    }
    ui::set_text(line_, first_fitting({with_mm, line, brief}, Font::BODY_LARGE, line_w_));
    ui::set_text(chance_, best >= 0 ? tessera::format(plugin_->text("chance"), best) : std::string());
    wet_ = first_wet >= 0 && first_wet < 3;
    const float now_mm = known_ > 0 ? f.rain[offset] : 0.0f;
    ui::set_text(icon_, ui::icon(known_ == 0 ? ICON_CLOUDY : now_mm >= 2.5f ? ICON_POURING : first_wet >= 0 ? ICON_RAINY : ICON_CLOUDY));
    paint_colors();
    if (chart_) paint_chart(f, offset);
  }

  void on_theme() override { on_tick(tessera::epoch()); }

 private:
  void paint_colors() {
    ui::set_color(line_, theme::INK_SOFT);
    ui::set_color(title_, theme::INK);
    ui::set_color(chance_, theme::MUTED);
    ui::set_color(icon_, wet_ ? theme::ON_ACCENT : theme::MUTED);
    ui::set_fill(circle_, Tone::NORMAL, wet_ ? theme::ACCENT : theme::TRACK);
    set_bg_opa(circle_, wet_ ? LV_OPA_COVER : LV_OPA_60);
    for (lv_obj_t *t : tick_)
      if (t) ui::set_color(t, theme::MUTED);
    if (base_) ui::set_fill(base_, Tone::NORMAL, theme::TRACK);
  }

  // A bar per hour: the chance as a soft column of the whole height, the rain in front of it by its square root, so a
  // drizzle shows and 8 mm fills the chart; heavy rain (10 mm and more) in purple.
  void paint_chart(const Forecast &f, int offset) {
    const int room = chart_h_ - ui::px(2);
    for (int i = 0; i < hours_; ++i) {
      const int k = offset + i;
      const bool known_hour = i < known_;
      const float mm = known_hour ? f.rain[k] : 0.0f;
      const int pct = known_hour ? std::max(0, static_cast<int>(f.chance[k])) : 0;
      const int x = chart_x_ + i * (bar_w_ + bar_gap_);
      const int sh = pct > 0 ? std::max(ui::px(2), room * pct / 100) : 0;
      set_opa(shade_[i], sh > 0 ? LV_OPA_COVER : LV_OPA_TRANSP);
      place(shade_[i], x, chart_y_ + room - sh, bar_w_, std::max(1, sh));
      ui::set_fill(shade_[i], Tone::NORMAL, theme::TRACK);
      const int h = mm > 0.0f ? std::max(ui::px(3), static_cast<int>(room * std::min(1.0f, sqrtf(mm / 8.0f)))) : 0;
      set_opa(bar_[i], h > 0 ? LV_OPA_COVER : LV_OPA_TRANSP);
      place(bar_[i], x, chart_y_ + room - h, bar_w_, std::max(1, h));
      ui::set_fill(bar_[i], Tone::NORMAL, mm >= 10.0f ? theme::MARK_PURPLE : theme::ACCENT);
    }
    // The base line under the hours the forecast has only, so the hours it lacks show as missing, not as dry.
    const int base_w = known_ > 0 ? chart_x_ + known_ * (bar_w_ + bar_gap_) - bar_gap_ : 0;
    set_opa(base_, base_w > 0 ? LV_OPA_COVER : LV_OPA_TRANSP);
    if (base_w != base_w_) {
      base_w_ = base_w;
      place(base_, 0, chart_y_ + chart_h_ - ui::px(2), known_ >= hours_ ? width_ : std::max(1, base_w), ui::px(2));
    }
    // The hours under the chart: the first, the middle and the last.
    for (int k = 0; k < (ticks_ ? 3 : 0); ++k) {
      const int hour = k == 0 ? 0 : k == 1 ? hours_ / 2 : hours_ - 1;
      ui::set_text(tick_[k], f.ok ? tessera::clock_text(f.start + (offset + hour) * HOUR) : std::string());
    }
  }

  Aemet *plugin_;
  char name_[48]{}, entity_[64]{};
  int width_ = 0, height_ = 0, hours_ = 12, title_h_ = 0, line_h_ = 0, body_h_ = 0, gap_ = 0, top_ = 0, dia_ = 0;
  int text_x_ = 0, line_w_ = 0, chance_w_ = 0, chart_h_ = 0, chart_x_ = 0, chart_y_ = 0, bar_w_ = 0, bar_gap_ = 0;
  int known_ = 0, base_w_ = -1;
  bool chart_ = false, ticks_ = false, wet_ = false, have_entity_ = false;
  lv_obj_t *circle_{}, *icon_{}, *title_{}, *chance_{}, *line_{}, *base_{};
  lv_obj_t *shade_[MAX_BARS]{}, *bar_[MAX_BARS]{}, *tick_[3]{};
};

// ---- The plugin ---------------------------------------------------------------------------------------------------

const Forecast &Aemet::forecast(const char *entity, uint32_t now, bool &full) {
  full = false;
  if (!entity || !*entity) return none_;
  int slot = -1;
  for (int i = 0; i < SLOTS; ++i)
    if (strcmp(forecasts_[i].entity, entity) == 0) slot = i;
  if (slot < 0) {
    // An empty slot, else the one used longest ago, but never one a tile on the glass still reads: taking that would
    // make the two tiles take it from each other every second, each time asking Home Assistant again.
    for (int i = 0; i < SLOTS; ++i) {
      const bool in_use = forecasts_[i].entity[0] && now && used_[i] <= now && now - used_[i] < IN_USE_S;
      if (in_use) continue;
      if (slot < 0 || !forecasts_[i].entity[0] || (forecasts_[slot].entity[0] && used_[i] < used_[slot])) slot = i;
    }
    if (slot < 0) {
      full = true;
      return none_;
    }
    forecasts_[slot] = Forecast{};
    snprintf(forecasts_[slot].entity, sizeof forecasts_[slot].entity, "%s", entity);
  }
  // The clock, else a count, says which slot was used last.
  static uint32_t calls = 0;
  used_[slot] = now ? now : ++calls;
  Forecast &f = forecasts_[slot];
  if (!now) return f;  // the screen's clock is not set yet
  if (f.asked && now - f.asked_at > ANSWER_S) {
    f.asked = 0;
    f.failed = !f.ok;
  }
  const uint32_t wait = f.ok ? FRESH_S : RETRY_S;
  if (!f.asked && (!f.asked_at || now - f.asked_at >= wait)) {
    JsonDocument request;
    request["ask"] = "call_service:weather.get_forecasts";
    request["data"]["entity_id"] = f.entity;
    request["data"]["type"] = "hourly";
    f.asked = tessera::send(this, request.as<JsonObjectConst>());
    f.asked_at = now;
    if (!f.asked) f.failed = !f.ok;
  }
  return f;
}

// The answer to weather.get_forecasts, mapped by the manifest's `answers`: {"rain": [...], "chance": [...], "start"}.
void Aemet::on_message(JsonObjectConst message) {
  const uint32_t re = message["re"] | 0u;
  Forecast *found = nullptr;
  for (Forecast &each : forecasts_)
    if (each.asked && each.asked == re) found = &each;
  if (!found) return;
  Forecast &f = *found;
  f.asked = 0;
  if (!(message["ok"] | false)) {
    f.failed = !f.ok;
    return;
  }
  JsonObjectConst r = message["result"];
  int n = 0;
  for (JsonVariantConst v : r["rain"].as<JsonArrayConst>()) {
    if (n >= Forecast::MAX) break;
    f.rain[n++] = v.isNull() ? 0.0f : (v | 0.0f);
  }
  int m = 0;
  for (JsonVariantConst v : r["chance"].as<JsonArrayConst>()) {
    if (m >= Forecast::MAX) break;
    f.chance[m++] = v.isNull() ? static_cast<int8_t>(-1) : static_cast<int8_t>(std::max(0, std::min(100, v | 0)));
  }
  for (int i = m; i < n; ++i) f.chance[i] = -1;
  f.count = n;
  f.start = r["start"] | 0u;
  f.ok = n > 0 && f.start > 0;
  f.failed = !f.ok;
  tessera::refresh();
}

void Aemet::setup() {
  add_tile("warnings", [this]() { return new WarningsTile(this); });
  add_tile("rain", [this]() { return new RainTile(this); });
  add_card("warnings", [this]() { return new WarningsCard(this); }, true);
  add_saver("warning", tessera::SaverStep::OWN, [this]() { return new WarningSaver(this); });
}

}  // namespace esphome::aemet
