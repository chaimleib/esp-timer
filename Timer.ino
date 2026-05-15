#include <math.h>
#include <Arduino.h>
#include <Wire.h>
#include <RTClib.h>
#include <TFT_eSPI.h>
#include "./PinCleaner.hpp"
#include "Fonts/Custom/AdwaitaSans14.h"
#include "Fonts/Custom/AdwaitaSans24.h"

/* Required unicode glpyhs in the fonts:
 *
 * Ranges:
 * - 0x0021, 0x007E, // Basic Latin
 * - 0x00BC, 0x00BE, // 1/4, 1/2, 3/4 fractions
 * - 0x0590, 0x05FF, // Hebrew
 * - 0x2190, 0x2193, // Cardinal direction arrows
 *
 * Individual glyphs:
 * - 0x00B0, // Degree symbol
 * - 0x2248, // Approximately equal
 * - 0x23F1, // Stopwatch (indicates sync with RTC second transitions)
 * - 0x263C, // Brightness icon
**/

#if CONFIG_FREERTOS_UNICORE
#define TASK_RUNNING_CORE 0
#else
#define TASK_RUNNING_CORE 1
#endif

#define LED_PIN 2  // GPIO2 has a blue LED soldered on
#define BL_PIN TFT_BL
#define SDA_PIN 21
#define SCL_PIN 22

// Define the width and height according to the TFT and the
// available memory. The sprites will require:
//     DWIDTH * DHEIGHT * 2 bytes of RAM
// Note: for a 240 * 320 area this is 150 Kbytes!
#define DWIDTH TFT_WIDTH
#define DHEIGHT TFT_HEIGHT

// The DS3231 (SDA_PIN, SCL_PIN) provides both the time
// and a temperature in Celsius.
RTC_DS3231 rtc;
DateTime now;
int nowSkips;
SemaphoreHandle_t nowMutex;
float degCelsius;
int degCelsiusSkips;
SemaphoreHandle_t degCelsiusMutex;
SemaphoreHandle_t i2cMutex;

// Input switches
#define ENCA_PIN 13
#define ENCB_PIN 14
#define ENC_PUSH_PIN 15
#define KEY0_PIN 4

PinCleaner encPush;
PinCleaner key0;

// Library instance
TFT_eSPI tft = TFT_eSPI();

// Create two sprites for a DMA toggle buffer and one for BS"D.
// We need two sprites to cover the screen,
// because a single buffer would have more pixels than can be addressed by a uint16_t.
TFT_eSprite spr[3] = { TFT_eSprite(&tft), TFT_eSprite(&tft), TFT_eSprite(&tft) };

const int bsdFrameWidth = 36;
const int bsdFrameHeight = 16;

// Backlight exponential fade config
const int fadeSteps = 100;
float R;
int brightness = 0;
int nextBrightness = fadeSteps;
SemaphoreHandle_t brightnessMutex;

// Pointers to start of Sprites in RAM (these are then "image" pointers)
// 0: top half of the screen
// 1: bottom half of the screen
// 2: BS"D
uint16_t *sprPtr[3];

// Define tasks
void TaskInput(void *pvParameters);
void TaskBacklight(void *pvParameters);
void TaskTFT(void *pvParameters);
void TaskRTC(void *pvParameters);
void TaskRTCTemperature(void *pvParameters);

// #########################################################################
// Setup
// #########################################################################
void setupInput() {
  encPush.begin(ENC_PUSH_PIN);
  key0.begin(KEY0_PIN);
}

void setupTFT() {
  Serial.println("Initializing the display...");
  tft.init();
  tft.initDMA();

  // Configure backlight exponential fade
  Serial.println("> Setting up backlight PWM...");
  pinMode(LED_PIN, OUTPUT);
  R = (fadeSteps * log10(2)) / log10(255);
  brightnessMutex = xSemaphoreCreateMutex();
  const int freq = 5000;
  const int resolution = 8;
  ledcAttach(BL_PIN, freq, resolution);

  // Create 2 sprites, each is half the size of the screen
  Serial.println("> Setting up display buffers and sprites...");
  sprPtr[0] = (uint16_t *)spr[0].createSprite(DWIDTH, DHEIGHT / 2);
  sprPtr[1] = (uint16_t *)spr[1].createSprite(DWIDTH, DHEIGHT / 2);
  // Static sprite for BS"D
  sprPtr[2] = (uint16_t *)spr[2].createSprite(bsdFrameWidth, bsdFrameHeight);

  // Move the sprite 1 coordinate datum upwards half the screen height
  // so from coordinate point of view it occupies the bottom of screen
  spr[1].setViewport(0, -DHEIGHT / 2, DWIDTH, DHEIGHT);

  // Define text datum for each Sprite
  for (int sel = 0; sel < 3; sel++) {
    spr[sel].setTextDatum(sel == 2 ? TR_DATUM : TL_DATUM);
    spr[sel].setAttribute(UTF8_SWITCH, true);
    spr[sel].loadFont(sel == 2 ? AdwaitaSans14 : AdwaitaSans24);
  }

  // Prep the BS"D sprite
  uint16_t bg = TFT_WHITE;
  spr[2].fillSprite(bg);
  spr[2].setTextColor(TFT_BLACK, bg);
  const char bsd[16] = "ד״סב";  // Pre-reversed, since renderer can't RTL
  // int bsdWidth = spr[sel].textWidth(bsd);
  spr[2].drawString(bsd, bsdFrameWidth - 2, 1);
  spr[2].unloadFont();

  tft.startWrite();  // TFT chip select held low permanently
  Serial.println("Display ready to draw.");
}

