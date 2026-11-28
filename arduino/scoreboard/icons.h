// 8x8 pixel-art sport icons for the LED panels (icons.py): '.' is transparent, every other character a
// colour from the icon's legend.
#pragma once

#include <string.h>

#include <string>

#include "gfx.h"

namespace icons {

static const uint32_t C_PICKLE[] = {0xFFD000, 0x000000};
static const uint32_t C_TENNIS[] = {0xB8F020, 0xFFFFFF};
static const uint32_t C_BADMINTON[] = {0xFFFFFF, 0x808080, 0xE08000};
static const uint32_t C_PINGPONG[] = {0xFF1010, 0xC08040, 0xFFFFFF};
static const uint32_t C_VOLLEY[] = {0xFFFFFF, 0x2060FF, 0xFFD000};
static const uint32_t C_RACQUET[] = {0x1040FF, 0xFFFFFF};
static const uint32_t C_FOOS[] = {0x909090, 0xFF3000, 0xFFFFFF};
static const uint32_t C_AIR[] = {0xFF2020, 0xFFFFFF, 0x404040};
static const uint32_t C_SHUFFLE[] = {0xFF3000, 0xFFFFFF, 0x707070};
static const uint32_t C_BASKET[] = {0xFF6000, 0x000000};
static const uint32_t C_SOCCER[] = {0xFFFFFF, 0x101010, 0x606060};
static const uint32_t C_HOCKEY[] = {0xC08040, 0xFFFFFF, 0x303030};
static const uint32_t C_FOOTBALL[] = {0x8B4513, 0xFFFFFF};
static const uint32_t C_CLOCK[] = {0xFFFFFF, 0xFF3000};

struct Entry {
  const char *key;
  Icon icon;
  const char *name;  // for the start-of-match splash
};

static const Entry ICONS[] = {
    {"pickleball",
     {{"..YYYY..", ".YYoYYY.", "YYYYYoYY", "YoYYYYYY", "YYYYoYYY", "YYoYYYoY", ".YYYYYY.", "..YYYY.."}, "Yo", C_PICKLE},
     "PICKLEBALL"},
    {"tennis",
     {{"..GGGG..", ".WGGGGW.", "GWGGGGWG", "GWGGGGWG", "GWGGGGWG", "GWGGGGWG", ".WGGGGW.", "..GGGG.."}, "GW", C_TENNIS},
     "TENNIS"},
    {"badminton",
     {{"W.W..W.W", "WgW..WgW", ".WgWWgW.", ".WgggW..", "..WggW..", "..WWWW..", "..CCCC..", "...CC..."}, "WgC",
      C_BADMINTON},
     "BADMINTON"},
    {"pingpong",
     {{".RRR....", "RRRRR..W", "RRRRR...", "RRRRR...", ".RRR....", "..BB....", "...BB...", "....BB.."}, "RBW",
      C_PINGPONG},
     "PING PONG"},
    {"volleyball",
     {{"..WWBB..", ".WWBBYY.", "WWBBYYWW", "WBBYYWWW", "BBYYWWWB", "BYYWWWBB", ".YWWWBB.", "..WWBB.."}, "WBY",
      C_VOLLEY},
     "VOLLEYBALL"},
    {"racquetball",
     {{"..BBBB..", ".BWWBBB.", "BBWBBBBB", "BBBBBBBB", "BBBBBBBB", "BBBBBBBB", ".BBBBBB.", "..BBBB.."}, "BW", C_RACQUET},
     "RACQUET"},
    {"foosball",
     {{"...RR...", "gggRRggg", "..RRRR..", "...RR...", "...RR...", "..R..R..", "..R..RW.", "......W."}, "gRW", C_FOOS},
     "FOOSBALL"},
    {"airhockey",
     {{"..RR....", ".RWWR...", "RWRRWR..", ".RWWR...", "..RR....", ".....kk.", "....kWWk", ".....kk."}, "RWk", C_AIR},
     "AIR HOCKEY"},
    {"shuffleboard",
     {{"g......g", "g..RR..g", "g.RWWR.g", "g.RWWR.g", "g..RR..g", "gggggggg", "g.W.W.Wg", "g......g"}, "RWg",
      C_SHUFFLE},
     "SHUFFLE"},
    {"timed_basketball",
     {{"..OkOO..", ".OOkOOO.", "OOOkOOOO", "kkkkkkkk", "OOOkOOOO", "OOOkOOOO", ".OOkOOO.", "..OkOO.."}, "Ok", C_BASKET},
     "BASKETBALL"},
    {"timed_soccer",
     {{"..WWWW..", ".WWkkWW.", "WWkkkkWW", "WgWkkWgW", "WggWWggW", "WWWWWWWW", ".WkWWkW.", "..WWWW.."}, "Wkg", C_SOCCER},
     "SOCCER"},
    {"timed_hockey",
     {{".....B..", ".....B..", "....B...", "....B...", "...B....", "BBBB....", "....kkk.", "....kkk."}, "BWk", C_HOCKEY},
     "HOCKEY"},
    {"timed_football",
     {{"........", "..BBBB..", ".BBWBBB.", "BBWWWWBB", "BBBWBBBB", ".BBBBBB.", "..BBBB..", "........"}, "BW",
      C_FOOTBALL},
     "FOOTBALL"},
    {"timed_custom",
     {{"...WW...", "..WWWW..", ".W....W.", "W...R..W", "W...R..W", "W......W", ".W....W.", "..WWWW.."}, "WR", C_CLOCK},
     "GAME CLOCK"},
};

// The icon for a match's settings (icon_key): "timed_<preset>" for timed games, else the sport
inline std::string iconKey(const std::string &sport, const std::string &preset) {
  if (sport == "timed") return "timed_" + (preset.empty() ? std::string("custom") : preset);
  return sport;
}

inline const Entry &find(const std::string &key) {  // falls back to the pickleball icon
  for (const Entry &e : ICONS)
    if (key == e.key) return e;
  return ICONS[0];
}

}  // namespace icons
