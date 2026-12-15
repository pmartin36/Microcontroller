#include <Adafruit_NeoPixel.h>
#include <Arduino.h>
#include <Preferences.h>
#include "constants.hpp"
#include "display_setters.hpp"
#include "fireworks.hpp"

void onPress();
void onRelease();
void showPushCount();
void enterSettingMode();
void exitSettingMode();
void settingLoop();
void handleButton(int button);
void debugLoop();
void onDebugRelease();
void toggleFireworksMode();
void playNextFireworkEffect();
void startFireworkEffect(int effect);
void stopFireworkEffect();
void drawFireworkEffect();
bool dayCounted(const struct tm& t);
uint32_t flashedRingColor(uint32_t color);
void syncClockIfDue();
float activePulse();
void scrollToward(float target);
float scrollOffset();
void drawCountAndScore(int scrollRows);
void setOuterRing(uint32_t color);
void drawOuterRingTail();
int sequenceTarget();
unsigned long stageLeft();
void updateScore(const struct tm& t);
uint8_t scorePercent(bool countToday);

Adafruit_NeoPixel numStrip(total_lights, LIGHT_PIN, NEO_GRB + NEO_KHZ800);
Adafruit_NeoPixel fireworkStrip(total_firework_lights, FIREWORK_PIN, NEO_GRB + NEO_KHZ800);

bool lastStable = LOW;
bool lastReading = LOW;
unsigned long lastChange = 0;

bool clockEnabled = false;
unsigned long lastSyncAttempt = 0;
// a press starts a sequence at sequenceStart: the count scrolls in and holds, then the score scrolls in below
// it pushing the count out, then everything scrolls back to the clock; each stage is count_scroll_ms plus
// sequenceStageMs long
bool sequenceShowing = false;
unsigned long sequenceStart = 0;
unsigned long sequenceStageMs = sequence_stage_ms;
int pushCount = 0;
int shownCount = 0;
unsigned long pressStart = 0;

// the push count sits one blank row above the clock and the score one blank row above the count, and all
// scroll down together
constexpr int count_scroll_rows = glyph_height + 1;
constexpr int score_scroll_rows = 2 * count_scroll_rows;
float scrollFrom = 0;
float scrollTo = 0;
unsigned long scrollStart = 0;

// the count goes up only on the first press of each day's active window; that press lands on the
// previous count, then reveals the new one in white with a sloshing rainbow wave, and the score that follows
// shows in white with the wave too
bool revealCount = false;
unsigned long countingPressTime = 0;
int countBeforePress = 0;
int32_t lastCountedDay = 0;

// the habit score through scoreDay, the last window day it includes, in epochDay form; 0 until it is first set
float habitScore = 0;
int32_t scoreDay = 0;
uint8_t shownScore = 0;
const float score_daily_keep = powf(0.5f, 1 / score_half_life_days);

Preferences prefs;
uint8_t activeHour = default_active_hour;

bool settingMode = false;
uint8_t savedActiveHour = default_active_hour;
unsigned long lastSettingInteraction = 0;
unsigned long lastSettingTap = 0;

bool debugMode = false;

// the counting press plays a random firework effect; debug fireworks mode, which a long press toggles, shows
// only the snake on the matrix, shows the red tail ring between effects, and plays the next effect on each press
bool fireworksMode = false;
bool longPressHandled = false;
int nextFireworkEffect = 0;
int playingFireworkEffect = -1;
unsigned long fireworkEffectStart = 0;
uint32_t fireworkEffectSeed = 0;

// a press that does not count flashes the outer ring red until the day is counted, green after
bool ringFlashing = false;
unsigned long ringFlashStart = 0;
uint32_t ringFlashColor = 0;

// the color setOuterRing last sent; ring_color_unknown makes the next call send whatever it is given
constexpr uint32_t ring_color_unknown = 0xFFFFFFFF;
uint32_t shownRingColor = 0;

