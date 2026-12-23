#include <GxEPD2_BW.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <math.h>
#include "bootloader_random.h"

// Pin definitions for 30-Pin ESP32
#define EPD_CS    5   // D5
#define EPD_DC    17  // TX2
#define EPD_RST   16  // RX2
#define EPD_BUSY  4   // D4

#define BTN_ROLL   25 // D25
#define BTN_SEASON 26 // D26

// Waveshare 4.2" B/W Rev2.2 (400x300)
GxEPD2_BW<GxEPD2_420_GDEY042T81, GxEPD2_420_GDEY042T81::HEIGHT> display(
  GxEPD2_420_GDEY042T81(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY)
);

// Setup & Turn State
enum GameMode {
  MODE_SELECT_PLAYERS,
  MODE_PLACE_BLOCKERS,
  MODE_SELECT_DIFFICULTY,
  MODE_PLAYING
};

enum Difficulty {
  DIFF_EASY = 0,
  DIFF_MEDIUM = 1,
  DIFF_HARD = 2
};

struct DifficultyConfig {
  const char* label;
  int maxYear;
  float k;
  int l1Start, l1End;
  int l2Start, l2End;
  int l3Start, l3End;
};

const DifficultyConfig difficultyConfigs[3] = {
  {"EASY",   10, 0.85f, 10,  25, 25,  50, 50, 100},
  {"MEDIUM", 15, 0.55f, 15,  50, 35, 100, 65, 200},
  {"HARD",   20, 0.40f, 20, 100, 45, 200, 85, 400}
};

GameMode gameMode = MODE_SELECT_PLAYERS;
Difficulty difficulty = DIFF_EASY;
int numPlayers = 2;          // 2, 3, or 4 players
int currentPlayer = 1;       // 1..numPlayers
int rollsThisSeason = 0;     // Counts how many players have rolled this season
bool seasonRollsDone = false;
int blockerRollCount = 0;    // Counts blocker setup rolls before game start

// Season & Year State
const char* seasons[4] = {"WINTER", "SPRING", "SUMMER", "FALL"};
int currentSeason = 0;       // 0=Winter, 1=Spring, 2=Summer, 3=Fall
int currentYear = 1;

int die1 = 0;                // 0 means waiting for first roll of season
int die2 = 0;

// Price History Arrays (stores last 8 seasons, index 7 is current)
#define HISTORY_LEN 8
int cornHistory[HISTORY_LEN] = {4, 4, 4, 4, 4, 4, 4, 4};
int soyHistory[HISTORY_LEN]  = {4, 4, 4, 4, 4, 4, 4, 4};
int historyCount = 1;

int cornChange = 0;
int soyChange = 0;

// House Upgrade Prices (S-Curve scaled by selected difficulty)
int houseL1 = 10;
int houseL2 = 25;
int houseL3 = 50;

int partialRefreshCount = 0;

// Edge-triggered button handling:
// - Fires ONCE on a clean press (continuous LOW for PRESS_DEBOUNCE_MS)
// - Holding a button NEVER repeats or skips a turn
// - Must be continuously released (HIGH for RELEASE_DEBOUNCE_MS) before re-arming
const unsigned long PRESS_DEBOUNCE_MS   = 40;
const unsigned long RELEASE_DEBOUNCE_MS = 150;

struct ButtonState {
  uint8_t pin;
  bool armed;                  // true = ready for next press, false = waiting for release
  bool lastReading;
  unsigned long lastChangeTime;
};

ButtonState btnRoll   = {BTN_ROLL, false, HIGH, 0};
ButtonState btnSeason = {BTN_SEASON, false, HIGH, 0};

void initButton(ButtonState& btn);
void syncButtonsAfterRefresh();
bool wasButtonPressed(ButtonState& btn);

void initButton(ButtonState& btn) {
  pinMode(btn.pin, INPUT_PULLUP);
  bool initial = digitalRead(btn.pin);
  btn.armed = (initial == HIGH);
  btn.lastReading = initial;
  btn.lastChangeTime = millis();
}

