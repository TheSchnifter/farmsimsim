# Farm Sim: The Board Game

A tabletop farming economy game played on a **10×10 grid**, paired with an ESP32 + 4.2" e-ink companion device ([sketch_dec22a.ino](sketch_dec22a/sketch_dec22a.ino)) that manages turns, seasons, 2d10 land rolls, live Corn & Soybeans market charts, scaling house upgrade prices, animated Twister disasters, and audio.

---

## Objective

Build up your farm, manage crops and cattle through shifting seasons and markets, survive potential twisters, and be the **first player to purchase the Level 3 House upgrade**.

---

## Game Setup

Each player starts with **$50**.

Use the ESP32 companion device (**Roll** cycles/rolls, **Season** confirms/advances) to walk through the 4 pre-game setup screens (the storm theme plays throughout setup and stops once Year 1 begins):

1. **Select Players (`2–4`)** — Choose the number of players. Roll dice (or agree) to decide who is Player 1.
2. **Select Difficulty (House Upgrade Pricing)** — Sets how steeply house upgrade prices climb over the game along an S-curve (prices update at the start of each new year and cap at the target year):

   | Difficulty | Scaling Horizon | Level 1 (Y1 → Cap) | Level 2 (Y1 → Cap) | Level 3 (Y1 → Cap) |
   | :--- | :---: | :---: | :---: | :---: |
   | **Easy** | 10 Years | `$10 → $25` | `$25 → $50` | `$50 → $100` |
   | **Medium** | 15 Years | `$15 → $50` | `$35 → $100` | `$65 → $200` |
   | **Hard** | 20 Years | `$20 → $100` | `$45 → $200` | `$85 → $400` |

3. **Select Twister Mode** — Independently sets the chance and severity of random Twister disasters on gameplay rolls (defaults to match your chosen difficulty, and can be set to any of the 5 tiers):

   | Mode | State | Chance / Roll | Tiles Destroyed | Possible Banners |
   | :--- | :--- | :---: | :---: | :--- |
   | **None** | California | `0%` | None | Disasters disabled |
   | **Easy** | Wisconsin | `1%` | `1` tile | `TWISTER!` |
   | **Med** | Pennsylvania | `2%` | `1–4` tiles | `TWISTER!`, `TWISTER OUTBREAK` |
   | **Hard** | Louisiana | `4%` | `1–6` tiles | `TWISTER!`, `TWISTER OUTBREAK`, `TWISTER SUPER OUTBREAK` |
   | **Ext** | Oklahoma | `8%` | `1–6` tiles | `TWISTER!`, `TWISTER OUTBREAK`, `TWISTER SUPER OUTBREAK` |

4. **Place Blockers** — Press **Roll** to generate 2d10 coordinates on the 10×10 board and place your starting blocker tiles. When finished placing blockers, press **Season** to begin **Year 1 — Winter**.

---

## Seasons & Crop Market

- Each year has **4 seasons** in order: **Winter → Spring → Summer → Fall**. The game begins in **Year 1, Winter**.
- Every player takes **1 turn per season**. Once all players have rolled, press **Season** on the companion device to advance to the next season (after Fall, the year increments and house upgrade prices update).
- **Crop Market (Corn & Soybeans):**
  - Both **Corn** and **Soybeans** start the game at **$4** per unit.
  - At the start of each new season, each crop independently shifts by **+$1 or −$1** (clamped between **$1 and $8**), tracked on an 8-season price history chart on the display.

---

## Turn Structure

On your turn, follow these steps in order:

1. **Land Roll (`2d10`)**
   - Press **Roll** on the companion device to roll two 10-sided dice (`die1 + die2`) to determine whether property is for sale (and which coordinate on the 10×10 grid is rolled).
   - *If a **Twister** triggers on this roll, resolve it immediately before continuing your turn (see **Twister Events** below).*
2. **Collect Cow Income**
   - If you own cattle, collect **$1 per cow field** immediately after your land roll.
3. **Sell Stored Grain (Optional)**
   - You may sell grain stored in your **silos** at the current season's market price (only on your turn, after your land roll).