// validTime checks whether dt is a sane value.
// It may be insane if the I2C bus is misconfigured or mis-wired,
// or if the RTC was left in a weird state.
bool validTime(DateTime dt) {
  return dt.year() > 2000
         && dt.month() <= 12
         && dt.day() <= 30
         && dt.hour() < 24
         && dt.minute() < 60
         && dt.second() < 60;
}

void setupRTC() {
  char timeBuf[24];

  Serial.println("Starting RTC...");
  Wire.begin(SDA_PIN, SCL_PIN);
  // delay(100); // Wait for the lines to stabilize
  if (!rtc.begin()) {
    Serial.println("Couldn't find the RTC");
    while (1)
      ;
  }
  // Set the RTC to the current time on Arduino
  if (rtc.lostPower()) {
    Serial.println("Power was interrupted. Setting the date to " __DATE__ " " __TIME__);
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
  }
  now = rtc.now();
  while (!validTime(now)) {
    sprintf(timeBuf, "%-4d-%02d-%02d %d:%02d:%02d",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());
    Serial.println(timeBuf);
    Serial.println("Invalid time. Setting the date to " __DATE__ " " __TIME__);
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
    now = rtc.now();
  }
  // Print date and time information
  sprintf(timeBuf, "%-4d-%02d-%02d %d:%02d:%02d",
          now.year(), now.month(), now.day(),
          now.hour(), now.minute(), now.second());
  Serial.println(timeBuf);

  nowMutex = xSemaphoreCreateMutex();
  degCelsiusMutex = xSemaphoreCreateMutex();
  i2cMutex = xSemaphoreCreateMutex();
  Serial.println("RTC ready");
}

void setupTasks() {
  Serial.println("Starting tasks...");
  // Set up tasks to run independently.
  xTaskCreate(
    TaskInput,
    "Input Driver",
    2048,  // The stack size can be checked by calling `uxHighWaterMark = uxTaskGetStackHighWaterMark(NULL);`
    NULL,  // When no parameter is used, simply pass NULL
    2,     // Priority
    NULL   // Task handle is not used here - simply pass NULL
  );

  xTaskCreate(
    TaskBacklight,
    "Backlight Driver",
    2048,  // The stack size can be checked by calling `uxHighWaterMark = uxTaskGetStackHighWaterMark(NULL);`
    NULL,  // When no parameter is used, simply pass NULL
    2,     // Priority
    NULL   // Task handle is not used here - simply pass NULL
  );

  xTaskCreate(
    TaskRTC,
    "Clock",
    2048,  // The stack size can be checked by calling `uxHighWaterMark = uxTaskGetStackHighWaterMark(NULL);`
    NULL,  // When no parameter is used, simply pass NULL
    2,     // Priority
    NULL   // Task handle is not used here - simply pass NULL
  );
  xTaskCreate(
    TaskRTCTemperature,
    "Temperature",
    2048,  // The stack size can be checked by calling `uxHighWaterMark = uxTaskGetStackHighWaterMark(NULL);`
    NULL,  // When no parameter is used, simply pass NULL
    2,     // Priority
    NULL   // Task handle is not used here - simply pass NULL
  );

  // This variant of task creation can also specify on which core it will be run (only relevant for multi-core ESPs)
  xTaskCreatePinnedToCore(
    TaskTFT,
    "TFT Driver",
    4096,              // Stack size
    NULL,              // When no parameter is used, simply pass NULL
    1,                 // Priority
    NULL,              // Task handle is not used here - simply pass NULL
    TASK_RUNNING_CORE  // Core on which the task will run
  );
}