void syncButtonsAfterRefresh() {
  unsigned long now = millis();
  btnRoll.lastReading = digitalRead(btnRoll.pin);
  btnRoll.lastChangeTime = now;
  btnSeason.lastReading = digitalRead(btnSeason.pin);
  btnSeason.lastChangeTime = now;
}

bool wasButtonPressed(ButtonState& btn) {
  bool reading = digitalRead(btn.pin);
  unsigned long now = millis();

  if (reading != btn.lastReading) {
    btn.lastReading = reading;
    btn.lastChangeTime = now;
  }

  unsigned long stableFor = now - btn.lastChangeTime;

  if (btn.armed) {
    if (reading == LOW && stableFor >= PRESS_DEBOUNCE_MS) {
      btn.armed = false; // Disarm immediately; cannot trigger again until released
      return true;
    }
  } else {
    if (reading == HIGH && stableFor >= RELEASE_DEBOUNCE_MS) {
      btn.armed = true;  // Clean release confirmed; ready for next press
    }
  }
  return false;
}

void setup() {
  // Enable ESP32 internal SAR ADC entropy source so esp_random() is true hardware random
  // without Wi-Fi or Bluetooth (safe since this sketch does not use Wi-Fi, BT, analogRead, or I2S).
  bootloader_random_enable();

  initButton(btnRoll);
  initButton(btnSeason);

  display.init(115200, true, 2, false);
  display.setRotation(0); // Landscape 400x300

  drawSetupScreen(true); // Show player count selector on boot
  syncButtonsAfterRefresh();
}

void loop() {
  bool rollPressed   = wasButtonPressed(btnRoll);
  bool seasonPressed = wasButtonPressed(btnSeason);

  if (gameMode == MODE_SELECT_PLAYERS) {
    if (rollPressed) {
      numPlayers++;
      if (numPlayers > 4) numPlayers = 2;
      drawSetupScreen(false);
      syncButtonsAfterRefresh();
    }
    else if (seasonPressed) {
      gameMode = MODE_PLACE_BLOCKERS;
      blockerRollCount = 0;
      die1 = 0;
      die2 = 0;
      partialRefreshCount = 0;
      drawBlockerScreen(true);
      syncButtonsAfterRefresh();
    }
  }
  else if (gameMode == MODE_PLACE_BLOCKERS) {
    if (rollPressed) {
      handleBlockerRoll();
      updateBlockerDisplay();
      syncButtonsAfterRefresh();
    }
    else if (seasonPressed) {
      gameMode = MODE_SELECT_DIFFICULTY;
      partialRefreshCount = 0;
      drawDifficultyScreen(true);
      syncButtonsAfterRefresh();
    }
  }
  else if (gameMode == MODE_SELECT_DIFFICULTY) {
    if (rollPressed) {
      difficulty = static_cast<Difficulty>((static_cast<int>(difficulty) + 1) % 3);
      updateDifficultyDisplay();
      syncButtonsAfterRefresh();
    }
    else if (seasonPressed) {
      gameMode = MODE_PLAYING;
      currentPlayer = 1;
      rollsThisSeason = 0;
      seasonRollsDone = false;
      die1 = 0;
      die2 = 0;
      partialRefreshCount = 0;
      updateHousePrices();
      drawScreen(true);
      syncButtonsAfterRefresh();
    }
  }
  else {
    // Roll button ONLY works until all players have rolled this season
    if (rollPressed && !seasonRollsDone) {
      handleRollPress();
      updateDisplay();
      syncButtonsAfterRefresh();
    }
    // Next Season button ONLY works once all players have rolled this season
    else if (seasonPressed && seasonRollsDone) {
      advanceSeason();
      updateDisplay();
      syncButtonsAfterRefresh();
    }
  }
}

void handleBlockerRoll() {
  blockerRollCount++;
  die1 = (esp_random() % 10) + 1;
  die2 = (esp_random() % 10) + 1;
}

void handleRollPress() {
  rollsThisSeason++;
  currentPlayer = rollsThisSeason;

  die1 = (esp_random() % 10) + 1;
  die2 = (esp_random() % 10) + 1;

  if (rollsThisSeason >= numPlayers) {
    seasonRollsDone = true; // Lock Roll button until Next Season is pressed
  }
}

