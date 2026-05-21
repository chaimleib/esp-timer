#include <Arduino.h>
#include <TFT_eSPI.h>
#include "Fonts/Custom/AdwaitaSans14.h"
#include "Fonts/Custom/AdwaitaSans24.h"
#include "./Brightness.hpp"
#include "./PinCleaner.hpp"
#include "./Ds3231.hpp"

#define DEBUG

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

// Input switches
#define ENCA_PIN 13
#define ENCB_PIN 14
#define ENC_PUSH_PIN 15
#define KEY0_PIN 4

PinCleaner encPush;
PinCleaner key0;

Ds3231 rtc;

TFT_eSPI tft = TFT_eSPI();

// Create two sprites for a DMA toggle buffer and one for BS"D.
// We need two sprites to cover the screen,
// because a single buffer would have more pixels than can be addressed by a uint16_t.
TFT_eSprite spr[3] = { TFT_eSprite(&tft), TFT_eSprite(&tft), TFT_eSprite(&tft) };

const int bsdFrameWidth = 36;
const int bsdFrameHeight = 16;

// Backlight power rule fade controller
Brightness brightness;

// Pointers to start of Sprites in RAM (these are then "image" pointers)
// 0: top half of the screen
// 1: bottom half of the screen
// 2: BS"D
uint16_t *sprPtr[3];

// Define tasks
void TaskInput(void *pvParameters);
void TaskBacklight(void *pvParameters);
void TaskTFT(void *pvParameters);

// #########################################################################
// Setup
// #########################################################################
void setupInput() {
  encPush.begin(ENC_PUSH_PIN);
  key0.begin(KEY0_PIN);

  // Not using these yet, but stabilize them with pullups so that they don't
  // crosstalk with ENC_PUSH_PIN, etc.
  pinMode(ENCA_PIN, INPUT_PULLUP);
  pinMode(ENCB_PIN, INPUT_PULLUP);
}

void setupTFT() {
  Serial.println("Initializing the display...");
  tft.init();
  tft.initDMA();

  // Configure backlight exponential fade
  Serial.println("> Setting up backlight PWM...");
  brightness.begin(BL_PIN, 0); // start at 0
  brightness.set(100); // animate to 100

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
    Ds3231::TaskClock, // Use a static method to match the expected signature.
    "RTC Clock Driver",
    2048,  // The stack size can be checked by calling `uxHighWaterMark = uxTaskGetStackHighWaterMark(NULL);`
    &rtc,  // Since we passed a static method, we must also pass the instance.
    2,     // Priority
    NULL   // Task handle is not used here - simply pass NULL
  );
  xTaskCreate(
    Ds3231::TaskThermometer, // Use a static method to match the expected signature.
    "RTC Thermometer Driver",
    2048,  // The stack size can be checked by calling `uxHighWaterMark = uxTaskGetStackHighWaterMark(NULL);`
    &rtc,  // Since we passed a static method, we must also pass the instance.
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
#ifdef DEBUG
  delay(843);
#endif
  Serial.println("\nTimer is booting...");

  setupInput();
  setupTFT();
  rtc.begin(SDA_PIN, SCL_PIN);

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
  // static int last = 0;
  static int next = 0;
  static int32_t nextRaw = 0;

  // Manual layout is required to enforce number alignment;
  // the drawString method does not handle multiple spaces for this.
  int cpad = spr[sel].textWidth("100");
  int rpad = spr[sel].textWidth("65535");
  int apad = spr[sel].textWidth("= r");
  int spad = spr[sel].textWidth(" ");

  // Drawn first to avoid partially erasing the numbers.
  spr[sel].drawString("☼", 1 + cpad + apad + rpad + 2*spad, 1);
  spr[sel].drawString("= r", 1 + cpad, 1);

  // Numbers are right-aligned to keep 1's place column frozen.
  spr[sel].setTextDatum(TR_DATUM);
  spr[sel].drawNumber(next, 1 + cpad, 1);
  spr[sel].drawNumber(nextRaw, 1 + cpad + apad + rpad + spad, 1);
  spr[sel].setTextDatum(TL_DATUM);

  // Update widgets after bottom half has been drawn
  if (sel) {
    BrightnessStatus_t bl = brightness.getStatus();
    next = bl.next;
    nextRaw = bl.nextRaw;
  }
}

void drawTime(bool sel, int x, int y) {
  static ClockStatus_t clock;

  int slashWidth = 2;
  char buf[24] = "";
  int syncGlyphWidth = 0;
  int syncGlyphHeight = 0;
  int syncGlyphX = 0;
  int syncGlyphY = 0;

  sprintf(buf, "%d/%d %d:%02d:%02d ",  // trailing space before stopwatch
          clock.now.month(), clock.now.day(),
          clock.now.hour(), clock.now.minute(), clock.now.second());
  spr[sel].drawString(buf, x, y);

  // If this second transitioned within a few microseconds of the RTC,
  // draw a black stopwatch glyph to indicate synchronization.
  // Otherwise, draw, in red, the stopwatch with a bold slash through it.
  if (clock.nowSkips == 0) spr[sel].setTextColor(TFT_RED, TFT_WHITE);

  // Measure and draw the stopwatch always.
  syncGlyphWidth = spr[sel].textWidth("⏱");
  syncGlyphHeight = spr[sel].fontHeight() * 2 / 3;
  syncGlyphY = y;
  syncGlyphX = spr[sel].textWidth(buf);
  spr[sel].drawString("⏱", syncGlyphX, syncGlyphY);

  // If not synced, draw the slash.
  if (clock.nowSkips == 0) {
    spr[sel].drawWideLine(
      syncGlyphX + syncGlyphWidth, syncGlyphY,
      syncGlyphX, syncGlyphY + syncGlyphHeight,
      slashWidth, TFT_RED);
  }

  // Restore default colors.
  spr[sel].setTextColor(TFT_BLACK, TFT_WHITE);

  // Update widgets after bottom half has been drawn
  clock = rtc.clock();
}

void drawTemperature(bool sel, int x, int y) {
  static float celsius = 0.0f;

  char buf[24];
  float fahrenheit = celsius * 9 / 5 + 32.0;
  uint16_t color = TFT_BLACK;
  char *fracGlyph[] = { "", "¼", "½", "¾", "+" };
  int index = 0;
  const float epsilon = 1e-5;
  float intPart;
  float fracPart = modff(fabsf(celsius), &intPart);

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
  celsius = rtc.thermometer().degCelsius;
}

void drawUpdate(bool sel) {
  spr[sel].fillSprite(TFT_WHITE);

  blitBSD(sel);
  drawBrightness(sel, 1, 1);
  drawTime(sel, 1, spr[sel].fontHeight() * 1);
  drawTemperature(sel, 1, 1 + spr[sel].fontHeight() * 2);

  tft.pushImageDMA(0, sel * DHEIGHT / 2, DWIDTH, DHEIGHT / 2, sprPtr[sel]);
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

  uint32_t last = 0;
  pinMode(LED_PIN, OUTPUT);
  for (;;) {
    digitalWrite(LED_PIN, !key0.getLast() || !encPush.getLast());

    if (encPush.fell()) brightness.increase();
    if (key0.fell()) brightness.decrease();

    BrightnessPair_t current = brightness.updatePWM();
    if (current.level != last) {
      last = current.level;
      // Serial.printf("bright %d = r%d\n", current.level, current.dutyCycle);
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