void setup() {
  Serial.begin(115200);
  // When I2C is enabled, the first messages after flashing will be garbled.
  // Adding this delay gives the Arduino Serial Monitor to reconnect.
  // Alternatively, hitting the reset button fixes the Serial logs.
  //delay(1000);
  Serial.println("\nTimer is booting...");

  setupInput();
  setupTFT();
  setupRTC();
  setupTasks();
  // Now the task scheduler, which takes over control
  // of scheduling individual tasks, is automatically started.
}

void loop() { /* nothing here - see tasks */
}

// Task helpers

void blitBSD(bool sel) {
  int16_t width = spr[2].width();
  int16_t height = spr[2].height();
  spr[sel].pushImage(DWIDTH - width, 0, width, height, sprPtr[2]);
}

void drawBrightness(bool sel, int x, int y) {
  static int last = 0;
  static int next = 0;

  int cpad = spr[sel].textWidth("100");
  int apad = spr[sel].textWidth(" → ");
  int spad = spr[sel].textWidth(" ");

  // Drawn first to avoid partially erasing the numbers.
  spr[sel].drawString("☼", 1 + (2 * cpad) + apad + spad, 1);
  spr[sel].drawString("→", 1 + cpad + spad, 1);

  // Numbers are right-aligned to keep 1's place column frozen.
  spr[sel].setTextDatum(TR_DATUM);
  spr[sel].drawNumber(last, 1 + cpad, 1);
  spr[sel].drawNumber(next, 1 + 2 * cpad + apad, 1);
  spr[sel].setTextDatum(TL_DATUM);

  // Update widgets after bottom half has been drawn
  if (sel && xSemaphoreTake(brightnessMutex, portMAX_DELAY)) {
    last = brightness;
    next = nextBrightness;
    xSemaphoreGive(brightnessMutex);
  }
}

void drawTime(bool sel, int x, int y) {
  static DateTime clock;
  static int clockSkips = 0;

  int slashWidth = 2;
  char buf[24] = "";
  int syncGlyphWidth = 0;
  int syncGlyphHeight = 0;
  int syncGlyphX = 0;
  int syncGlyphY = 0;

  sprintf(buf, "%d/%d %d:%02d:%02d ",  // trailing space before stopwatch
          clock.month(), clock.day(),
          clock.hour(), clock.minute(), clock.second());
  spr[sel].drawString(buf, x, y);

  // If this second transitioned within a few microseconds of the RTC,
  // draw a black stopwatch glyph to indicate synchronization.
  // Otherwise, draw, in red, the stopwatch with a bold slash through it.
  if (clockSkips == 0) spr[sel].setTextColor(TFT_RED, TFT_WHITE);

  // Draw the stopwatch always.
  syncGlyphWidth = spr[sel].textWidth("⏱");
  syncGlyphHeight = spr[sel].fontHeight() * 2 / 3;
  syncGlyphY = y;
  syncGlyphX = spr[sel].textWidth(buf);
  spr[sel].drawString("⏱", syncGlyphX, syncGlyphY);

  // If not synced, draw the slash.
  if (clockSkips == 0) {
    spr[sel].drawWideLine(
      syncGlyphX + syncGlyphWidth, syncGlyphY,
      syncGlyphX, syncGlyphY + syncGlyphHeight,
      slashWidth, TFT_RED);
  }

  // Restore default colors.
  spr[sel].setTextColor(TFT_BLACK, TFT_WHITE);

  // Update widgets after bottom half has been drawn
  if (sel && xSemaphoreTake(nowMutex, portMAX_DELAY)) {
    clock = now;
    clockSkips = nowSkips;
    xSemaphoreGive(nowMutex);
  }
}

void drawTemperature(bool sel, int x, int y) {
  static float temperature = 0.0f;

  char buf[24];
  float fahrenheit = temperature * 9 / 5 + 32.0;
  uint16_t color = TFT_BLACK;
  char *fracGlyph[] = { "", "¼", "½", "¾", "+" };
  int index = 0;
  const float epsilon = 1e-5;
  float intPart;
  float fracPart = modff(fabsf(temperature), &intPart);

  if (fabsf(fracPart - 0.0f) < epsilon) index = 0;
  else if (fabsf(fracPart - 0.25f) < epsilon) index = 1;
  else if (fabsf(fracPart - 0.5f) < epsilon) index = 2;
  else if (fabsf(fracPart - 0.75f) < epsilon) index = 3;
  else index = 4;

  sprintf(buf, "%0.0f%s°C ≈ %0.1f°F", intPart, fracGlyph[index], fahrenheit);

  if (fahrenheit > 90.0) {
    color = TFT_RED;
  } else if (fahrenheit > 80.0) {
    color = TFT_MAGENTA;
  } else if (fahrenheit > 65.0) {
    color = TFT_BLACK;
  } else {
    color = TFT_BLUE;
  }

  spr[sel].setTextColor(color, TFT_WHITE);
  spr[sel].drawString(buf, x, y);
  spr[sel].setTextColor(TFT_BLACK, TFT_WHITE);

  // Update widgets after bottom half has been drawn
  if (sel && xSemaphoreTake(degCelsiusMutex, portMAX_DELAY)) {
    temperature = degCelsius;
    xSemaphoreGive(degCelsiusMutex);
  }
}