int calcSCurvePrice(int year, int maxYear, float k, int startPrice, int endPrice) {
  if (year <= 1) return startPrice;
  if (year >= maxYear) return endPrice;

  float mid    = (1.0f + maxYear) / 2.0f;
  float raw    = 1.0f / (1.0f + exp(-k * (year - mid)));
  float rawMin = 1.0f / (1.0f + exp(-k * (1.0f - mid)));
  float rawMax = 1.0f / (1.0f + exp(-k * (maxYear - mid)));

  float norm = (raw - rawMin) / (rawMax - rawMin);
  return round(startPrice + (endPrice - startPrice) * norm);
}

void updateHousePrices() {
  const DifficultyConfig& cfg = difficultyConfigs[difficulty];
  houseL1 = calcSCurvePrice(currentYear, cfg.maxYear, cfg.k, cfg.l1Start, cfg.l1End);
  houseL2 = calcSCurvePrice(currentYear, cfg.maxYear, cfg.k, cfg.l2Start, cfg.l2End);
  houseL3 = calcSCurvePrice(currentYear, cfg.maxYear, cfg.k, cfg.l3Start, cfg.l3End);
}

void advanceSeason() {
  currentSeason++;
  if (currentSeason > 3) {
    currentSeason = 0;
    currentYear++;
    updateHousePrices();
  }

  // Unlock Roll button and reset to Player 1 for the new season
  currentPlayer = 1;
  rollsThisSeason = 0;
  seasonRollsDone = false;
  die1 = 0;
  die2 = 0;

  int prevCorn = cornHistory[HISTORY_LEN - 1];
  int prevSoy  = soyHistory[HISTORY_LEN - 1];

  for (int i = 0; i < HISTORY_LEN - 1; i++) {
    cornHistory[i] = cornHistory[i + 1];
    soyHistory[i]  = soyHistory[i + 1];
  }

  int cornStep = (esp_random() % 2 == 0) ? 1 : -1;
  int nextCorn = constrain(prevCorn + cornStep, 1, 8);
  cornHistory[HISTORY_LEN - 1] = nextCorn;
  cornChange = nextCorn - prevCorn;

  int soyStep = (esp_random() % 2 == 0) ? 1 : -1;
  int nextSoy = constrain(prevSoy + soyStep, 1, 8);
  soyHistory[HISTORY_LEN - 1] = nextSoy;
  soyChange = nextSoy - prevSoy;

  if (historyCount < HISTORY_LEN) {
    historyCount++;
  }
}

void updateDisplay() {
  partialRefreshCount++;
  if (partialRefreshCount >= 8) {
    partialRefreshCount = 0;
    drawScreen(true);
  } else {
    drawScreen(false);
  }
}

void updateBlockerDisplay() {
  partialRefreshCount++;
  if (partialRefreshCount >= 8) {
    partialRefreshCount = 0;
    drawBlockerScreen(true);
  } else {
    drawBlockerScreen(false);
  }
}

void updateDifficultyDisplay() {
  partialRefreshCount++;
  if (partialRefreshCount >= 8) {
    partialRefreshCount = 0;
    drawDifficultyScreen(true);
  } else {
    drawDifficultyScreen(false);
  }
}

void printCentered(const char* text, int centerX, int baselineY) {
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(text, 0, baselineY, &x1, &y1, &w, &h);
  display.setCursor(centerX - (w / 2) - x1, baselineY);
  display.print(text);
}