bool buttonSettled(int button) {
  return digitalRead(button) == lastStable
      && millis() - lastChange > DEBOUNCE_MS;
}

void setup() {
  Serial.begin(115200);
  
  pinMode(ONBOARD_LED_PIN, OUTPUT);
  pinMode(LIGHT_PIN, OUTPUT);
  pinMode(FIREWORK_PIN, OUTPUT);
  pinMode(INPUT_BUTTON_PIN, INPUT_PULLDOWN);
  pinMode(DEBUG_PIN, INPUT_PULLUP);

  debugMode = digitalRead(DEBUG_PIN) == LOW;

  prefs.begin("sleepbutton", false);
  activeHour = prefs.getUChar("start_hour", default_active_hour);
  pushCount = prefs.getInt("push_count", 0);
  lastCountedDay = prefs.getInt("counted_day", 0);
  habitScore = prefs.getFloat("score", 0);
  scoreDay = prefs.getInt("score_day", 0);

  numStrip.begin();
  numStrip.setBrightness(50);
  numStrip.clear();

  if(!debugMode) {
    setDisplayAsClockPlaceholder(numStrip, numStrip.Color(0, 0, clock_digit_level), numStrip.Color(0, 0, clock_colon_level));
    numStrip.show();

    clockEnabled = syncClockWithRetries();
    lastSyncAttempt = millis();
  }

  fireworkStrip.begin();
  fireworkStrip.setBrightness(50);
  fireworkStrip.clear();

  fireworkStrip.show();
}

void loop() {
  // button press
  handleButton(INPUT_BUTTON_PIN);
  if(debugMode) {
    debugLoop();
    return;
  }
  if(!buttonSettled(INPUT_BUTTON_PIN)) return;

  if(!settingMode && lastStable == HIGH && millis() - pressStart >= long_press_ms) {
    enterSettingMode();
  }
  if(settingMode) {
    setOuterRing(0);
    settingLoop();
    delay(20);
    return;
  }

  syncClockIfDue();

  scrollToward(sequenceTarget());
  int scrollRows = lroundf(scrollOffset());

  numStrip.clear();
  uint32_t digitColor = numStrip.Color(0, 0, clock_digit_level);
  uint32_t colonColor = numStrip.Color(0, 0, clock_colon_level);

  uint32_t ringColor = 0;
  bool ringTail = false;

  struct tm t;
  if(clockEnabled && getLocalTime(&t)) {
    updateScore(t);

    if(isActiveTime(t, activeHour)) {
      // the clock pulses through the window, red until the day's press and green after; until the press,
      // a red tail goes around the outer ring
      float pulse = activePulse();
      if(dayCounted(t)) {
        digitColor = numStrip.Color(0, clock_digit_level * pulse, 0);
        colonColor = numStrip.Color(0, clock_colon_level * pulse, 0);
      }
      else {
        digitColor = numStrip.Color(clock_digit_level * pulse, 0, 0);
        colonColor = numStrip.Color(clock_colon_level * pulse, 0, 0);
        ringTail = true;
      }
    }
    else if(dayCounted(t)) {
      // green from the day's press until midnight, blue otherwise
      digitColor = numStrip.Color(0, clock_digit_level, 0);
      colonColor = numStrip.Color(0, clock_colon_level, 0);
    }

    setDisplayAsClockTime(&t, numStrip, digitColor, colonColor, scrollRows);
  }
  else {
    setDisplayAsClockPlaceholder(numStrip, digitColor, colonColor, scrollRows);
  }
  drawCountAndScore(scrollRows);
  numStrip.show();

  if(playingFireworkEffect >= 0) {
    drawFireworkEffect();
  }
  else if(ringTail) {
    drawOuterRingTail();
  }
  else {
    // the outer firework ring is dark outside the tail, apart from flashes
    setOuterRing(flashedRingColor(ringColor));
  }

  delay(20);
}