void drawUpdate(bool sel) {
  spr[sel].fillSprite(TFT_WHITE);

  blitBSD(sel);
  drawBrightness(sel, 1, 1);
  drawTime(sel, 1, spr[sel].fontHeight() * 1);
  drawTemperature(sel, 1, 1 + spr[sel].fontHeight() * 2);

  tft.pushImageDMA(0, sel * DHEIGHT / 2, DWIDTH, DHEIGHT / 2, sprPtr[sel]);
}

int signOfDelta(int a, int b) {
  int raw = b - a;
  if (raw == 0) {
    return 0;
  } else if (raw < 0) {
    return -1;
  } else {
    return 1;
  }
}

DateTime rtcNow() {
  DateTime dt;
  if (xSemaphoreTake(i2cMutex, portMAX_DELAY)) {
    dt = rtc.now();
    xSemaphoreGive(i2cMutex);
  }
  return dt;
}

float rtcTemperature() {
  float temp;
  if (xSemaphoreTake(i2cMutex, portMAX_DELAY)) {
    temp = rtc.getTemperature();
    xSemaphoreGive(i2cMutex);
  }
  return temp;
}

/*--------------------------------------------------*/
/*---------------------- Tasks ---------------------*/
/*--------------------------------------------------*/

void TaskInput(void *pvParameters) {
  (void)pvParameters;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(10));
    encPush.read();
    key0.read();
  }
}

void TaskBacklight(void *pvParameters) {
  (void)pvParameters;

  for (;;) {
    int current = 0;
    int dir = 0;
    if (xSemaphoreTake(brightnessMutex, portMAX_DELAY)) {
      digitalWrite(LED_PIN, !encPush.getLast() || !key0.getLast());
      if (encPush.fell()) nextBrightness += 10;
      if (key0.fell()) nextBrightness -= 10;
      if (nextBrightness < 0) nextBrightness = 0;
      if (nextBrightness > fadeSteps) nextBrightness = fadeSteps;

      dir = signOfDelta(brightness, nextBrightness);
      brightness += dir;
      current = brightness;
      xSemaphoreGive(brightnessMutex);
    }
    if (dir != 0) {
      // Change the PWM by one step to current.
      int dutyCycle = pow(2, (current / R)) - 1;
      ledcWrite(TFT_BL, dutyCycle);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void TaskTFT(void *pvParameters) {
  (void)pvParameters;
  for (;;) {
    drawUpdate(0);  // Update top half
    drawUpdate(1);  // Update bottom half
  }
}

void TaskRTC(void *pvParameters) {
  (void)pvParameters;
  int lastSec;
  DateTime next;
  char timeBuf[24];
  int skips = 0;

  // Serial.println("> Starting clock");
  while (!validTime((next = rtcNow()))) vTaskDelay(pdMS_TO_TICKS(5));
  lastSec = next.second();
  if (xSemaphoreTake(nowMutex, portMAX_DELAY)) {
    now = next;
    xSemaphoreGive(nowMutex);
  }

  for (;;) {
    skips = 0;
    while (!validTime((next = rtcNow())) || next.second() == lastSec) {
      skips += 5;
      vTaskDelay(pdMS_TO_TICKS(5));
    }

    lastSec = next.second();
    if (xSemaphoreTake(nowMutex, portMAX_DELAY)) {
      now = next;
      nowSkips = skips;
      xSemaphoreGive(nowMutex);
    }

    vTaskDelay(pdMS_TO_TICKS(975));
  }
}

void TaskRTCTemperature(void *pvParameters) {
  (void)pvParameters;

  float next;
  int skips;

  for (;;) {
    next = rtcTemperature();
    skips = 0;
    while (next < -100.0 || next > 100.0) {  // try again if insane value
      vTaskDelay(pdMS_TO_TICKS(100));
      next = rtcTemperature();
      skips++;
    }
    if (xSemaphoreTake(degCelsiusMutex, portMAX_DELAY)) {
      degCelsius = next;
      degCelsiusSkips = skips;
      xSemaphoreGive(degCelsiusMutex);
    }
    vTaskDelay(pdMS_TO_TICKS(60000));  // 60s seems to be the update period of the chip.
  }
}