void drawSetupScreen(bool fullRefresh) {
  if (fullRefresh) {
    display.setFullWindow();
  } else {
    display.setPartialWindow(0, 0, display.width(), display.height());
  }

  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);

    display.drawRoundRect(16, 16, 368, 268, 10, GxEPD_BLACK);

    display.setFont(&FreeSansBold18pt7b);
    printCentered("SELECT PLAYERS", 200, 70);
    display.drawFastHLine(40, 88, 320, GxEPD_BLACK);

    for (int p = 2; p <= 4; p++) {
      int bx = 68 + ((p - 2) * 96);
      int by = 115;
      if (p == numPlayers) {
        display.fillRoundRect(bx, by, 72, 72, 8, GxEPD_BLACK);
        display.setTextColor(GxEPD_WHITE);
      } else {
        display.drawRoundRect(bx, by, 72, 72, 8, GxEPD_BLACK);
        display.setTextColor(GxEPD_BLACK);
      }
      display.setFont(&FreeSansBold24pt7b);
      display.setCursor(bx + 22, by + 52);
      display.print(p);
    }

    display.setTextColor(GxEPD_BLACK);
    display.setFont(&FreeSansBold9pt7b);
    display.setCursor(62, 226);
    display.print("ROLL BUTTON:  Change Players");
    display.setCursor(62, 254);
    display.print("SEASON BUTTON:  Place Blockers");

  } while (display.nextPage());
}

void drawBlockerScreen(bool fullRefresh) {
  if (fullRefresh) {
    display.setFullWindow();
  } else {
    display.setPartialWindow(0, 0, display.width(), display.height());
  }

  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);

    display.drawRoundRect(16, 16, 368, 268, 10, GxEPD_BLACK);

    display.setFont(&FreeSansBold18pt7b);
    printCentered("PLACE BLOCKERS", 200, 64);
    display.drawFastHLine(40, 78, 320, GxEPD_BLACK);

    if (blockerRollCount == 0) {
      display.setFont(&FreeSansBold24pt7b);
      printCentered("-- + --", 200, 148);

      display.setFont(&FreeSansBold9pt7b);
      printCentered("PRESS ROLL TO PLACE BLOCKERS", 200, 192);
    } else {
      char buf[24];

      // Roll counter badge so duplicate rolls are still clearly distinct
      snprintf(buf, sizeof(buf), "BLOCKER #%d", blockerRollCount);
      display.fillRoundRect(124, 88, 152, 24, 5, GxEPD_BLACK);
      display.setTextColor(GxEPD_WHITE);
      display.setFont(&FreeSansBold9pt7b);
      printCentered(buf, 200, 105);
      display.setTextColor(GxEPD_BLACK);

      // Large 2d10 roll result
      snprintf(buf, sizeof(buf), "%d + %d", die1, die2);
      display.setFont(&FreeSansBold24pt7b);
      printCentered(buf, 200, 164);

      // Total
      snprintf(buf, sizeof(buf), "TOTAL: %d", die1 + die2);
      display.setFont(&FreeSansBold12pt7b);
      printCentered(buf, 200, 202);
    }

    display.drawFastHLine(40, 218, 320, GxEPD_BLACK);

    display.setFont(&FreeSansBold9pt7b);
    printCentered("ROLL BUTTON:  Roll Next Blocker", 200, 244);
    printCentered("SEASON BUTTON:  Select Difficulty", 200, 268);

  } while (display.nextPage());
}