void syncClockIfDue() {
  if(millis() - lastSyncAttempt < clock_sync_interval_ms) return;

  struct tm t;
  if(getLocalTime(&t, 0) && isActiveTime(t, activeHour)) return;

  lastSyncAttempt = millis();
  if(syncClockWithRetries()) {
    clockEnabled = true;
  }
}

// whether the day's press has happened: through the active window that is the window's day, and after it
// the calendar day, so the day stays counted until midnight
bool dayCounted(const struct tm& t) {
  int32_t day = isActiveTime(t, activeHour) ? activeWindowDay(t, activeHour) : calendarDay(t);
  return day == lastCountedDay;
}

// blends a ring flash, ramping up to ringFlashColor and back, over the ring's own color
uint32_t flashedRingColor(uint32_t color) {
  unsigned long sinceFlash = millis() - ringFlashStart;
  if(!ringFlashing || sinceFlash >= ring_flash_ms) {
    ringFlashing = false;
    return color;
  }

  float flash = 1 - fabsf(2.f * sinceFlash / ring_flash_ms - 1);
  uint8_t blended[3];
  for(int c = 0; c < 3; c++) {
    int shift = 16 - 8 * c;
    float from = (color >> shift) & 0xFF;
    float to = (ringFlashColor >> shift) & 0xFF;
    blended[c] = from + (to - from) * flash;
  }
  return fireworkStrip.Color(blended[0], blended[1], blended[2]);
}

// the scroll the sequence is at: the count, then the score, then back to the clock; timing by elapsed time
// keeps it right when millis() wraps
int sequenceTarget() {
  if(!sequenceShowing) return 0;

  unsigned long elapsed = millis() - sequenceStart;
  unsigned long stage = count_scroll_ms + sequenceStageMs;
  if(elapsed < stage) return count_scroll_rows;
  if(elapsed < 2 * stage) return score_scroll_rows;

  sequenceShowing = false;
  return 0;
}

// how much longer the current stage of the sequence shows
unsigned long stageLeft() {
  if(!sequenceShowing) return 0;

  unsigned long stage = count_scroll_ms + sequenceStageMs;
  unsigned long intoStage = (millis() - sequenceStart) % stage;
  return stage - intoStage;
}

// brings the score up to the last window that has ended: each day whose window ended without the day's
// press counts as a miss; the first time, it is seeded from the count, as though the days counted since
// habit_start_day were spread evenly
void updateScore(const struct tm& t) {
  int32_t lastEnded = epochDay(activeWindowDay(t, activeHour)) - (isActiveTime(t, activeHour) ? 1 : 0);
  if(lastEnded == scoreDay) return;

  int32_t countedDay = epochDay(lastCountedDay);
  if(scoreDay == 0) {
    int days = lastEnded - epochDay(habit_start_day) + 1;
    int counted = pushCount - (countedDay > lastEnded ? 1 : 0);
    habitScore = days > 0 ? min(1.f, (float)counted / days) * (1 - powf(score_daily_keep, days)) : 0;
  }
  else if(lastEnded > scoreDay) {
    habitScore *= powf(score_daily_keep, lastEnded - scoreDay);
    if(countedDay > scoreDay && countedDay <= lastEnded) {
      habitScore += (1 - score_daily_keep) * powf(score_daily_keep, lastEnded - countedDay);
    }
  }
  scoreDay = lastEnded;

  prefs.putFloat("score", habitScore);
  prefs.putInt("score_day", scoreDay);
}

// the score as a whole percent, counting the current window's press when countToday is set
uint8_t scorePercent(bool countToday) {
  float score = habitScore;
  if(countToday) {
    score = score * score_daily_keep + (1 - score_daily_keep);
  }
  return lroundf(min(1.f, score) * 100);
}

// starts a count_scroll_ms scroll from the current offset; a reversal mid-scroll starts from where it is
void scrollToward(float target) {
  if(target == scrollTo) return;

  scrollFrom = scrollOffset();
  scrollTo = target;
  scrollStart = millis();
}

