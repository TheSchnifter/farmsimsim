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

// Audio Output (8 ohm, 0.25W speaker wired to D27 via 100-150 ohm series resistor -> GND,
// or via a small transistor/PAM8403 amp from D27 + GND)
#define SPEAKER_PIN        27 // D27 (GPIO 27, LEDC hardware PWM; safe with bootloader_random)
#define SPEAKER_PWM_RES     8 // 8-bit LEDC resolution (0..255)
#define SPEAKER_DUTY       64 // 25% pulse wave: crisp pinball timbre + lower current for 8 ohm 0.25W speaker

// Waveshare 4.2" B/W Rev2.2 (400x300)
GxEPD2_BW<GxEPD2_420_GDEY042T81, GxEPD2_420_GDEY042T81::HEIGHT> display(
  GxEPD2_420_GDEY042T81(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY)
);

// Setup & Turn State
enum GameMode {
  MODE_SELECT_PLAYERS,
  MODE_SELECT_DIFFICULTY,
  MODE_SELECT_TWISTER,
  MODE_PLACE_BLOCKERS,
  MODE_PLAYING,
  MODE_TWISTER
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

enum TwisterMode {
  TWISTER_NONE = 0,
  TWISTER_EASY = 1,
  TWISTER_MEDIUM = 2,
  TWISTER_HARD = 3,
  TWISTER_EXTREME = 4
};

#define TWISTER_MODE_COUNT 5

struct TwisterConfig {
  const char* boxLabel;
  const char* stateName;
  const char* rateSummary;
  const char* tileSummary;
  int twisterChance;  // Percent chance (0..100) per player gameplay roll
  int maxExtraTiles;  // Additional tiles destroyed beyond the rolled tile (0..5)
};

const TwisterConfig twisterConfigs[TWISTER_MODE_COUNT] = {
  {"NONE", "CALIFORNIA",   "0% PER ROLL", "NO TWISTERS",   0, 0},
  {"EASY", "WISCONSIN",    "1% PER ROLL", "1 ROLLED TILE", 1, 0},
  {"MED",  "PENNSYLVANIA", "2% PER ROLL", "1-4 TILES",     2, 3},
  {"HARD", "LOUISIANA",    "4% PER ROLL", "1-6 TILES",     4, 5},
  {"EXT",  "OKLAHOMA",     "8% PER ROLL", "1-6 TILES",     8, 5}
};

// 48x28 pixel map of the contiguous United States
// '.' = outside US, '#' = other US land
// '0'=California, '1'=Wisconsin, '2'=Pennsylvania, '3'=Louisiana, '4'=Oklahoma
#define US_MAP_W 48
#define US_MAP_H 28
const char usPixelMap[US_MAP_H][US_MAP_W + 1] = {
  ".............................................##.",
  "...###......................................###.",
  "..########################..................###.",
  "..#########################...##...........####.",
  "..##########################.####.........#####.",
  "..#########################111.##.......#######.",
  "..########################1111.###.....#######..",
  "..########################1111.####...#######...",
  "..########################1111.####.2#######....",
  ".000#######################111.####22222###.....",
  ".000###############################22222###.....",
  ".0000##############################22222##......",
  "..0000###################################.......",
  "..0000###################################.......",
  "...0000#################################........",
  "...0000############44444444############.........",
  "....0000##############44444###########..........",
  "....0000##############44444##########...........",
  ".....0000###########################............",
  "......000##################333#####.............",
  "............###############333######............",
  "................###########3333#######..........",
  ".................##########3333...#####.........",
  "..................#######..........####.........",
  "....................#####...........####........",
  ".....................###.............###........",
  "......................##..............###.......",
  ".......................................##......."
};

// Twister Event State
#define MAX_TWISTER_TILES 6
#define TWISTER_OUTBREAK_MAX_TILES 4
const unsigned long TWISTER_FRAME_INTERVAL_MS = 750;
const int TWISTER_MAX_ANIM_FRAMES = 30; // Auto-pause after ~30 frames to protect e-ink panel

int twisterTileX[MAX_TWISTER_TILES];
int twisterTileY[MAX_TWISTER_TILES];
int twisterTileCount = 0;
int twisterRevealedCount = 0;
int twisterFrame = 0;
int twisterAnimFramesShown = 0;
unsigned long lastTwisterFrameMs = 0;

GameMode gameMode = MODE_SELECT_PLAYERS;
Difficulty difficulty = DIFF_EASY;
TwisterMode twisterMode = TWISTER_EASY;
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

// --- AUDIO ENGINE: WHIRLWIND-INSPIRED PINBALL THEME (CORE 0 FREERTOS TASK) ---
// Uses ESP32 Core 3.x LEDC hardware PWM (no I2S/ADC conflict with bootloader_random).
// Frequencies are voiced in D4..A5 (294-1175 Hz), the resonant sweet spot of a small 8 ohm 0.25W speaker.
struct NoteStep {
  uint16_t freq;       // Hz (0 = rest)
  uint16_t durationMs; // Total step duration in ms
};

// Note frequencies (Hz)
#define N_REST 0
#define N_C4   262
#define N_Cs4  277
#define N_D4   294
#define N_Eb4  311
#define N_E4   330
#define N_F4   349
#define N_Fs4  370
#define N_G4   392
#define N_Gs4  415
#define N_A4   440
#define N_Bb4  466
#define N_B4   494
#define N_C5   523
#define N_Cs5  554
#define N_D5   587
#define N_Eb5  622
#define N_E5   659
#define N_F5   698
#define N_Fs5  740
#define N_G5   784
#define N_Gs5  831
#define N_A5   880
#define N_Bb5  932
#define N_C6   1047
#define N_D6   1175

// Uptempo (~132 BPM) System 11-style Whirlwind storm pinball theme in D minor.
// Easy to swap with exact MIDI-converted notes if desired: each entry is { freqHz, durationMs }.
const NoteStep whirlwindTheme[] = {
  // Bar 1-2: Swirling storm-gust intro arpeggio (Dm -> A7)
  {N_D4, 115}, {N_F4, 115}, {N_A4, 115}, {N_D5, 115},
  {N_C5, 115}, {N_Bb4, 115}, {N_A4, 115}, {N_G4, 115},
  {N_F4, 115}, {N_G4, 115}, {N_A4, 115}, {N_Bb4, 115},
  {N_A4, 230}, {N_E4, 115}, {N_A4, 115},

  // Bar 3-4: Driving main riff (Dm -> C)
  {N_D5, 230}, {N_D5, 115}, {N_F5, 115}, {N_E5, 230}, {N_D5, 230},
  {N_C5, 230}, {N_C5, 115}, {N_E5, 115}, {N_D5, 230}, {N_C5, 230},

  // Bar 5-6: Storm surge (Bb -> A7)
  {N_Bb4, 230}, {N_Bb4, 115}, {N_D5, 115}, {N_C5, 115}, {N_Bb4, 115}, {N_A4, 230},
  {N_A4, 115}, {N_Cs5, 115}, {N_E5, 115}, {N_G5, 115}, {N_E5, 230}, {N_REST, 230},

  // Bar 7-8: High lead answer ("Feel the Power!" hook)
  {N_A5, 230}, {N_G5, 115}, {N_F5, 115}, {N_E5, 230}, {N_D5, 230},
  {N_F5, 115}, {N_E5, 115}, {N_D5, 115}, {N_C5, 115}, {N_D5, 345}, {N_REST, 115},

  // Bar 9-10: Chromatic whirlwind climb (Gm -> Bb -> A7)
  {N_G4, 115}, {N_Bb4, 115}, {N_D5, 115}, {N_G5, 115},
  {N_F5, 115}, {N_E5, 115}, {N_D5, 115}, {N_C5, 115},
  {N_Bb4, 115}, {N_B4, 115}, {N_C5, 115}, {N_Cs5, 115},
  {N_D5, 115}, {N_E5, 115}, {N_F5, 115}, {N_A5, 115},

  // Bar 11-12: Pinball turnaround cadence into loop
  {N_G5, 230}, {N_F5, 115}, {N_E5, 115}, {N_D5, 230}, {N_Cs5, 230},
  {N_A4, 115}, {N_Cs5, 115}, {N_E5, 115}, {N_A5, 230}, {N_REST, 345}
};
const int WHIRLWIND_THEME_LEN = sizeof(whirlwindTheme) / sizeof(whirlwindTheme[0]);

volatile bool musicPlaying = false;
volatile bool musicRestartRequested = false;

void startMusic(bool restartFromBeginning) {
  if (restartFromBeginning) {
    musicRestartRequested = true;
  }
  musicPlaying = true;
}

void stopMusic() {
  musicPlaying = false;
}

// Runs on Core 0 so e-ink SPI refreshes on Core 1 never stutter the music
void musicTask(void* param) {
  int noteIdx = 0;

  for (;;) {
    if (!musicPlaying) {
      ledcWrite(SPEAKER_PIN, 0);
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }

    if (musicRestartRequested) {
      noteIdx = 0;
      musicRestartRequested = false;
    }

    uint16_t freq = whirlwindTheme[noteIdx].freq;
    uint16_t totalMs = whirlwindTheme[noteIdx].durationMs;
    // Play 82% of step + 18% crisp staccato gap for clean pinball articulation
    uint16_t soundMs = (freq > 0) ? (uint16_t)((totalMs * 82UL) / 100UL) : 0;
    uint16_t gapMs   = totalMs - soundMs;

    if (freq > 0 && soundMs > 0) {
      ledcChangeFrequency(SPEAKER_PIN, freq, SPEAKER_PWM_RES);
      ledcWrite(SPEAKER_PIN, SPEAKER_DUTY);

      uint16_t elapsed = 0;
      while (elapsed < soundMs && musicPlaying && !musicRestartRequested) {
        uint16_t step = (soundMs - elapsed < 10) ? (soundMs - elapsed) : 10;
        vTaskDelay(pdMS_TO_TICKS(step));
        elapsed += step;
      }
    }

    // Silence between notes (and keeps DC at 0V when stopped)
    ledcWrite(SPEAKER_PIN, 0);

    uint16_t gapElapsed = 0;
    while (gapElapsed < gapMs && musicPlaying && !musicRestartRequested) {
      uint16_t step = (gapMs - gapElapsed < 10) ? (gapMs - gapElapsed) : 10;
      vTaskDelay(pdMS_TO_TICKS(step));
      gapElapsed += step;
    }

    if (musicPlaying && !musicRestartRequested) {
      noteIdx = (noteIdx + 1) % WHIRLWIND_THEME_LEN;
    }
  }
}

void initAudio() {
  ledcAttach(SPEAKER_PIN, 2000, SPEAKER_PWM_RES);
  ledcWrite(SPEAKER_PIN, 0);
  xTaskCreatePinnedToCore(
    musicTask,
    "MusicTask",
    2048,
    NULL,
    1,
    NULL,
    0 // Pin audio loop to Core 0 (Arduino loop + e-ink run on Core 1)
  );
}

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
  initAudio();
  startMusic(true); // Play Whirlwind theme during pre-game setup screens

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
      gameMode = MODE_SELECT_TWISTER;
      // Default twister preset to match chosen difficulty (still freely changeable to NONE/EASY/MED/HARD)
      twisterMode = static_cast<TwisterMode>(static_cast<int>(difficulty) + 1);
      partialRefreshCount = 0;
      drawTwisterSelectScreen(true);
      syncButtonsAfterRefresh();
    }
  }
  else if (gameMode == MODE_SELECT_TWISTER) {
    if (rollPressed) {
      twisterMode = static_cast<TwisterMode>((static_cast<int>(twisterMode) + 1) % TWISTER_MODE_COUNT);
      updateTwisterSelectDisplay();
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
      stopMusic(); // Stop setup theme once gameplay begins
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
  else if (gameMode == MODE_TWISTER) {
    // Roll button skips remaining suspense reveal first, then dismisses WITHOUT advancing the turn
    if (rollPressed) {
      if (twisterRevealedCount < twisterTileCount) {
        twisterRevealedCount = twisterTileCount;
        twisterFrame = (twisterFrame + 1) % 3;
        drawTwisterScreen(false);
        lastTwisterFrameMs = millis();
        twisterAnimFramesShown++;
      } else {
        stopMusic(); // Silence twister theme when dismissed
        gameMode = MODE_PLAYING;
        partialRefreshCount = 0;
        drawScreen(true); // Full refresh clears any animation ghosting
      }
      syncButtonsAfterRefresh();
    }
    else if (twisterAnimFramesShown < TWISTER_MAX_ANIM_FRAMES &&
             (millis() - lastTwisterFrameMs >= TWISTER_FRAME_INTERVAL_MS)) {
      twisterFrame = (twisterFrame + 1) % 3;
      // Reveal one additional destroyed tile on every other refresh for extra suspense
      if (twisterRevealedCount < twisterTileCount && (twisterAnimFramesShown % 2 == 0)) {
        twisterRevealedCount++;
      }
      drawTwisterScreen(false);
      lastTwisterFrameMs = millis();
      twisterAnimFramesShown++;
      syncButtonsAfterRefresh();
    }
  }
  else {
    // Roll button ONLY works until all players have rolled this season
    if (rollPressed && !seasonRollsDone) {
      handleRollPress();
      if (maybeTriggerTwister()) {
        gameMode = MODE_TWISTER;
        twisterFrame = 0;
        twisterRevealedCount = 1; // Always start by showing the rolled tile first
        twisterAnimFramesShown = 1;
        partialRefreshCount = 0;
        startMusic(true); // Start Whirlwind theme back up for the duration of the twister
        drawTwisterScreen(true); // Full refresh acts like a storm flash and clears gameplay screen
        lastTwisterFrameMs = millis();
      } else {
        updateDisplay();
      }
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

bool isTwisterTileListed(int x, int y) {
  for (int i = 0; i < twisterTileCount; i++) {
    if (twisterTileX[i] == x && twisterTileY[i] == y) {
      return true;
    }
  }
  return false;
}

bool maybeTriggerTwister() {
  const TwisterConfig& cfg = twisterConfigs[twisterMode];
  if (cfg.twisterChance <= 0) return false;
  if ((int)(esp_random() % 100) >= cfg.twisterChance) return false;

  // Tile 0 is always the rolled tile (die1, die2) on the 10x10 board
  twisterTileX[0] = die1;
  twisterTileY[0] = die2;
  twisterTileCount = 1;

  if (cfg.maxExtraTiles > 0) {
    int extra = esp_random() % (cfg.maxExtraTiles + 1); // 0..maxExtraTiles
    bool contiguous = (esp_random() % 2 == 0);          // 50/50 path vs random across map

    static const int8_t dx[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
    static const int8_t dy[8] = {-1, -1, -1, 0, 0, 1, 1, 1};

    for (int step = 0; step < extra && twisterTileCount < MAX_TWISTER_TILES; step++) {
      if (contiguous) {
        int candX[8];
        int candY[8];
        int candCount = 0;

        // Try extending from the most recently added tile (fall back to earlier tiles if boxed in)
        for (int anchor = twisterTileCount - 1; anchor >= 0 && candCount == 0; anchor--) {
          for (int dir = 0; dir < 8; dir++) {
            int nx = twisterTileX[anchor] + dx[dir];
            int ny = twisterTileY[anchor] + dy[dir];
            if (nx >= 1 && nx <= 10 && ny >= 1 && ny <= 10 && !isTwisterTileListed(nx, ny)) {
              candX[candCount] = nx;
              candY[candCount] = ny;
              candCount++;
            }
          }
        }

        if (candCount > 0) {
          int pick = esp_random() % candCount;
          twisterTileX[twisterTileCount] = candX[pick];
          twisterTileY[twisterTileCount] = candY[pick];
          twisterTileCount++;
        }
      } else {
        int rx, ry;
        do {
          rx = (esp_random() % 10) + 1;
          ry = (esp_random() % 10) + 1;
        } while (isTwisterTileListed(rx, ry));

        twisterTileX[twisterTileCount] = rx;
        twisterTileY[twisterTileCount] = ry;
        twisterTileCount++;
      }
    }
  }

  return true;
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

void updateTwisterSelectDisplay() {
  partialRefreshCount++;
  if (partialRefreshCount >= 8) {
    partialRefreshCount = 0;
    drawTwisterSelectScreen(true);
  } else {
    drawTwisterSelectScreen(false);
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
    printCentered("ROLL BUTTON:  Change Players", 200, 226);
    printCentered("SEASON BUTTON:  Select Difficulty", 200, 254);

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
    printCentered("SEASON BUTTON:  Start Game", 200, 268);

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
    printCentered("SEASON BUTTON:  Select Twister", 200, 268);

  } while (display.nextPage());
}

void drawUSMapWithState(int x0, int y0, int scale, int stateDigit) {
  char targetChar = '0' + stateDigit;
  for (int my = 0; my < US_MAP_H; my++) {
    for (int mx = 0; mx < US_MAP_W; mx++) {
      char c = usPixelMap[my][mx];
      if (c == '.') continue;

      int px = x0 + (mx * scale);
      int py = y0 + (my * scale);

      if (c == targetChar) {
        display.fillRect(px, py, scale, scale, GxEPD_BLACK);
      } else {
        bool up    = (my == 0)            || (usPixelMap[my - 1][mx] == '.');
        bool down  = (my == US_MAP_H - 1) || (usPixelMap[my + 1][mx] == '.');
        bool left  = (mx == 0)            || (usPixelMap[my][mx - 1] == '.');
        bool right = (mx == US_MAP_W - 1) || (usPixelMap[my][mx + 1] == '.');

        if (up)    display.fillRect(px, py, scale, 2, GxEPD_BLACK);
        if (down)  display.fillRect(px, py + scale - 2, scale, 2, GxEPD_BLACK);
        if (left)  display.fillRect(px, py, 2, scale, GxEPD_BLACK);
        if (right) display.fillRect(px + scale - 2, py, 2, scale, GxEPD_BLACK);
      }
    }
  }
}

void drawTwisterSelectScreen(bool fullRefresh) {
  if (fullRefresh) {
    display.setFullWindow();
  } else {
    display.setPartialWindow(0, 0, display.width(), display.height());
  }

  const TwisterConfig& activeCfg = twisterConfigs[twisterMode];

  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);

    display.drawRoundRect(16, 16, 368, 268, 10, GxEPD_BLACK);

    display.setFont(&FreeSansBold18pt7b);
    printCentered("TWISTER MODE", 200, 54);
    display.drawFastHLine(40, 63, 320, GxEPD_BLACK);

    // Five side-by-side option cards: NONE, EASY, MED, HARD, EXT
    for (int t = 0; t < TWISTER_MODE_COUNT; t++) {
      int bx = 28 + (t * 70);
      int by = 70;
      int bw = 64;
      int bh = 48;

      if (t == static_cast<int>(twisterMode)) {
        display.fillRoundRect(bx, by, bw, bh, 7, GxEPD_BLACK);
        display.setTextColor(GxEPD_WHITE);
      } else {
        display.drawRoundRect(bx, by, bw, bh, 7, GxEPD_BLACK);
        display.setTextColor(GxEPD_BLACK);
      }

      display.setFont(&FreeSansBold9pt7b);
      printCentered(twisterConfigs[t].boxLabel, bx + (bw / 2), by + 20);

      char pctBuf[12];
      snprintf(pctBuf, sizeof(pctBuf), "%d%%", twisterConfigs[t].twisterChance);
      printCentered(pctBuf, bx + (bw / 2), by + 40);
    }

    // Left: 48x28 contiguous US pixel map (144x84 px) with active state highlighted
    drawUSMapWithState(28, 130, 3, static_cast<int>(twisterMode));

    // Right: State badge + twister probability & tile summary
    display.fillRoundRect(194, 134, 168, 26, 5, GxEPD_BLACK);
    display.setTextColor(GxEPD_WHITE);
    display.setFont(&FreeSansBold9pt7b);
    printCentered(activeCfg.stateName, 278, 153);

    display.setTextColor(GxEPD_BLACK);
    printCentered(activeCfg.rateSummary, 278, 184);
    printCentered(activeCfg.tileSummary, 278, 208);

    display.drawFastHLine(40, 224, 320, GxEPD_BLACK);

    display.setFont(&FreeSansBold9pt7b);
    printCentered("ROLL BUTTON:  Change Twister", 200, 246);
    printCentered("SEASON BUTTON:  Place Blockers", 200, 270);

  } while (display.nextPage());
}

void drawPixelBlock(int gx, int gy, uint16_t color) {
  display.fillRect(gx * 4, gy * 4, 4, 4, color);
}

// Tiny 8x6 pixel-art flying cow silhouette (2x2 px per sprite pixel = 16x12 px)
void drawPixelCow(int x, int y, bool flipX) {
  static const uint8_t cowSprite[6] = {
    0b01111010, // body + head
    0b11011111, // tail + spotted back + snout
    0b01110110, // belly + neck
    0b01111100, // underside
    0b01000100, // legs
    0b10000010  // hooves kicked out in the wind
  };
  for (int row = 0; row < 6; row++) {
    for (int col = 0; col < 8; col++) {
      int bit = flipX ? col : (7 - col);
      if (cowSprite[row] & (1 << bit)) {
        display.fillRect(x + (col * 2), y + (row * 2), 2, 2, GxEPD_BLACK);
      }
    }
  }
}

void drawPixelTwisterBackground(int frame) {
  // 1. Churning pixel-art storm cloud deck across top (400x300 = 100x75 of 4x4 blocks)
  for (int gx = 0; gx < 100; gx++) {
    int shiftX = gx + (frame * 3);
    int wave = (int)(2.5f * sinf(shiftX * 0.28f) + 1.5f * cosf(shiftX * 0.13f));
    int cloudBottom = 9 + wave; // y ~ 24..52 px
    if (gx < 34) {
      cloudBottom += 2; // Thicker supercell wall cloud over the funnel
    }

    for (int gy = 0; gy < cloudBottom; gy++) {
      // Solid storm core with dithered lower fringe
      if (gy < cloudBottom - 2 || ((gx + gy + frame) % 2 == 0)) {
        drawPixelBlock(gx, gy, GxEPD_BLACK);
      }
    }
  }

  // 2. Jagged pixel-art lightning bolt (alternates position/visibility across frames)
  if (frame == 1) {
    static const int8_t boltX[7] = {5, 4, 6, 4, 5, 3, 4};
    for (int i = 0; i < 7; i++) {
      drawPixelBlock(boltX[i], 10 + i * 2, GxEPD_BLACK);
      drawPixelBlock(boltX[i], 11 + i * 2, GxEPD_BLACK);
    }
  } else if (frame == 2) {
    static const int8_t boltX[6] = {94, 93, 95, 93, 94, 92};
    for (int i = 0; i < 6; i++) {
      drawPixelBlock(boltX[i], 9 + i * 2, GxEPD_BLACK);
      drawPixelBlock(boltX[i], 10 + i * 2, GxEPD_BLACK);
    }
  }

  // 3. Animated swirling pixel-art tornado funnel on the left (gy = 7..67, tucked into cloud)
  float phase = frame * 2.094395f; // 2*PI/3 for seamless 3-frame GIF loop
  for (int gy = 7; gy <= 67; gy++) {
    float t = (float)(gy - 7) / 60.0f; // 0 inside cloud base -> 1 at ground
    // Taper from wide wall-cloud mouth (halfW=14 blocks) to tight tip (halfW=2 blocks)
    float halfW = 14.0f * powf(1.0f - t, 1.4f) + 2.0f;
    // Dramatic swaying S-bend + per-frame snake oscillation
    float center = 14.5f + 3.0f * sinf(t * 4.4f + phase) - (t * 2.2f);

    int left  = (int)roundf(center - halfW);
    int right = (int)roundf(center + halfW);
    if (left < 0) left = 0;
    if (right > 99) right = 99;

    for (int gx = left; gx <= right; gx++) {
      bool onEdge = (gx == left || gx == right);
      // Steep diagonal spinning vortex bands shift across the 3 frames
      bool swirlHighlight = (gy >= 11) && (((gx + (gy / 2) + frame * 2) % 5) == 0) && !onEdge;
      if (!swirlHighlight) {
        drawPixelBlock(gx, gy, GxEPD_BLACK);
      }
    }

    // Horizontal wind-ring pixels spinning off the funnel edges
    if (gy >= 12 && ((gy + frame * 2) % 6 == 0)) {
      if (left >= 2) drawPixelBlock(left - 2, gy, GxEPD_BLACK);
      if (right <= 97) drawPixelBlock(right + 2, gy, GxEPD_BLACK);
    }
  }

  // 4. Touchdown dust vortex & ground prairie line along the bottom (gy = 64..74)
  int baseCenter = 12 + (frame - 1);
  for (int gy = 64; gy < 75; gy++) {
    int spread = 6 + (gy - 64) * 2;
    for (int gx = baseCenter - spread; gx <= baseCenter + spread; gx++) {
      if (gx >= 0 && gx < 100 && ((gx + gy + frame) % 2 == 0)) {
        drawPixelBlock(gx, gy, GxEPD_BLACK);
      }
    }
  }

  // Ground horizon strip with blowing debris across full bottom
  for (int gx = 0; gx < 100; gx++) {
    drawPixelBlock(gx, 73, GxEPD_BLACK);
    if (((gx + frame * 2) % 3) != 0) {
      drawPixelBlock(gx, 74, GxEPD_BLACK);
    }
  }

  // 5. Orbiting pixel-art debris chunks + tiny flying cow
  static const int8_t debrisX[3][6] = {
    {2, 26, 4, 24, 34, 62},
    {4, 24, 2, 26, 42, 74},
    {1, 27, 5, 22, 50, 86}
  };
  static const int8_t debrisY[3][6] = {
    {22, 30, 48, 56, 70, 69},
    {18, 36, 44, 60, 69, 71},
    {26, 26, 52, 52, 71, 69}
  };
  for (int i = 0; i < 6; i++) {
    drawPixelBlock(debrisX[frame][i], debrisY[frame][i], GxEPD_BLACK);
    if (i % 2 == 0) {
      drawPixelBlock(debrisX[frame][i] + 1, debrisY[frame][i], GxEPD_BLACK);
    }
  }

  // Flying cow orbiting the funnel!
  static const int cowPosX[3] = {8, 86, 16};
  static const int cowPosY[3] = {124, 152, 186};
  drawPixelCow(cowPosX[frame], cowPosY[frame], frame == 1);

  // Wind streaks along right margin
  for (int i = 0; i < 4; i++) {
    int sy = 64 + i * 52 + (frame * 12);
    if (sy < 260) {
      display.fillRect(393, sy, 6, 3, GxEPD_BLACK);
    }
  }
}

void drawTwisterScreen(bool fullRefresh) {
  if (fullRefresh) {
    display.setFullWindow();
  } else {
    display.setPartialWindow(0, 0, display.width(), display.height());
  }

  const int visibleCount = (twisterRevealedCount > twisterTileCount)
                             ? twisterTileCount
                             : twisterRevealedCount;

  // Dynamic banner escalates live as additional tiles are revealed:
  //   1 tile    -> TWISTER!
  //   2-4 tiles -> TWISTER OUTBREAK
  //   5-6 tiles -> TWISTER SUPER OUTBREAK
  const char* bannerTitle;
  bool useCompactBannerFont = false;
  if (visibleCount <= 1) {
    bannerTitle = "TWISTER!";
  } else if (visibleCount <= TWISTER_OUTBREAK_MAX_TILES) {
    bannerTitle = "TWISTER OUTBREAK";
  } else {
    bannerTitle = "TWISTER SUPER OUTBREAK";
    useCompactBannerFont = true;
  }

  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);

    // Background: 3-frame animated pixel-art twister storm
    drawPixelTwisterBackground(twisterFrame);

    // Foreground destruction card floating over the storm (x: 108..392, y: 44..266)
    const int cx = 108;
    const int cy = 44;
    const int cw = 284;
    const int ch = 222;
    const int cardCenterX = cx + (cw / 2); // 250

    // Drop shadow + white halo + thick border
    display.fillRoundRect(cx + 4, cy + 4, cw, ch, 8, GxEPD_BLACK);
    display.fillRoundRect(cx - 2, cy - 2, cw + 4, ch + 4, 10, GxEPD_WHITE);
    display.drawRoundRect(cx, cy, cw, ch, 8, GxEPD_BLACK);
    display.drawRoundRect(cx + 1, cy + 1, cw - 2, ch - 2, 7, GxEPD_BLACK);

    // Inverted banner bar at top of foreground card
    display.fillRoundRect(cx + 4, cy + 4, cw - 8, 30, 5, GxEPD_BLACK);
    display.setTextColor(GxEPD_WHITE);
    if (useCompactBannerFont) {
      display.setFont(&FreeSansBold9pt7b);
      printCentered(bannerTitle, cardCenterX, cy + 25);
    } else {
      display.setFont(&FreeSansBold12pt7b);
      printCentered(bannerTitle, cardCenterX, cy + 27);
    }
    display.setTextColor(GxEPD_BLACK);

    // --- LEFT SIDE OF CARD: MINI 10x10 BOARD MAP ---
    const int gx = 132;
    const int gy = 100;
    const int cell = 11;
    const int gridSize = cell * 10; // 110x110 px

    // Tiny axis labels (1..10) so players can match their physical 10x10 board
    display.setFont();
    display.setCursor(gx + 3, gy - 9);
    display.print("1");
    display.setCursor(gx + (4 * cell) + 3, gy - 9);
    display.print("5");
    display.setCursor(gx + (9 * cell) - 1, gy - 9);
    display.print("10");

    display.setCursor(gx - 8, gy + 2);
    display.print("1");
    display.setCursor(gx - 8, gy + (4 * cell) + 2);
    display.print("5");
    display.setCursor(gx - 14, gy + (9 * cell) + 2);
    display.print("10");

    // Draw 10x10 grid frame and lines
    display.drawRect(gx, gy, gridSize + 1, gridSize + 1, GxEPD_BLACK);
    for (int i = 1; i < 10; i++) {
      display.drawFastVLine(gx + i * cell, gy, gridSize, GxEPD_BLACK);
      display.drawFastHLine(gx, gy + i * cell, gridSize, GxEPD_BLACK);
    }

    // Highlight revealed destroyed tiles in solid black with a white X
    for (int i = 0; i < visibleCount; i++) {
      int tx = gx + (twisterTileX[i] - 1) * cell;
      int ty = gy + (twisterTileY[i] - 1) * cell;
      display.fillRect(tx + 1, ty + 1, cell - 1, cell - 1, GxEPD_BLACK);
      display.drawLine(tx + 2, ty + 2, tx + cell - 2, ty + cell - 2, GxEPD_WHITE);
      display.drawLine(tx + cell - 2, ty + 2, tx + 2, ty + cell - 2, GxEPD_WHITE);
    }

    // --- RIGHT SIDE OF CARD: TRIGGER ROLL & DESTROYED TILE COORDINATES ---
    const int rightCenterX = 319;
    char buf[28];

    display.setFont(&FreeSansBold9pt7b);
    snprintf(buf, sizeof(buf), "P%d: %d + %d", currentPlayer, die1, die2);
    printCentered(buf, rightCenterX, 102);

    display.drawFastHLine(258, 110, 122, GxEPD_BLACK);
    printCentered("DESTROYED:", rightCenterX, 129);

    if (twisterTileCount == 1) {
      display.setFont(&FreeSansBold12pt7b);
      snprintf(buf, sizeof(buf), "(%d, %d)", twisterTileX[0], twisterTileY[0]);
      printCentered(buf, rightCenterX, 174);
    } else if (twisterTileCount <= 3) {
      display.setFont(&FreeSansBold9pt7b);
      for (int i = 0; i < visibleCount; i++) {
        snprintf(buf, sizeof(buf), "(%d, %d)", twisterTileX[i], twisterTileY[i]);
        printCentered(buf, rightCenterX, 154 + (i * 24));
      }
    } else {
      // 2-column layout fits 4-6 tile coordinates cleanly without crowding the footer
      display.setFont(&FreeSansBold9pt7b);
      static const int colX[2] = {284, 353};
      for (int i = 0; i < visibleCount; i++) {
        int col = i % 2;
        int row = i / 2;
        snprintf(buf, sizeof(buf), "(%d,%d)", twisterTileX[i], twisterTileY[i]);
        printCentered(buf, colX[col], 154 + (row * 24));
      }
    }

    // --- BOTTOM FOOTER OF CARD ---
    display.drawFastHLine(cx + 12, 228, cw - 24, GxEPD_BLACK);
    display.setFont(&FreeSansBold9pt7b);
    if (visibleCount < twisterTileCount) {
      printCentered("STORM MOVING...", cardCenterX, 252);
    } else {
      printCentered("PRESS ROLL TO DISMISS", cardCenterX, 252);
    }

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