void drawDifficultyScreen(bool fullRefresh) {
  if (fullRefresh) {
    display.setFullWindow();
  } else {
    display.setPartialWindow(0, 0, display.width(), display.height());
  }

  const DifficultyConfig& activeCfg = difficultyConfigs[difficulty];

  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);

    display.drawRoundRect(16, 16, 368, 268, 10, GxEPD_BLACK);

    display.setFont(&FreeSansBold18pt7b);
    printCentered("DIFFICULTY", 200, 64);
    display.drawFastHLine(40, 78, 320, GxEPD_BLACK);

    // Three side-by-side option cards: EASY, MEDIUM, HARD
    for (int d = 0; d < 3; d++) {
      int bx = 32 + (d * 116);
      int by = 92;
      int bw = 104;
      int bh = 62;

      if (d == static_cast<int>(difficulty)) {
        display.fillRoundRect(bx, by, bw, bh, 8, GxEPD_BLACK);
        display.setTextColor(GxEPD_WHITE);
      } else {
        display.drawRoundRect(bx, by, bw, bh, 8, GxEPD_BLACK);
        display.setTextColor(GxEPD_BLACK);
      }

      display.setFont(&FreeSansBold9pt7b);
      printCentered(difficultyConfigs[d].label, bx + (bw / 2), by + 27);

      char yrsBuf[16];
      snprintf(yrsBuf, sizeof(yrsBuf), "%d YRS", difficultyConfigs[d].maxYear);
      printCentered(yrsBuf, bx + (bw / 2), by + 49);
    }

    // Preview of house upgrade price range for the selected difficulty
    display.setTextColor(GxEPD_BLACK);
    display.setFont(&FreeSansBold9pt7b);

    char headerBuf[36];
    snprintf(headerBuf, sizeof(headerBuf), "HOUSES (Y1 -> Y%d)", activeCfg.maxYear);
    printCentered(headerBuf, 200, 178);

    char pricesBuf[48];
    snprintf(pricesBuf, sizeof(pricesBuf), "L1:$%d-%d L2:$%d-%d L3:$%d-%d",
             activeCfg.l1Start, activeCfg.l1End,
             activeCfg.l2Start, activeCfg.l2End,
             activeCfg.l3Start, activeCfg.l3End);
    printCentered(pricesBuf, 200, 202);

    display.drawFastHLine(40, 218, 320, GxEPD_BLACK);

    display.setFont(&FreeSansBold9pt7b);
    printCentered("ROLL BUTTON:  Change Difficulty", 200, 244);
    printCentered("SEASON BUTTON:  Start Game", 200, 268);

  } while (display.nextPage());
}

void drawCropBoxWithChart(int x, int y, int w, int h, const char* name, int history[], int change) {
  display.drawRect(x, y, w, h, GxEPD_BLACK);

  display.setFont(&FreeSansBold9pt7b);
  display.setCursor(x + 6, y + 16);
  display.print(name);

  int currentPrice = history[HISTORY_LEN - 1];
  display.setFont(&FreeSansBold24pt7b);
  display.setCursor(x + 6, y + 57);
  display.print("$");
  display.print(currentPrice);

  display.setFont(&FreeSansBold9pt7b);
  display.setCursor(x + 12, y + 74);
  if (change > 0) {
    display.print("(+1)");
  } else if (change < 0) {
    display.print("(-1)");
  } else {
    display.print("(--)");
  }

  int gx = x + 76;
  int gy = y + 18;
  int gw = 110;
  int gh = 54;

  display.drawRect(gx, gy, gw, gh, GxEPD_BLACK);
  for (int dx = gx + 3; dx < gx + gw; dx += 6) {
    display.drawPixel(dx, gy + gh / 2, GxEPD_BLACK);
  }

  display.setFont();
  display.setCursor(gx - 8, gy);
  display.print("8");
  display.setCursor(gx - 8, gy + gh - 7);
  display.print("1");

  int startIndex = HISTORY_LEN - historyCount;
  int stepX = (gw - 12) / (HISTORY_LEN - 1);

  int prevPx = -1;
  int prevPy = -1;

  for (int i = startIndex; i < HISTORY_LEN; i++) {
    int px = gx + 6 + (i * stepX);
    int py = gy + gh - 4 - ((history[i] - 1) * (gh - 8) / 7);

    if (prevPx != -1) {
      display.drawLine(prevPx, prevPy, px, py, GxEPD_BLACK);
      display.drawLine(prevPx, prevPy + 1, px, py + 1, GxEPD_BLACK);
    }

    if (i == HISTORY_LEN - 1) {
      display.fillCircle(px, py, 3, GxEPD_BLACK);
    } else {
      display.fillCircle(px, py, 2, GxEPD_BLACK);
    }

    prevPx = px;
    prevPy = py;
  }
}