// halfway between linear and a quadratic ease-out: 1.5t - 0.5t^2
float scrollOffset() {
  float t = min(1.f, (float)(millis() - scrollStart) / count_scroll_ms);
  float eased = 1.5f * t - 0.5f * t * t;
  return scrollFrom + (scrollTo - scrollFrom) * eased;
}

// brightness factor that breathes between 0.7 and 1.0 every 3 seconds
float activePulse() {
  return 0.85f + 0.15f * sinf(2 * PI * (millis() % 3000) / 3000.f);
}

// a red head goes clockwise around the outer ring trailing a fading tail; it draws every frame, so the next
// setOuterRing redraws the ring
void drawOuterRingTail() {
  const auto& ring = fireworksRingInfo[3];
  float head = (float)(millis() % ring_tail_lap_ms) / ring_tail_lap_ms * ring.length;

  for(int i = 0; i < ring.length; i++) {
    // virtual indexes count counterclockwise, so the head moves toward lower indexes and the tail trails above
    float behind = fmodf(i - (ring.length - head), ring.length);
    if(behind < 0) behind += ring.length;
    if(behind > ring.length - 1) behind -= ring.length;

    uint8_t level = clock_digit_level * tailLevel(behind, ring_tail_length);
    setFireworkPixel(fireworkStrip, ring.start + i, fireworkStrip.gamma32(fireworkStrip.Color(level, 0, 0)));
  }
  fireworkStrip.show();
  shownRingColor = ring_color_unknown;
}

void handleButton(int button) {
  uint8_t in = digitalRead(button);

  if(in != lastReading) {
    lastChange = millis();
    lastReading = in;
  }

  if(millis() - lastChange > DEBOUNCE_MS && in != lastStable) {
    lastStable = in;
    if(debugMode) {
      // center firework LED lights while the button is held
      setFireworkPixel(fireworkStrip, 0, lastStable == HIGH ? fireworkStrip.Color(255, 255, 255) : 0);
      fireworkStrip.show();
      if(lastStable == HIGH) {
        pressStart = millis();
      }
      else {
        onDebugRelease();
      }
    }
    else if(lastStable == HIGH) {
      onPress();
    }
    else {
      onRelease();
    }
  }
  digitalWrite(ONBOARD_LED_PIN, lastStable);
}

void onPress() {
  pressStart = millis();

  if(settingMode) {
    activeHour = (activeHour + 1) % 24;
    lastSettingTap = millis();
  }
}

// a long press enters setting mode before release, so only short presses reach showPushCount
void onRelease() {
  if(!settingMode) {
    showPushCount();
  }
}

void showPushCount() {
  Serial.println("pushed");

  // a press that starts a scroll in decides whether this showing counts; presses while it shows restart the
  // sequence
  if(scrollTo == 0 && debugMode) {
    // debug previews the counting press every time with a temporary count and score that are never stored
    revealCount = true;
    countingPressTime = millis();
    countBeforePress = pushCount;
    shownCount = pushCount + 1;
    shownScore = scorePercent(true);
  }
  else if(scrollTo == 0) {
    revealCount = false;

    struct tm t;
    bool haveTime = getLocalTime(&t, 0);
    if(haveTime && isActiveTime(t, activeHour)) {
      int32_t day = activeWindowDay(t, activeHour);
      if(day != lastCountedDay) {
        revealCount = true;
        countingPressTime = millis();
        countBeforePress = pushCount;
        pushCount++;
        lastCountedDay = day;

        prefs.putInt("push_count", pushCount);
        prefs.putInt("counted_day", lastCountedDay);

        startFireworkEffect(random(firework_effect_count));
      }
    }
    shownCount = pushCount;
    // through the window the score does not yet include the window's press, so it is added here
    shownScore = scorePercent(haveTime && isActiveTime(t, activeHour) && dayCounted(t));
  }

  // debug previews only the count and score; otherwise a press that does not count flashes the outer ring,
  // unless a celebration is playing on the rings, including the one the counting press just started
  if(!debugMode && playingFireworkEffect < 0) {
    struct tm t;
    bool met = getLocalTime(&t, 0) && dayCounted(t);
    ringFlashing = true;
    ringFlashStart = millis();
    ringFlashColor = met ? fireworkStrip.Color(0, 255, 0) : fireworkStrip.Color(255, 0, 0);
  }

  // debug treats every press as inside the window
  struct tm now;
  bool inWindow = debugMode || (getLocalTime(&now, 0) && isActiveTime(now, activeHour));
  sequenceShowing = true;
  sequenceStart = millis();
  sequenceStageMs = inWindow ? sequence_stage_ms : sequence_stage_outside_ms;
}