4. **Seasonal Crop Action**
   - **Spring (Planting):** You may plant crops on your fields for **$3 per tile**.
   - **Fall (Harvesting):** Harvest your planted crops.
     - **Connected Field Bonus:** Any set of **4 fields connected by touching borders** earns **+50% yield** (counted in sets of 4 connected fields).
     - Harvested grain may be stored in your **silos** (up to **5 units of grain per silo**). Any grain you cannot store in silos is immediately sold at the current Fall market price.
   - **Winter / Summer:** No planting or harvesting.
5. **Trading (Optional)**
   - You may trade with other players **only on your own turn**.
6. **Build on Your Farm Yard (End of Turn)**
   - Purchase farm buildings, livestock, or **at most 1 House Upgrade per turn** at the current year's displayed price (**L1**, **L2**, or **L3**).
   - **Barn / Pasture Rule:** Each **barn** upgrade must have a matching **cow pasture**.

---

## Costs & Quick Reference

| Item | Cost | Notes |
| :--- | :---: | :--- |
| **Planting Crops** | `$3` / tile | Spring only; harvested in Fall |
| **Cows** | `$2` / unit | Pays `$1` per cow field every season after your land roll |
| **Barn** | `$5` / unit | Must have a matching cow pasture |
| **Silo** | `$5` / unit | Stores up to `5` units of grain |
| **House L1 / L2 / L3** | Dynamic | Scales by year & difficulty; max **1 house upgrade per turn**; reaching **L3 wins** |

---

## Twister Events

Twisters can strike on any player's gameplay land roll in **any season** (never during blocker setup) based on the chosen **Twister Mode**.

- **Target Tiles (10×10 Grid):**
  - The rolled tile `(die1, die2)` is always hit first.
  - In **Med** (`1–4` tiles), **Hard** (`1–6` tiles), and **Ext** (`1–6` tiles), any additional tiles are chosen with a **50/50** chance of either:
    - a **contiguous tornado path** (stepping to adjacent/diagonal tiles from the storm track), or
    - **random tiles** scattered across the 10×10 board.
- **Suspense Reveal & Escalating Banners:**
  - The display switches to an animated 3-frame pixel-art tornado with the theme music playing, revealing each additional hit tile on every other frame (`STORM MOVING...`) on both a mini 10×10 board map and a coordinate list:
    - **1 tile:** `TWISTER!`
    - **2–4 tiles:** `TWISTER OUTBREAK`
    - **5–6 tiles:** `TWISTER SUPER OUTBREAK`
- **Resolving Damage:**
  - Every indicated tile `(X, Y)` on the 10×10 grid is destroyed—clear any crops, pastures, or improvements on those tiles.
- **Dismissing the Twister:**
  - Pressing **Roll** while tiles are still revealing immediately reveals all remaining tiles so nothing is missed.
  - Pressing **Roll** once all tiles are shown (`PRESS ROLL TO DISMISS`) silences the music and returns to the gameplay screen showing the current player's roll **without advancing the turn or season**, giving everyone time to resolve the board before play continues.

---

## Companion Hardware (ESP32)

Built for a **30-pin DOIT ESP32 DEVKIT V1** with a **Waveshare 4.2" B/W e-ink display (GDEY042T81, 400×300)** using `GxEPD2` and `Adafruit_GFX`:

| Component | ESP32 Pin | Notes |
| :--- | :--- | :--- |
| **EPD CS / DC / RST / BUSY** | `D5` / `TX2 (17)` / `RX2 (16)` / `D4` | Hardware VSPI (`D18` SCK, `D23` MOSI) |
| **Roll Button** | `D25` (to `GND`) | `INPUT_PULLUP`, edge-triggered & debounced |
| **Next Season Button** | `D26` (to `GND`) | `INPUT_PULLUP`, edge-triggered & debounced |
| **Speaker (8 Ω, 0.25 W)** | `D27` → `100–150 Ω` resistor → `+`, `−` → `GND` | Core 0 LEDC PWM (25% duty); resistor protects GPIO (`40 mA` max) |