void drawScreen(bool fullRefresh) {
  if (fullRefresh) {
    display.setFullWindow();
  } else {
    display.setPartialWindow(0, 0, display.width(), display.height());
  }

  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);

    // --- 1. TOP BAR: SEASONS & YEAR (y: 0..48) ---
    display.drawRect(0, 0, 400, 48, GxEPD_BLACK);
    display.setFont(&FreeSansBold9pt7b);

    int seasonX[4] = {7, 95, 177, 272};
    int seasonW[4] = {84, 78, 91, 55};

    for (int i = 0; i < 4; i++) {
      if (i == currentSeason) {
        display.fillRoundRect(seasonX[i], 8, seasonW[i], 32, 4, GxEPD_BLACK);
        display.setTextColor(GxEPD_WHITE);
      } else {
        display.setTextColor(GxEPD_BLACK);
      }
      printCentered(seasons[i], seasonX[i] + (seasonW[i] / 2), 30);
    }

    display.setTextColor(GxEPD_BLACK);
    display.drawFastVLine(334, 0, 48, GxEPD_BLACK);
    printCentered("YEAR", 367, 20);
    display.setFont(&FreeSansBold12pt7b);
    char yearBuf[8];
    snprintf(yearBuf, sizeof(yearBuf), "%d", currentYear);
    printCentered(yearBuf, 367, 42);

    // --- 2. LEFT ZONE: ACTIVE PLAYER & CLEAN 2d10 ROLL (y: 54..260) ---
    display.drawRoundRect(6, 54, 176, 206, 8, GxEPD_BLACK);

    display.setFont(&FreeSansBold12pt7b);
    display.setCursor(20, 80);
    display.print("ROLL");

    display.fillRoundRect(118, 60, 54, 28, 5, GxEPD_BLACK);
    display.setTextColor(GxEPD_WHITE);
    display.setCursor(130, 80);
    display.print("P");
    display.print(currentPlayer);
    display.setTextColor(GxEPD_BLACK);

    display.drawFastHLine(6, 94, 176, GxEPD_BLACK);

    if (rollsThisSeason == 0) {
      display.setFont(&FreeSansBold24pt7b);
      display.setCursor(26, 162);
      display.print("-- + --");

      display.drawFastHLine(24, 198, 140, GxEPD_BLACK);
      display.setFont(&FreeSansBold9pt7b);
      display.setCursor(28, 232);
      display.print("PRESS ROLL (P1)");
    } else {
      display.setFont(&FreeSansBold24pt7b);
      if (die1 == 10) {
        display.setCursor(16, 162);
      } else {
        display.setCursor(30, 162);
      }
      display.print(die1);

      display.setFont(&FreeSansBold18pt7b);
      display.setCursor(82, 157);
      display.print("+");

      display.setFont(&FreeSansBold24pt7b);
      if (die2 == 10) {
        display.setCursor(112, 162);
      } else {
        display.setCursor(124, 162);
      }
      display.print(die2);

      display.drawFastHLine(24, 192, 140, GxEPD_BLACK);
      display.setFont(&FreeSansBold12pt7b);
      display.setCursor(28, 224);
      display.print("TOTAL: ");
      display.setFont(&FreeSansBold18pt7b);
      display.print(die1 + die2);

      if (seasonRollsDone) {
        display.setFont(&FreeSansBold9pt7b);
        display.setCursor(22, 249);
        display.print("NEXT SEASON ->");
      }
    }

    // --- 3. RIGHT ZONE: CROP MARKET + CHARTS (y: 54..260) ---
    display.drawRoundRect(188, 54, 206, 206, 8, GxEPD_BLACK);
    display.setFont(&FreeSansBold12pt7b);
    display.setCursor(238, 78);
    display.print("MARKET");
    display.drawFastHLine(188, 86, 206, GxEPD_BLACK);

    drawCropBoxWithChart(194, 92, 194, 80, "CORN", cornHistory, cornChange);
    drawCropBoxWithChart(194, 176, 194, 80, "SOYBEANS", soyHistory, soyChange);

    // --- 4. BOTTOM BAR: HOUSE UPGRADE PRICES (y: 266..296) ---
    display.drawRoundRect(6, 266, 388, 30, 6, GxEPD_BLACK);
    display.setFont(&FreeSansBold9pt7b);

    display.setCursor(14, 286);
    display.print("HOUSE:");

    display.setCursor(100, 286);
    display.print("L1:$");
    display.print(houseL1);

    display.setCursor(192, 286);
    display.print("L2:$");
    display.print(houseL2);

    display.setCursor(292, 286);
    display.print("L3:$");
    display.print(houseL3);

  } while (display.nextPage());
}