// draws the count above the clock and the score above the count at the current scroll
void drawCountAndScore(int scrollRows) {
  if(scrollRows <= 0) return;

  int countOffset = scrollRows - count_scroll_rows;
  int scoreOffset = scrollRows - score_scroll_rows;
  uint32_t red = numStrip.Color(clock_digit_level, 0, 0);
  uint32_t white = numStrip.Color(clock_digit_level, clock_digit_level, clock_digit_level);

  if(!revealCount) {
    setDisplayAsNumber(shownCount, numStrip, red, countOffset);
    setDisplayAsPercent(shownScore, numStrip, red, scoreOffset);
    return;
  }

  // the counting press shows the old count while scrolling in and for count_reveal_delay_ms after landing;
  // a restarted sequence goes straight to the new one
  unsigned long revealTime = count_scroll_ms + count_reveal_delay_ms;
  unsigned long sinceCountingPress = millis() - countingPressTime;
  if(sinceCountingPress < revealTime) {
    setDisplayAsNumber(countBeforePress, numStrip, red, countOffset);
    return;
  }

  setDisplayAsNumber(shownCount, numStrip, white, countOffset);
  setDisplayAsPercent(shownScore, numStrip, white, scoreOffset);

  // the wave sloshes beside whichever is showing until the last wave_settle_ms before it scrolls away
  float envelope = min(1.f, (float)stageLeft() / wave_settle_ms);
  if(scrollTo == count_scroll_rows) {
    setDisplayAsWave(digitCount(shownCount), numStrip, sinceCountingPress - revealTime, envelope, clock_digit_level, countOffset);
  }
  else if(scrollTo == score_scroll_rows) {
    unsigned long intoSequence = millis() - sequenceStart;
    unsigned long scoreStart = count_scroll_ms + sequenceStageMs;
    unsigned long sinceScore = intoSequence > scoreStart ? intoSequence - scoreStart : 0;
    setDisplayAsWave(digitCount(shownScore) + 1, numStrip, sinceScore, envelope, clock_digit_level, scoreOffset);
  }
}

void enterSettingMode() {
  settingMode = true;
  stopFireworkEffect();
  savedActiveHour = activeHour;
  lastSettingInteraction = millis();
  lastSettingTap = millis() - setting_flash_ms;
}

void exitSettingMode() {
  settingMode = false;
  sequenceShowing = false;
  scrollFrom = 0;
  scrollTo = 0;
  if(activeHour != savedActiveHour) {
    prefs.putUChar("start_hour", activeHour);
  }
}

void settingLoop() {
  // the timeout counts from the last release, so holding the button keeps setting mode open
  if(lastStable == HIGH) {
    lastSettingInteraction = millis();
  }

  unsigned long idle = millis() - lastSettingInteraction;
  if(idle >= setting_timeout_ms) {
    exitSettingMode();
    return;
  }

  // each tap ramps the text to white and back over setting_flash_ms
  float flash = 0;
  unsigned long sinceTap = millis() - lastSettingTap;
  if(sinceTap < setting_flash_ms) {
    flash = 1 - fabsf(2.f * sinceTap / setting_flash_ms - 1);
  }

  uint32_t baseColor = numStrip.Color(setting_r, setting_g, setting_b);
  uint32_t textColor = numStrip.Color(
    setting_r + (255 - setting_r) * flash,
    setting_g + (255 - setting_g) * flash,
    setting_b + (255 - setting_b) * flash
  );

  uint8_t remaining = (setting_timeout_ms - idle + 999) / 1000;

  numStrip.clear();
  setDisplayAsHour(activeHour, numStrip, textColor);
  setDisplayAsCountdown(remaining, numStrip, baseColor);
  numStrip.show();
}

// the release that ends a long press only finishes the toggle
void onDebugRelease() {
  if(longPressHandled) {
    longPressHandled = false;
    return;
  }

  if(fireworksMode) {
    playNextFireworkEffect();
  }
  else {
    showPushCount();
  }
}

void toggleFireworksMode() {
  fireworksMode = !fireworksMode;

  // drop any count showing so it does not resume mid-scroll after fireworks mode
  sequenceShowing = false;
  scrollFrom = 0;
  scrollTo = 0;

  stopFireworkEffect();
}

void playNextFireworkEffect() {
  startFireworkEffect(nextFireworkEffect);
  nextFireworkEffect = (nextFireworkEffect + 1) % firework_effect_count;
}

void startFireworkEffect(int effect) {
  playingFireworkEffect = effect;
  fireworkEffectStart = millis();
  fireworkEffectSeed = random(1L << 30);
}

// leaves the rings dark, and has the outer ring redrawn on its next update
void stopFireworkEffect() {
  playingFireworkEffect = -1;
  fireworkStrip.clear();
  fireworkStrip.show();
  shownRingColor = ring_color_unknown;
}

// plays the current effect once, then stops it
void drawFireworkEffect() {
  if(playingFireworkEffect < 0) return;

  unsigned long elapsed = millis() - fireworkEffectStart;
  if(elapsed >= celebration_ms) {
    stopFireworkEffect();
    return;
  }
  fireworkEffects[playingFireworkEffect](fireworkStrip, elapsed, fireworkEffectSeed);
  fireworkStrip.show();
}

// debug mode treats every minute as inside the active window, with "0D:BG" in place of the time
void debugLoop() {
  if(lastStable == HIGH && !longPressHandled && millis() - pressStart >= long_press_ms) {
    longPressHandled = true;
    toggleFireworksMode();
  }

  scrollToward(sequenceTarget());
  int scrollRows = lroundf(scrollOffset());

  // redraw everything each frame so the pixel the snake leaves is restored
  numStrip.clear();

  if(fireworksMode && playingFireworkEffect >= 0) {
    drawFireworkEffect();
  }
  else if(fireworksMode) {
    // between effects the outer ring shows the red tail, as it does in the window before the day's press
    drawOuterRingTail();
  }
  else {
    float pulse = activePulse();
    setDisplayAsDebugClock(numStrip, numStrip.Color(clock_digit_level * pulse, 0, 0), numStrip.Color(clock_colon_level * pulse, 0, 0), scrollRows);
    drawCountAndScore(scrollRows);
  }

  // the snake steps 15 times a second through the whole strip
  int snakePos = (millis() / (1000 / 15)) % total_lights;
  uint16_t hue = (uint32_t)snakePos * 65536 / total_lights;
  numStrip.setPixelColor(snakePos, numStrip.gamma32(numStrip.ColorHSV(hue)));
  numStrip.show();

  delay(20);
}

// only sends to the strip when the color changes, so a dark ring costs nothing per loop
void setOuterRing(uint32_t color) {
  if(color == shownRingColor) return;
  shownRingColor = color;

  const auto& ring = fireworksRingInfo[3];
  for(int i = ring.start; i < getFireworkRingEnd(ring); i++) {
    setFireworkPixel(fireworkStrip, i, color);
  }
  fireworkStrip.show();
}
